// nornsrt runtime: see runtime.h. The `_norns` primitives below follow matron's weaver.cc (norns 227aa04) names,
// argument conventions (1-based indices converted as weaver does) and callback shapes (w_handle_* functions).
#include "runtime.h"
#include "ZitaReverb.h"         // crone/src/effects (Faust 2.7.4), as norns runs them
#include "StereoCompressor.h"
#include "ReverbParams.h"
#include "CompressorParams.h"
#include "Tape.h"               // crone/src/Tape.h, unchanged but for its JACK/libsndfile includes (shims)
#ifdef NORNSRT_SC
#include "sc_engines.h"     // the SuperCollider engines (their SynthDefs: tools/scsyndef)
#endif

#include <cmath>
#include <cstdlib>
#include <new>
#include <cstdarg>
#include <cstring>
#include <dirent.h>
#include <glob.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>
#include <sstream>

#ifdef NORNSRT_LUA_CPP   // Lua compiled as C++ (MPC SDK build compiles only .cpp files)
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
int luaopen_cjson(lua_State *l);   // third_party/lua-cjson, compiled the same way
#else
extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
int luaopen_cjson(lua_State *l);
}
#endif

#include "sndfile_drwav.h"

namespace nornsrt {
using Id = crone::Commands::Id;

static Runtime *rt(lua_State *L) { return static_cast<Runtime *>(lua_touserdata(L, lua_upvalueindex(1))); }
static float numArg(lua_State *L, int i, float def = 0) { return lua_isnoneornil(L, i) ? def : (float)luaL_checknumber(L, i); }
static int intArg(lua_State *L, int i, int def = 0) { return lua_isnoneornil(L, i) ? def : (int)luaL_checkinteger(L, i); }

// ------------------------------------------------------------------------------------------------ Lua memory and budget

static void *luaAlloc(void *ud, void *ptr, size_t osize, size_t nsize) {
    auto *r = static_cast<Runtime *>(ud);
    const size_t old = ptr ? osize : 0;
    if (nsize == 0) { r->luaBytes_ -= old; free(ptr); return nullptr; }
    if (r->luaBytes_ - old + nsize > r->opt_.luaMemLimit) return nullptr;   // Lua raises "not enough memory"
    void *p = realloc(ptr, nsize);
    if (p) r->luaBytes_ = r->luaBytes_ - old + nsize;
    return p;
}

static Runtime *g_hookOwner(lua_State *L) {
    void *ud = nullptr;
    lua_getallocf(L, &ud);
    return static_cast<Runtime *>(ud);
}

static void budgetHook(lua_State *L, lua_Debug *) {
    Runtime *r = g_hookOwner(L);
    if (--r->budgetLeft_ < 0) luaL_error(L, "nornsrt: script exceeded its instruction budget (runaway loop?)");
}

static int traceback(lua_State *L) {
    const char *msg = lua_tostring(L, 1);
    luaL_traceback(L, L, msg ? msg : "(error object)", 1);
    return 1;
}

// ------------------------------------------------------------------------------------------------ construction

// crone's effects and the mixer's scratch buses (one per runtime; the reverb alone is ~1 MB)
struct Runtime::Fx {
    ZitaReverb reverb;
    StereoCompressor comp;
    crone::Tape<2> tape;   // TAPE: records the output (pre master level) to WAV, plays a WAV into the mix
    float tapeL[2048], tapeR[2048];
    float monL[2048], monR[2048], cutL[2048], cutR[2048], engL[2048], engR[2048];
    float auxInL[2048], auxInR[2048], auxOutL[2048], auxOutR[2048], insL[2048], insR[2048], insOutL[2048], insOutR[2048];
};

Runtime::Runtime(const Options &o) : opt_(o) {
    cut_ = cutd::create(o.sampleRate, o.bufFrames);
    // zeroed storage first (the effects' sliders and the scratch are plain members; see cutd's calloc lesson)
    void *fxMem = std::calloc(1, sizeof(Fx));
    fx_ = new (fxMem) Fx();
    fx_->reverb.init(o.sampleRate);
    fx_->comp.init(o.sampleRate);
    // MixerClient::setFxDefaults
    const float rev[5] = {20, 555, 4.7f, 2.3f, 6666}, comp[6] = {4.0f, -12.f, 0.005f, 0.08f, 0.0f, 4.0f};
    for (int i = 0; i < 5; i++) revParam_[i].store(rev[i]);
    for (int i = 0; i < 6; i++) compParam_[i].store(comp[i]);
    screen_ = new Screen(o.home + "/norns/resources");
    metros_.resize(36);   // metro.lua: Metro.num_metros
    const char *pollNames[] = {"cpu_peak", "cpu_avg", "amp_in_l", "amp_in_r", "amp_out_l", "amp_out_r", "pitch_in_l", "pitch_in_r"};
    for (int i = 0; i < 8; i++) polls_.push_back({i, pollNames[i]});   // CroneAudioContext.sc registration order
}

Runtime::~Runtime() {
#ifdef NORNSRT_SC
    scStop();
#endif
    if (L_) lua_close(L_);
    cutd::destroy(cut_);
    if (fx_) { fx_->~Fx(); std::free(fx_); }
    delete screen_;
}

void Runtime::post(std::function<void()> f) {
    std::lock_guard<std::mutex> g(postMutex_);
    posted_.push_back(std::move(f));
}

bool Runtime::call(int nargs, int nresults) {
    int base = lua_gettop(L_) - nargs;
    lua_pushcfunction(L_, traceback);
    lua_insert(L_, base);
    budgetLeft_ = opt_.instructionBudget;
    int rc = lua_pcall(L_, nargs, nresults, base);
    lua_remove(L_, base);
    if (rc != LUA_OK) {
        lastError_ = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "?";
        errors_++;
        if (opt_.log) std::fprintf(opt_.log, "### lua error: %s\n", lastError_.c_str());
        lua_pop(L_, 1);
        return false;
    }
    return true;
}

bool Runtime::runString(const char *code, const char *name) {
    if (luaL_loadbuffer(L_, code, std::strlen(code), name) != LUA_OK) {
        lastError_ = lua_tostring(L_, -1);
        errors_++;
        lua_pop(L_, 1);
        return false;
    }
    return call(0, 0);
}

// ------------------------------------------------------------------------------------------------ trace

static void jsonString(FILE *f, const char *s) {
    std::fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { std::fputc('\\', f); std::fputc(c, f); }
        else if (c == '\n') std::fputs("\\n", f);
        else if (c < 32) std::fprintf(f, "\\u%04x", c);
        else std::fputc(c, f);
    }
    std::fputc('"', f);
}

void Runtime::trace(const char *fn, int nargs, int base) {
    FILE *f = opt_.trace;
    if (!f) return;
    std::fprintf(f, "{\"t\":%.6f,\"fn\":\"%s\",\"args\":[", now_, fn);
    for (int i = 0; i < nargs && i < 12; i++) {
        int idx = base + i;
        if (i) std::fputc(',', f);
        switch (lua_type(L_, idx)) {
        case LUA_TNUMBER: std::fprintf(f, "%.9g", lua_tonumber(L_, idx)); break;
        case LUA_TSTRING: jsonString(f, lua_tostring(L_, idx)); break;
        case LUA_TBOOLEAN: std::fputs(lua_toboolean(L_, idx) ? "true" : "false", f); break;
        case LUA_TNIL: std::fputs("null", f); break;
        default: std::fprintf(f, "\"<%s>\"", lua_typename(L_, lua_type(L_, idx)));
        }
    }
    std::fputs("]}\n", f);
}

void Runtime::markUnimplemented(const char *name) {
    unimplemented_++;
    if (std::find(unimplementedNames_.begin(), unimplementedNames_.end(), name) == unimplementedNames_.end()) {
        unimplementedNames_.push_back(name);
        if (opt_.log) std::fprintf(opt_.log, "nornsrt: primitive _norns.%s not implemented (no-op)\n", name);
    }
}

// ------------------------------------------------------------------------------------------------ sandbox

std::string Runtime::mapPath(const std::string &path) const {
    static const std::string kNorns = "/home/we";
    if (path.compare(0, kNorns.size(), kNorns) == 0 && (path.size() == kNorns.size() || path[kNorns.size()] == '/'))
        return opt_.home + path.substr(kNorns.size());
    return path;
}

bool Runtime::inJail(const std::string &path) const {
    if (path.find("..") != std::string::npos) return false;
    return path.compare(0, opt_.home.size(), opt_.home) == 0;
}

static std::string unquote(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\n')) s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(0, 1);
    if (s.size() >= 2 && (s.front() == '"' || s.front() == '\'') && s.back() == s.front()) s = s.substr(1, s.size() - 2);
    return s;
}

static bool mkdirs(const std::string &p) {
    std::string cur;
    std::stringstream ss(p);
    std::string part;
    if (!p.empty() && p[0] == '/') cur = "/";
    while (std::getline(ss, part, '/')) {
        if (part.empty()) continue;
        cur += part + "/";
        mkdir(cur.c_str(), 0755);
    }
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

// The shell commands norns' own Lua issues through _norns.execute (traced in poc/lua-boot): mkdir -p, ls -pL, ls,
// cp *.pset, rm (-r) inside the dust tree. Everything else is refused (empty output) and logged.
std::string Runtime::execute(const std::string &rawCmd, bool *ok) {
    // /home/we/... (norns' home, written out by some scripts) -> this runtime's home
    std::string cmd = rawCmd;
    for (size_t at = cmd.find("/home/we"); at != std::string::npos; at = cmd.find("/home/we", at)) {
        const size_t end = at + 8;
        if (end < cmd.size() && cmd[end] != '/' && cmd[end] != ' ' && cmd[end] != '\'' && cmd[end] != '"') { at = end; continue; }
        cmd.replace(at, 8, opt_.home);
        at += opt_.home.size();
    }
    if (ok) *ok = false;
    auto starts = [&](const char *p) { return cmd.compare(0, std::strlen(p), p) == 0; };
    if (starts("mkdir -p ") || starts("mkdir ")) {
        std::string p = unquote(cmd.substr(cmd.find(' ', starts("mkdir -p ") ? 6 : 0) + 1));
        if (starts("mkdir -p ")) p = unquote(cmd.substr(9));
        else p = unquote(cmd.substr(6));
        if (inJail(p) && mkdirs(p)) { if (ok) *ok = true; return ""; }
    } else if (starts("ls -pL --group-directories-first ")) {
        std::string p = unquote(cmd.substr(std::strlen("ls -pL --group-directories-first ")));
        if (inJail(p)) {
            std::vector<std::string> dirs, files;
            if (DIR *d = opendir(p.c_str())) {
                while (auto *e = readdir(d)) {
                    if (e->d_name[0] == '.') continue;
                    std::string full = p + (p.back() == '/' ? "" : "/") + e->d_name;
                    struct stat st;
                    if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) dirs.push_back(std::string(e->d_name) + "/");
                    else files.push_back(e->d_name);
                }
                closedir(d);
            }
            std::sort(dirs.begin(), dirs.end());
            std::sort(files.begin(), files.end());
            std::string out;
            for (auto &x : dirs) out += x + "\n";
            for (auto &x : files) out += x + "\n";
            if (ok) *ok = true;
            return out;
        }
    } else if (starts("cd ")) {
        // cd <dir>; ls [-d] [*]  (or &&): the listing of <dir> (abacus: cd <tape dir>; ls -d *)
        size_t sep = cmd.find(';');
        const size_t amp = cmd.find("&&");
        size_t sepLen = 1;
        if (amp != std::string::npos && (sep == std::string::npos || amp < sep)) { sep = amp; sepLen = 2; }
        if (sep != std::string::npos) {
            const std::string dir = unquote(cmd.substr(3, sep - 3));
            std::string rest = unquote(cmd.substr(sep + sepLen));
            if ((rest == "ls" || rest.compare(0, 3, "ls ") == 0) && inJail(dir)) {
                std::vector<std::string> names;
                if (DIR *d = opendir(dir.c_str())) {
                    while (auto *e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
                    closedir(d);
                }
                std::sort(names.begin(), names.end());
                std::string out;
                for (auto &x : names) out += x + "\n";
                if (ok) *ok = true;
                return out;
            }
        }
    } else if (starts("ls ")) {
        // plain ls <dir> (norns menu/tape.lua: ls <_path.tape>, for the next file number): the names, sorted. The
        // rest of the line is one path (the MPC home contains spaces; a norns path never does); options are skipped
        std::string rest = cmd.substr(3);
        while (rest.compare(0, 1, "-") == 0) { const size_t sp = rest.find(' '); rest = sp == std::string::npos ? "" : rest.substr(sp + 1); }
        std::string p = unquote(rest);
        if (!p.empty() && inJail(p)) {
            std::vector<std::string> names;
            if (DIR *d = opendir(p.c_str())) {
                while (auto *e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
                closedir(d);
            }
            std::sort(names.begin(), names.end());
            std::string out;
            for (auto &x : names) out += x + "\n";
            if (ok) *ok = true;
            return out;
        }
    } else if (starts("cp ") && cmd.find("*.pset") != std::string::npos) {
        // norns script.lua: cp <script>/data/*.pset <data dir>
        std::stringstream ss(cmd.substr(3));
        std::string src, dst;
        ss >> src >> dst;
        std::string dir = src.substr(0, src.rfind('/'));
        if (inJail(dir) && inJail(dst)) {
            if (DIR *d = opendir(dir.c_str())) {
                while (auto *e = readdir(d)) {
                    std::string n = e->d_name;
                    if (n.size() > 5 && n.compare(n.size() - 5, 5, ".pset") == 0) {
                        std::ifstream in(dir + "/" + n, std::ios::binary);
                        std::ofstream o(dst + (dst.back() == '/' ? "" : "/") + n, std::ios::binary);
                        o << in.rdbuf();
                    }
                }
                closedir(d);
            }
            if (ok) *ok = true;
            return "";
        }
    } else if (starts("cp ")) {
        // cp [-r|-R|-a] <src> <dst> inside the norns home; <src> may be <dir>/* (abacus copies its sounds to its
        // data folder). Paths without spaces (the norns home is /tmp/nornshome on the MPC)
        std::stringstream ss(cmd.substr(3));
        std::vector<std::string> args;
        std::string tok;
        bool recursive = false;
        while (ss >> tok) {
            if (tok[0] == '-') { if (tok.find_first_of("rRa") != std::string::npos) recursive = true; continue; }
            args.push_back(unquote(tok));
        }
        if (args.size() == 2) {
            namespace fs = std::filesystem;
            std::string src = args[0], dst = args[1];
            const bool all = src.size() > 2 && src.compare(src.size() - 2, 2, "/*") == 0;
            if (all) src.erase(src.size() - 2);
            if (inJail(src) && inJail(dst)) {
                std::error_code ec;
                const auto opts = fs::copy_options::overwrite_existing | (recursive ? fs::copy_options::recursive : fs::copy_options::none);
                if (all) {
                    fs::create_directories(dst, ec);
                    for (auto &e : fs::directory_iterator(src, ec)) {
                        if (e.is_directory() && !recursive) continue;
                        fs::copy(e.path(), fs::path(dst) / e.path().filename(), opts, ec);
                    }
                } else {
                    fs::copy(src, dst, opts, ec);
                }
                if (ok) *ok = !ec;
                return "";
            }
        }
    } else if (starts("find ~/dust/code/ -mindepth 2")) {
        // norns script list (lua/core/menu/select.lua): every .lua below dust/code at depth >= 2, without
        // lib/data/crow/test/docs folders and .git, relative to dust/code, sorted
        std::vector<std::string> found;
        std::function<void(const std::string &, const std::string &, int)> walk = [&](const std::string &dir, const std::string &rel, int depth) {
            if (depth > 6) return;
            DIR *d = opendir(dir.c_str());
            if (!d) return;
            while (auto *e = readdir(d)) {
                std::string n = e->d_name;
                if (n == "." || n == ".." || n == ".git") continue;
                std::string full = dir + "/" + n, r = rel.empty() ? n : rel + "/" + n;
                struct stat st;
                if (stat(full.c_str(), &st) != 0) continue;
                if (S_ISDIR(st.st_mode)) walk(full, r, depth + 1);
                else if (depth >= 1 && n.size() > 4 && n.compare(n.size() - 4, 4, ".lua") == 0) {
                    bool skip = false;
                    for (const char *x : {"/lib/", "/data/", "/crow/", "/test/", "/docs/"}) if (("/" + r).find(x) != std::string::npos) skip = true;
                    if (!skip) found.push_back(r);
                }
            }
            closedir(d);
        };
        walk(opt_.home + "/dust/code", "", 0);
        std::sort(found.begin(), found.end());
        std::string out;
        for (auto &f : found) out += f + "\n";
        if (ok) *ok = true;
        return out;
    } else if (starts("rm ")) {
        std::string rest = cmd.substr(3);
        bool recursive = false;
        if (rest.compare(0, 3, "-r ") == 0 || rest.compare(0, 4, "-rf ") == 0) { recursive = true; rest = rest.substr(rest.find(' ') + 1); }
        std::string p = unquote(rest);
        std::string dust = opt_.home + "/dust/";
        if (inJail(p) && p.compare(0, dust.size(), dust) == 0 && p.size() > dust.size()) {
            if (recursive) {
                std::string inner = "rm -rf '" + p + "'";   // removal confined to <home>/dust/<something>
                (void)!system(inner.c_str());
            } else {
                unlink(p.c_str());
            }
            if (ok) *ok = true;
            return "";
        }
    }
    if (opt_.log) std::fprintf(opt_.log, "nornsrt: shell command refused: %s\n", cmd.c_str());
    return "";
}

// ------------------------------------------------------------------------------------------------ primitives

#define PRIM(name) static int p_##name(lua_State *L)
#define TRACE(fname) rt(L)->trace(fname, lua_gettop(L), 1)

// --- softcut (oracle.cc -> crone_* -> Commands; names from crone_param_dispatch.cpp)
static const std::map<std::string, Id> kCutParam = {
    {"play_flag", Id::SET_CUT_PLAY_FLAG}, {"rate", Id::SET_CUT_RATE}, {"loop_start", Id::SET_CUT_LOOP_START},
    {"loop_end", Id::SET_CUT_LOOP_END}, {"loop_flag", Id::SET_CUT_LOOP_FLAG}, {"fade_time", Id::SET_CUT_FADE_TIME},
    {"rec_level", Id::SET_CUT_REC_LEVEL}, {"pre_level", Id::SET_CUT_PRE_LEVEL}, {"rec_flag", Id::SET_CUT_REC_FLAG},
    {"rec_offset", Id::SET_CUT_REC_OFFSET}, {"position", Id::SET_CUT_POSITION},
    {"pre_filter_fc", Id::SET_CUT_PRE_FILTER_FC}, {"pre_filter_fc_mod", Id::SET_CUT_PRE_FILTER_FC_MOD},
    {"pre_filter_rq", Id::SET_CUT_PRE_FILTER_RQ}, {"pre_filter_lp", Id::SET_CUT_PRE_FILTER_LP},
    {"pre_filter_hp", Id::SET_CUT_PRE_FILTER_HP}, {"pre_filter_bp", Id::SET_CUT_PRE_FILTER_BP},
    {"pre_filter_br", Id::SET_CUT_PRE_FILTER_BR}, {"pre_filter_dry", Id::SET_CUT_PRE_FILTER_DRY},
    {"post_filter_fc", Id::SET_CUT_POST_FILTER_FC}, {"post_filter_rq", Id::SET_CUT_POST_FILTER_RQ},
    {"post_filter_lp", Id::SET_CUT_POST_FILTER_LP}, {"post_filter_hp", Id::SET_CUT_POST_FILTER_HP},
    {"post_filter_bp", Id::SET_CUT_POST_FILTER_BP}, {"post_filter_br", Id::SET_CUT_POST_FILTER_BR},
    {"post_filter_dry", Id::SET_CUT_POST_FILTER_DRY}, {"level_slew_time", Id::SET_CUT_LEVEL_SLEW_TIME},
    {"pan_slew_time", Id::SET_CUT_PAN_SLEW_TIME}, {"recpre_slew_time", Id::SET_CUT_RECPRE_SLEW_TIME},
    {"rate_slew_time", Id::SET_CUT_RATE_SLEW_TIME},
};

PRIM(cut_param) {
    TRACE("cut_param");
    Runtime *r = rt(L);
    std::string name = luaL_checkstring(L, 1);
    int voice = intArg(L, 2) - 1;
    float v = numArg(L, 3);
    if (voice < 0 || voice >= crone::SoftcutClient::NumVoices) return 0;
    if (name == "phase_quant") { r->cut_->setPhaseQuant(voice, v); r->note("cp", name, voice, 0, v); return 0; }   // crone calls these directly
    if (name == "phase_offset") { r->cut_->setPhaseOffset(voice, v); r->note("cp", name, voice, 0, v); return 0; }
    auto it = kCutParam.find(name);
    if (it == kCutParam.end()) { if (r->opt_.log) std::fprintf(r->opt_.log, "unknown softcut parameter:%s\n", name.c_str()); return 0; }
    r->cut_->commands.post(it->second, voice, v);
    if (name != "position") r->note("cp", name, voice, 0, v);   // positions are saved as they are at save time
    return 0;
}
PRIM(cut_param_ii) {
    TRACE("cut_param_ii");
    std::string name = luaL_checkstring(L, 1);
    int a = intArg(L, 2) - 1, b = intArg(L, 3) - 1;
    if (name == "buffer") { rt(L)->cut_->commands.post(Id::SET_CUT_BUFFER, a, b); rt(L)->note("ii", name, a, b, 0); }
    return 0;
}
PRIM(cut_param_iif) {
    TRACE("cut_param_iif");
    std::string name = luaL_checkstring(L, 1);
    int a = intArg(L, 2) - 1, b = intArg(L, 3) - 1;
    if (name == "voice_sync") rt(L)->cut_->commands.post(Id::SET_CUT_VOICE_SYNC, a, b, numArg(L, 4));
    return 0;
}
PRIM(level_cut) { TRACE("level_cut"); rt(L)->cut_->commands.post(Id::SET_LEVEL_CUT, intArg(L, 1) - 1, numArg(L, 2)); rt(L)->note("lc", "-", intArg(L, 1) - 1, 0, numArg(L, 2)); return 0; }
PRIM(pan_cut) { TRACE("pan_cut"); rt(L)->cut_->commands.post(Id::SET_PAN_CUT, intArg(L, 1) - 1, numArg(L, 2)); rt(L)->note("pc", "-", intArg(L, 1) - 1, 0, numArg(L, 2)); return 0; }
PRIM(level_input_cut) { TRACE("level_input_cut"); rt(L)->cut_->commands.post(Id::SET_LEVEL_IN_CUT, intArg(L, 1) - 1, intArg(L, 2) - 1, numArg(L, 3)); rt(L)->note("li", "-", intArg(L, 1) - 1, intArg(L, 2) - 1, numArg(L, 3)); return 0; }
PRIM(level_cut_cut) { TRACE("level_cut_cut"); rt(L)->cut_->commands.post(Id::SET_LEVEL_CUT_CUT, intArg(L, 1) - 1, intArg(L, 2) - 1, numArg(L, 3)); rt(L)->note("lcc", "-", intArg(L, 1) - 1, intArg(L, 2) - 1, numArg(L, 3)); return 0; }
PRIM(cut_enable) { TRACE("cut_enable"); rt(L)->cut_->commands.post(Id::SET_ENABLED_CUT, intArg(L, 1) - 1, numArg(L, 2)); rt(L)->note("en", "-", intArg(L, 1) - 1, 0, numArg(L, 2)); return 0; }
PRIM(cut_buffer_clear) { TRACE("cut_buffer_clear"); auto *c = rt(L)->cut_; c->clearBuffer(0); c->clearBuffer(1); return 0; }
PRIM(cut_buffer_clear_channel) { TRACE("cut_buffer_clear_channel"); rt(L)->cut_->clearBuffer(intArg(L, 1) - 1); return 0; }
PRIM(cut_buffer_clear_region) {
    TRACE("cut_buffer_clear_region");
    auto *c = rt(L)->cut_;
    float s = numArg(L, 1), d = numArg(L, 2, -1), f = numArg(L, 3), p = numArg(L, 4);
    c->clearBufferWithFade(0, s, d, f, p); c->clearBufferWithFade(1, s, d, f, p);
    return 0;
}
PRIM(cut_buffer_clear_region_channel) {
    TRACE("cut_buffer_clear_region_channel");
    rt(L)->cut_->clearBufferWithFade(intArg(L, 1) - 1, numArg(L, 2), numArg(L, 3, -1), numArg(L, 4), numArg(L, 5));
    return 0;
}
PRIM(cut_buffer_copy_mono) {
    TRACE("cut_buffer_copy_mono");
    rt(L)->cut_->copyBuffer(intArg(L, 1) - 1, intArg(L, 2) - 1, numArg(L, 3), numArg(L, 4), numArg(L, 5, -1), numArg(L, 6), numArg(L, 7), intArg(L, 8) != 0);
    return 0;
}
PRIM(cut_buffer_copy_stereo) {
    TRACE("cut_buffer_copy_stereo");
    auto *c = rt(L)->cut_;
    for (int ch = 0; ch < 2; ch++) c->copyBuffer(ch, ch, numArg(L, 1), numArg(L, 2), numArg(L, 3, -1), numArg(L, 4), numArg(L, 5), intArg(L, 6) != 0);
    return 0;
}
static bool fileAllowed(Runtime *r, const std::string &p) { return r->inJail(p); }
PRIM(cut_buffer_read_mono) {
    TRACE("cut_buffer_read_mono");
    Runtime *r = rt(L);
    std::string path = r->mapPath(luaL_checkstring(L, 1));
    if (!fileAllowed(r, path)) return 0;
    r->cut_->readBufferMono(path, numArg(L, 2), numArg(L, 3), numArg(L, 4, -1), intArg(L, 5, 1) - 1, intArg(L, 6, 1) - 1, numArg(L, 7), numArg(L, 8, 1));
    return 0;
}
PRIM(cut_buffer_read_stereo) {
    TRACE("cut_buffer_read_stereo");
    Runtime *r = rt(L);
    std::string path = r->mapPath(luaL_checkstring(L, 1));
    if (!fileAllowed(r, path)) return 0;
    r->cut_->readBufferStereo(path, numArg(L, 2), numArg(L, 3), numArg(L, 4, -1), numArg(L, 5), numArg(L, 6, 1));
    return 0;
}
PRIM(cut_buffer_write_mono) {
    TRACE("cut_buffer_write_mono");
    Runtime *r = rt(L);
    std::string path = r->mapPath(luaL_checkstring(L, 1));
    if (!fileAllowed(r, path)) return 0;
    r->cut_->writeBufferMono(path, numArg(L, 2), numArg(L, 3, -1), intArg(L, 4, 1) - 1);
    return 0;
}
PRIM(cut_buffer_write_stereo) {
    TRACE("cut_buffer_write_stereo");
    Runtime *r = rt(L);
    std::string path = r->mapPath(luaL_checkstring(L, 1));
    if (!fileAllowed(r, path)) return 0;
    r->cut_->writeBufferStereo(path, numArg(L, 2), numArg(L, 3, -1));
    return 0;
}
PRIM(cut_buffer_render) {
    TRACE("cut_buffer_render");
    Runtime *r = rt(L);
    int ch = intArg(L, 1) - 1;
    r->cut_->renderSamples(ch, numArg(L, 2), numArg(L, 3), intArg(L, 4), [r, ch](float secPerSample, float start, size_t n, float *s) {
        std::vector<float> data(s, s + n);   // disk worker thread: copy, hand over to the control thread
        r->post([r, ch, secPerSample, start, data] {
            lua_State *L = r->L_;
            lua_getglobal(L, "_norns");
            lua_getfield(L, -1, "softcut_render");
            lua_remove(L, -2);
            lua_pushinteger(L, ch + 1);
            lua_pushnumber(L, start);
            lua_pushnumber(L, secPerSample);
            lua_createtable(L, (int)data.size(), 0);
            for (size_t i = 0; i < data.size(); i++) { lua_pushnumber(L, data[i]); lua_rawseti(L, -2, (lua_Integer)i + 1); }
            lua_pcall(L, 4, 0, 0) == LUA_OK || (lua_pop(L, 1), true);
        });
    });
    return 0;
}
PRIM(cut_query_position) {
    TRACE("cut_query_position");
    Runtime *r = rt(L);
    int i = intArg(L, 1) - 1;
    float pos = r->cut_->getPosition(i);
    r->post([r, i, pos] {
        lua_State *L = r->L_;
        lua_getglobal(L, "_norns");
        lua_getfield(L, -1, "softcut_position");
        lua_remove(L, -2);
        lua_pushinteger(L, i + 1);
        lua_pushnumber(L, pos);
        lua_pcall(L, 2, 0, 0) == LUA_OK || (lua_pop(L, 1), true);
    });
    return 0;
}
PRIM(cut_reset) {
    TRACE("cut_reset");
    rt(L)->clearLedger();   // softcut.reset: a fresh voice state
    auto *c = rt(L)->cut_;
    c->clearBuffer(0, 0, -1);
    c->clearBuffer(1, 0, -1);
    c->resetPending.store(true);
    c->phaseEventsOn.store(false);
    return 0;
}
PRIM(poll_start_cut_phase) { TRACE("poll_start_cut_phase"); rt(L)->cut_->phaseEventsOn.store(true); return 0; }
PRIM(poll_stop_cut_phase) { TRACE("poll_stop_cut_phase"); rt(L)->cut_->phaseEventsOn.store(false); return 0; }

// --- mixer subset (MixerClient levels)
#define LEVEL(name, member) PRIM(name) { TRACE(#name); rt(L)->member.store(numArg(L, 1)); return 0; }
LEVEL(level_adc, levelAdc_)
LEVEL(level_dac, levelDac_)
LEVEL(level_ext, levelExt_)
LEVEL(level_cut_master, levelCutMaster_)
LEVEL(level_monitor, levelMonitor_)
LEVEL(level_adc_cut, levelAdcCut_)
LEVEL(level_ext_cut, levelExtCut_)
LEVEL(level_tape_cut, levelTapeCut_)
LEVEL(level_monitor_rev, levelMonitorRev_)
LEVEL(level_ext_rev, levelExtRev_)
LEVEL(level_cut_rev, levelCutRev_)
LEVEL(level_rev_dac, levelRevDac_)
LEVEL(comp_mix, compMix_)
LEVEL(level_tape, levelTape_)
LEVEL(level_tape_rev, levelTapeRev_)
// --- tape (matron weaver/oracle -> crone MixerClient): files only inside the norns home
static bool tapeFlag(lua_State *L, int i) { return lua_isboolean(L, i) ? lua_toboolean(L, i) != 0 : (int)luaL_checknumber(L, i) != 0; }
static void postTapeFile(Runtime *r, const char *fn, const std::string &path, bool nil) {
    r->post([r, fn, path, nil] {
        lua_State *L = r->L_;
        lua_getglobal(L, "_norns"); lua_getfield(L, -1, fn); lua_remove(L, -2);
        if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return; }
        if (nil) lua_pushnil(L); else lua_pushstring(L, path.c_str());
        lua_pcall(L, 1, 0, 0) == LUA_OK || (lua_pop(L, 1), true);
    });
}
PRIM(tape_record_open) {
    TRACE("tape_record_open");
    Runtime *r = rt(L);
    const std::string path = r->mapPath(luaL_checkstring(L, 1));
    if (!r->inJail(path)) { r->lastError_ = "tape: path outside the norns home: " + path; r->errors_++; return 0; }
    mkdirs(path.substr(0, path.find_last_of('/')));
    // crone opens at its default 48 kHz; here the file takes the host's rate so it plays back at pitch
    r->fx_->tape.writer.open(path, JACK_MAX_FRAMES, (int)r->opt_.sampleRate, 24);
    postTapeFile(r, "tape_rec_file", path, false);
    return 0;
}
PRIM(tape_record_start) { TRACE("tape_record_start"); rt(L)->fx_->tape.writer.start(); return 0; }
PRIM(tape_record_pause) { TRACE("tape_record_pause"); rt(L)->fx_->tape.pauseRecord(tapeFlag(L, 1)); return 0; }
PRIM(tape_record_stop) { TRACE("tape_record_stop"); rt(L)->fx_->tape.writer.stop(); return 0; }
PRIM(tape_play_open) {
    TRACE("tape_play_open");
    Runtime *r = rt(L);
    const std::string path = r->mapPath(luaL_checkstring(L, 1));
    if (!r->inJail(path)) { r->lastError_ = "tape: path outside the norns home: " + path; r->errors_++; return 0; }
    r->fx_->tape.reader.open(path);
    postTapeFile(r, "tape_play_file", path, false);
    return 0;
}
PRIM(tape_play_start) { TRACE("tape_play_start"); rt(L)->fx_->tape.reader.start(); return 0; }
PRIM(tape_play_pause) { TRACE("tape_play_pause"); rt(L)->fx_->tape.pausePlayback(tapeFlag(L, 1)); return 0; }
PRIM(tape_play_stop) { TRACE("tape_play_stop"); rt(L)->fx_->tape.reader.stop(); return 0; }
PRIM(tape_play_loop) { TRACE("tape_play_loop"); rt(L)->fx_->tape.setLooping(tapeFlag(L, 1)); return 0; }
PRIM(tape_pause) { TRACE("tape_pause"); Runtime *r = rt(L); r->fx_->tape.pauseRecord(true); r->fx_->tape.pausePlayback(true); return 0; }
PRIM(tape_resume) { TRACE("tape_resume"); Runtime *r = rt(L); r->fx_->tape.pauseRecord(false); r->fx_->tape.pausePlayback(false); return 0; }
PRIM(tape_loop) { TRACE("tape_loop"); rt(L)->fx_->tape.setLooping(tapeFlag(L, 1)); return 0; }
PRIM(poll_start_tape) { TRACE("poll_start_tape"); rt(L)->tapePollOn_ = true; return 0; }
PRIM(poll_stop_tape) { TRACE("poll_stop_tape"); rt(L)->tapePollOn_ = false; return 0; }
PRIM(rev_on) { TRACE("rev_on"); rt(L)->revOn_.store(true); return 0; }
PRIM(rev_off) { TRACE("rev_off"); rt(L)->revOn_.store(false); return 0; }
PRIM(comp_on) { TRACE("comp_on"); rt(L)->compOn_.store(true); return 0; }
PRIM(comp_off) { TRACE("comp_off"); rt(L)->compOn_.store(false); return 0; }
// crone OscInterface /set/param/reverb/<name>, /set/param/compressor/<name>
static int fxParam(lua_State *L, std::atomic<float> *dst, const char *const *names, int n) {
    Runtime *r = rt(L);
    const std::string name = luaL_checkstring(L, 1);
    for (int i = 0; i < n; i++)
        if (name == names[i]) { dst[i].store(numArg(L, 2)); r->fxParamSeq_.fetch_add(1); break; }
    return 0;
}
PRIM(rev_param) {
    TRACE("rev_param");
    static const char *const names[] = {"pre_del", "lf_fc", "low_rt60", "mid_rt60", "hf_damp"};
    return fxParam(L, rt(L)->revParam_, names, 5);
}
PRIM(comp_param) {
    TRACE("comp_param");
    static const char *const names[] = {"ratio", "threshold", "attack", "release", "gain_pre", "gain_post"};
    return fxParam(L, rt(L)->compParam_, names, 6);
}

// --- metros (matron metro.cc: first bang one period after start; stage from init_stage; stop after count)
PRIM(metro_start) {
    TRACE("metro_start");
    Runtime *r = rt(L);
    int idx = intArg(L, 1) - 1;
    if (idx < 0 || idx >= (int)r->metros_.size()) return 0;
    auto &m = r->metros_[idx];
    double secs = lua_gettop(L) > 1 ? luaL_checknumber(L, 2) : -1;
    if (secs > 0) m.period = secs;
    m.count = lua_gettop(L) > 2 ? (int)luaL_checkinteger(L, 3) : -1;
    int stage = lua_gettop(L) > 3 ? (int)luaL_checkinteger(L, 4) - 1 : 0;
    m.stage = stage > 0 ? stage : 0;
    m.running = true;
    m.next = r->now_ + m.period;
    return 0;
}
PRIM(metro_stop) { TRACE("metro_stop"); Runtime *r = rt(L); int i = intArg(L, 1) - 1; if (i >= 0 && i < (int)r->metros_.size()) r->metros_[i].running = false; return 0; }
PRIM(metro_set_time) { TRACE("metro_set_time"); Runtime *r = rt(L); int i = intArg(L, 1) - 1; if (i >= 0 && i < (int)r->metros_.size()) r->metros_[i].period = numArg(L, 2); return 0; }

// --- clock (clock_scheduler.cc)
static double nextClockBeat(double clockBeat, double syncBeat, double offset) {
    const double eps = 1.1920928955078125e-07;   // FLT_EPSILON
    double nb = std::ceil((clockBeat + eps) / syncBeat) * syncBeat + offset;
    while (nb < clockBeat + eps) nb += syncBeat;
    return std::fmax(nb, 0);
}
PRIM(clock_schedule_sleep) {
    TRACE("clock_schedule_sleep");
    Runtime *r = rt(L);
    long id = (long)luaL_checkinteger(L, 1);
    Runtime::ClockWait w; w.sync = false; w.at = r->now_ + luaL_checknumber(L, 2);
    for (auto &c : r->clocks_) if (c.first == id) { c.second = w; return 0; }
    r->clocks_.push_back({id, w});
    return 0;
}
PRIM(clock_schedule_sync) {
    TRACE("clock_schedule_sync");
    Runtime *r = rt(L);
    long id = (long)luaL_checkinteger(L, 1);
    double beat = luaL_checknumber(L, 2);
    double off = lua_isnoneornil(L, 3) ? 0 : luaL_checknumber(L, 3);
    Runtime::ClockWait w; w.sync = true; w.syncBeat = beat > 0 ? beat : 1e-9; w.syncOffset = off;
    w.beat = nextClockBeat(r->beats(), w.syncBeat, off);
    for (auto &c : r->clocks_) if (c.first == id) { c.second = w; return 0; }
    r->clocks_.push_back({id, w});
    return 0;
}
PRIM(clock_cancel) {
    TRACE("clock_cancel");
    Runtime *r = rt(L);
    long id = (long)luaL_checkinteger(L, 1);
    r->clocks_.erase(std::remove_if(r->clocks_.begin(), r->clocks_.end(), [id](auto &c) { return c.first == id; }), r->clocks_.end());
    return 0;
}
PRIM(clock_internal_set_tempo) {   // the internal clock's tempo; the beat line only while it is the source
    TRACE("clock_internal_set_tempo");
    Runtime *r = rt(L);
    r->internalTempo_ = luaL_checknumber(L, 1);
    if (r->clockSource_ != 2) r->setTempo(r->internalTempo_);   // midi and crow are not implemented: internal
    return 0;
}
PRIM(clock_set_source) {
    TRACE("clock_set_source");
    Runtime *r = rt(L);
    const int was = r->clockSource_;
    r->clockSource_ = std::max(0, std::min(3, (int)luaL_checkinteger(L, 1)));
    if (r->clockSource_ != 2) {
        r->hostEngaged_ = false;
        if (was == 2) r->setTempo(r->internalTempo_);
    } else if (!r->host_.valid) r->setTempo(r->linkTempo_);   // no host (CLI): a link session of one
    return 0;
}
PRIM(clock_link_set_tempo) {   // the host leads; without one, this is the tempo
    TRACE("clock_link_set_tempo");
    Runtime *r = rt(L);
    r->linkTempo_ = luaL_checknumber(L, 1);
    if (r->clockSource_ == 2 && !r->host_.valid) r->setTempo(r->linkTempo_);
    return 0;
}
PRIM(clock_link_set_quantum) { TRACE("clock_link_set_quantum"); Runtime *r = rt(L); const double q = luaL_checknumber(L, 1); if (q >= 1) r->linkQuantum_ = q; return 0; }
PRIM(clock_link_set_start_stop_sync) {
    TRACE("clock_link_set_start_stop_sync");
    rt(L)->linkStartStop_ = lua_isboolean(L, 1) ? lua_toboolean(L, 1) != 0 : luaL_checknumber(L, 1) != 0;
    return 0;
}
PRIM(clock_link_get_number_of_peers) { TRACE("clock_link_get_number_of_peers"); lua_pushinteger(L, rt(L)->host_.valid ? 1 : 0); return 1; }
PRIM(clock_get_time_beats) { TRACE("clock_get_time_beats"); lua_pushnumber(L, rt(L)->beats()); return 1; }
PRIM(clock_get_tempo) { TRACE("clock_get_tempo"); lua_pushnumber(L, rt(L)->tempo_); return 1; }
PRIM(get_time) {
    TRACE("get_time");
    double t = rt(L)->now_;
    lua_pushinteger(L, (lua_Integer)t);
    lua_pushinteger(L, (lua_Integer)((t - std::floor(t)) * 1e6));
    return 2;
}

// --- polls
PRIM(start_poll) { TRACE("start_poll"); Runtime *r = rt(L); int i = intArg(L, 1) - 1; if (i >= 0 && i < (int)r->polls_.size()) { r->polls_[i].running = true; r->polls_[i].next = r->now_ + r->polls_[i].period; } return 0; }
PRIM(stop_poll) { TRACE("stop_poll"); Runtime *r = rt(L); int i = intArg(L, 1) - 1; if (i >= 0 && i < (int)r->polls_.size()) r->polls_[i].running = false; return 0; }
PRIM(set_poll_time) { TRACE("set_poll_time"); Runtime *r = rt(L); int i = intArg(L, 1) - 1; if (i >= 0 && i < (int)r->polls_.size()) r->polls_[i].period = std::max(0.001f, numArg(L, 2, 0.1f)); return 0; }
static float pollValue(Runtime *r, int i) {
    switch (i) {
    case 2: return r->ampIn_[0].load(); case 3: return r->ampIn_[1].load();
    case 4: return r->ampOut_[0].load(); case 5: return r->ampOut_[1].load();
    default: return 0.f;   // cpu, pitch: not measured yet
    }
}
static void deliverPoll(Runtime *r, int i) {
    lua_State *L = r->L_;
    lua_getglobal(L, "_norns");
    lua_getfield(L, -1, "poll");
    lua_remove(L, -2);
    lua_pushinteger(L, i + 1);
    lua_pushnumber(L, pollValue(r, i));
    lua_pcall(L, 2, 0, 0) == LUA_OK || (lua_pop(L, 1), true);
}
PRIM(request_poll_value) { TRACE("request_poll_value"); Runtime *r = rt(L); int i = intArg(L, 1) - 1; if (i >= 0 && i < (int)r->polls_.size()) r->post([r, i] { deliverPoll(r, i); }); return 0; }

// --- engines (native): None and TestSine (sc/engines/Engine_TestSine.sc: commands hz, amp)

struct EngineDesc { const char *name; std::vector<std::pair<const char *, const char *>> commands; };
// the native engines, then (with scsynth) the SuperCollider ones of sc_engines.cpp
static const std::vector<EngineDesc> &engineList() {
    static const std::vector<EngineDesc> list = [] {
        std::vector<EngineDesc> v = {{"None", {}}, {"TestSine", {{"hz", "f"}, {"amp", "f"}}},
                                     {"SimpleDelay", {{"threshold", "f"}}}};   // oooooo lib/Engine_SimpleDelay.sc
#ifdef NORNSRT_SC
        for (auto &d : sce::engines()) v.push_back({d.name, d.commands});
#endif
        return v;
    }();
    return list;
}
static int engineIdOf(const std::string &n) {
    if (n == "TestSine") return 1;
    if (n == "SimpleDelay") return 2;
#ifdef NORNSRT_SC
    if (sce::find(n)) return 3;
#endif
    return 0;
}

PRIM(report_engines) {
    TRACE("report_engines");
    Runtime *r = rt(L);
    r->post([r] {
        lua_State *L = r->L_;
        lua_getglobal(L, "_norns"); lua_getfield(L, -1, "report"); lua_getfield(L, -1, "engines"); lua_remove(L, -2); lua_remove(L, -2);
        lua_createtable(L, (int)engineList().size(), 0);
        for (size_t i = 0; i < engineList().size(); i++) { lua_pushstring(L, engineList()[i].name); lua_rawseti(L, -2, (lua_Integer)i + 1); }
        lua_pushinteger(L, (lua_Integer)engineList().size());
        lua_pcall(L, 2, 0, 0) == LUA_OK || (lua_pop(L, 1), true);
    });
    return 0;
}
// a problem with the script that is not a Lua error (a missing engine): counted and shown like one
PRIM(nornsrt_problem) {
    Runtime *r = rt(L);
    r->lastError_ = luaL_checkstring(L, 1);
    r->errors_++;
    if (r->opt_.log) std::fprintf(r->opt_.log, "### %s\n", r->lastError_.c_str());
    return 0;
}

PRIM(load_engine) {
    TRACE("load_engine");
    Runtime *r = rt(L);
    std::string name = luaL_checkstring(L, 1);
    r->post([r, name] {
        const EngineDesc *e = &engineList()[0];
        for (auto &d : engineList()) if (name == d.name) e = &d;
        r->engineName_ = e->name;
        r->engineId_.store(engineIdOf(r->engineName_));
#ifdef NORNSRT_SC
        r->scStop();
        if (const sce::Desc *d = sce::find(r->engineName_)) r->scStart(*d);
#endif
        r->coyoteReady_ = false;
        r->sineAmp_.store(0.5f);   // TestSine's default amp (Engine_TestSine.sc)
        if (r->engineName_ != "TestSine") r->sineAmp_.store(0.f);
        lua_State *L = r->L_;
        auto pushReport = [L](const char *fn) { lua_getglobal(L, "_norns"); lua_getfield(L, -1, "report"); lua_getfield(L, -1, fn); lua_remove(L, -2); lua_remove(L, -2); };
        pushReport("commands");   // w_handle_engine_loaded: commands {name, format}, polls {idx, name, type}, did_engine_load
        lua_createtable(L, (int)e->commands.size(), 0);
        for (size_t i = 0; i < e->commands.size(); i++) {
            lua_createtable(L, 2, 0);
            lua_pushstring(L, e->commands[i].first); lua_rawseti(L, -2, 1);
            lua_pushstring(L, e->commands[i].second); lua_rawseti(L, -2, 2);
            lua_rawseti(L, -2, (lua_Integer)i + 1);
        }
        lua_pushinteger(L, (lua_Integer)e->commands.size());
        lua_pcall(L, 2, 0, 0) == LUA_OK || (lua_pop(L, 1), true);
        pushReport("polls");
        lua_createtable(L, (int)r->polls_.size(), 0);
        for (size_t i = 0; i < r->polls_.size(); i++) {
            lua_createtable(L, 3, 0);
            lua_pushinteger(L, (lua_Integer)i + 1); lua_rawseti(L, -2, 1);
            lua_pushstring(L, r->polls_[i].name.c_str()); lua_rawseti(L, -2, 2);
            lua_pushstring(L, "value"); lua_rawseti(L, -2, 3);
            lua_rawseti(L, -2, (lua_Integer)i + 1);
        }
        lua_pushinteger(L, (lua_Integer)r->polls_.size());
        lua_pcall(L, 2, 0, 0) == LUA_OK || (lua_pop(L, 1), true);
        pushReport("did_engine_load");
        if (lua_pcall(L, 0, 0, 0) != LUA_OK) { r->errors_++; r->lastError_ = lua_tostring(L, -1); lua_pop(L, 1); }
    });
    return 0;
}
PRIM(free_engine) {
    TRACE("free_engine");
    Runtime *r = rt(L);
    r->engineName_ = "None"; r->engineId_.store(0); r->sineAmp_.store(0.f);
#ifdef NORNSRT_SC
    r->scStop();
#endif
    return 0;
}
PRIM(send_command) {
    TRACE("send_command");
    Runtime *r = rt(L);
    int idx = intArg(L, 1) - 1;
    if (r->engineName_ == "SimpleDelay" && idx == 0) r->onsetThresholdDb_.store(numArg(L, 2, -60));
    if (r->engineName_ == "TestSine") {
        if (idx == 0) r->sineHz_.store(numArg(L, 2, 220));
        if (idx == 1) r->sineAmp_.store(numArg(L, 2, 0.5f));
    }
#ifdef NORNSRT_SC
    if (r->scEngine_) {
        double args[8];
        const int n = std::min(8, std::max(0, lua_gettop(L) - 1));
        for (int i = 0; i < n; i++) args[i] = lua_isnumber(L, i + 2) ? lua_tonumber(L, i + 2) : 0;
        r->scEngine_->command(idx, args, n, [r](const std::vector<uint8_t> &p) { r->scSend(p); });
    }
#endif
    return 0;
}

// --- system
PRIM(execute) { TRACE("execute"); std::string out = rt(L)->execute(luaL_checkstring(L, 1)); lua_pushstring(L, out.c_str()); return 1; }
PRIM(system_cmd) {
    TRACE("system_cmd");
    Runtime *r = rt(L);
    std::string out = r->execute(luaL_checkstring(L, 1));
    if (lua_isfunction(L, 2)) {
        lua_pushvalue(L, 2);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        r->post([r, ref, out] {
            lua_State *L = r->L_;
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            luaL_unref(L, LUA_REGISTRYINDEX, ref);
            lua_pushstring(L, out.c_str());
            lua_pcall(L, 1, 0, 0) == LUA_OK || (lua_pop(L, 1), true);
        });
    }
    lua_pushboolean(L, 1);
    return 1;
}
PRIM(system_glob) {
    TRACE("system_glob");
    Runtime *r = rt(L);
    std::string pat = r->mapPath(luaL_checkstring(L, 1));
    lua_newtable(L);
    if (!r->inJail(pat)) return 1;
    // norns mods (dust/code/*/lib/mod.lua) are system extensions this runtime does not load; and norns' Mods.scan uses
    // the code path as a Lua pattern, which fails for paths with '-' (the MPC's "monome - VST - norns" folder)
    static const std::string kMods = "/lib/mod.lua";
    if (pat.size() >= kMods.size() && pat.compare(pat.size() - kMods.size(), kMods.size(), kMods) == 0) return 1;
    glob_t g{};
    if (glob(pat.c_str(), GLOB_MARK, nullptr, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc; i++) { lua_pushstring(L, g.gl_pathv[i]); lua_rawseti(L, -2, (lua_Integer)i + 1); }
    }
    globfree(&g);
    return 1;
}
PRIM(sound_file_inspect) {
    TRACE("sound_file_inspect");
    Runtime *r = rt(L);
    std::string p = r->mapPath(luaL_checkstring(L, 1));
    if (!r->inJail(p)) { lua_pushinteger(L, 0); lua_pushinteger(L, 0); lua_pushinteger(L, 0); return 3; }
    SndfileHandle f(p);
    lua_pushinteger(L, f.channels());
    lua_pushinteger(L, f.frames());
    lua_pushinteger(L, f.samplerate());
    return 3;
}
PRIM(platform) { TRACE("platform"); lua_pushinteger(L, 2); return 1; }
PRIM(platform_false) { lua_pushboolean(L, 0); return 1; }
PRIM(audio_get_cpu_load) { lua_pushnumber(L, 0); return 1; }
PRIM(zero) { lua_pushinteger(L, 0); return 1; }
PRIM(empty_table) { lua_newtable(L); return 1; }
// --- screen (matron screen.cc via weaver.cc argument conventions)
#define SCR rt(L)->screen()
PRIM(text_extents) { TRACE("screen_text_extents"); double w, h; SCR.textExtents(luaL_optstring(L, 1, ""), w, h); lua_pushinteger(L, (lua_Integer)w); lua_pushinteger(L, (lua_Integer)h); return 2; }
PRIM(current_point) { TRACE("screen_current_point"); double x, y; SCR.currentPoint(x, y); lua_pushnumber(L, x); lua_pushnumber(L, y); return 2; }
PRIM(screen_peek) { TRACE("screen_peek"); std::string s = SCR.peek(intArg(L, 1), intArg(L, 2), intArg(L, 3), intArg(L, 4)); lua_pushlstring(L, s.data(), s.size()); return 1; }
PRIM(screen_poke) { TRACE("screen_poke"); size_t n = 0; const char *s = luaL_checklstring(L, 5, &n); int w = intArg(L, 3), h = intArg(L, 4); if ((size_t)(w * h) <= n) SCR.poke(intArg(L, 1), intArg(L, 2), w, h, (const unsigned char *)s); return 0; }
PRIM(screen_update) { TRACE("screen_update"); SCR.publish(); return 0; }
PRIM(screen_level) { TRACE("screen_level"); SCR.level(intArg(L, 1)); return 0; }
PRIM(screen_line_width) { TRACE("screen_line_width"); SCR.lineWidth(numArg(L, 1, 1)); return 0; }
PRIM(screen_line_cap) { TRACE("screen_line_cap"); SCR.lineCap(luaL_optstring(L, 1, "butt")); return 0; }
PRIM(screen_line_join) { TRACE("screen_line_join"); SCR.lineJoin(luaL_optstring(L, 1, "miter")); return 0; }
PRIM(screen_miter_limit) { TRACE("screen_miter_limit"); SCR.miterLimit(numArg(L, 1, 10)); return 0; }
PRIM(screen_aa) { TRACE("screen_aa"); SCR.aa(intArg(L, 1)); return 0; }
PRIM(screen_font_face) { TRACE("screen_font_face"); SCR.fontFace(intArg(L, 1, 1) - 1); return 0; }
PRIM(screen_font_size) { TRACE("screen_font_size"); SCR.fontSize(numArg(L, 1, 8)); return 0; }
PRIM(screen_move) { TRACE("screen_move"); SCR.move(numArg(L, 1), numArg(L, 2)); return 0; }
PRIM(screen_line) { TRACE("screen_line"); SCR.line(numArg(L, 1), numArg(L, 2)); return 0; }
PRIM(screen_move_rel) { TRACE("screen_move_rel"); SCR.moveRel(numArg(L, 1), numArg(L, 2)); return 0; }
PRIM(screen_line_rel) { TRACE("screen_line_rel"); SCR.lineRel(numArg(L, 1), numArg(L, 2)); return 0; }
PRIM(screen_curve) { TRACE("screen_curve"); SCR.curve(numArg(L, 1), numArg(L, 2), numArg(L, 3), numArg(L, 4), numArg(L, 5), numArg(L, 6)); return 0; }
PRIM(screen_curve_rel) { TRACE("screen_curve_rel"); SCR.curveRel(numArg(L, 1), numArg(L, 2), numArg(L, 3), numArg(L, 4), numArg(L, 5), numArg(L, 6)); return 0; }
PRIM(screen_arc) { TRACE("screen_arc"); SCR.arc(numArg(L, 1), numArg(L, 2), numArg(L, 3), numArg(L, 4), numArg(L, 5)); return 0; }
PRIM(screen_rect) { TRACE("screen_rect"); SCR.rect(numArg(L, 1), numArg(L, 2), numArg(L, 3), numArg(L, 4)); return 0; }
PRIM(screen_close) { TRACE("screen_close"); SCR.closePath(); return 0; }
PRIM(screen_stroke) { TRACE("screen_stroke"); SCR.stroke(); return 0; }
PRIM(screen_fill) { TRACE("screen_fill"); SCR.fill(); return 0; }
PRIM(screen_clear) { TRACE("screen_clear"); SCR.clear(); return 0; }
PRIM(screen_text) { TRACE("screen_text"); SCR.text(luaL_optstring(L, 1, "")); return 0; }
PRIM(screen_text_right) { TRACE("screen_text_right"); SCR.textRight(luaL_optstring(L, 1, "")); return 0; }
PRIM(screen_text_center) { TRACE("screen_text_center"); SCR.textCenter(luaL_optstring(L, 1, "")); return 0; }
PRIM(screen_text_trim) { TRACE("screen_text_trim"); SCR.textTrim(luaL_optstring(L, 1, ""), numArg(L, 2)); return 0; }
PRIM(screen_save) { TRACE("screen_save"); SCR.save(); return 0; }
PRIM(screen_restore) { TRACE("screen_restore"); SCR.restore(); return 0; }
PRIM(screen_rotate) { TRACE("screen_rotate"); SCR.rotate(numArg(L, 1)); return 0; }
PRIM(screen_translate) { TRACE("screen_translate"); SCR.translate(numArg(L, 1), numArg(L, 2)); return 0; }
PRIM(noop) { return 0; }   // recorded by name through the upvalue-less wrapper below

// os.execute / io.popen replacements (sandbox)
PRIM(sandbox_os_execute) { Runtime *r = rt(L); r->traceName("os.execute"); bool ok = false; r->execute(luaL_optstring(L, 1, ""), &ok); lua_pushboolean(L, ok); return 1; }
// io.popen: the command's output from the shell stand-in (empty when it refuses); the sandbox wraps it in a
// read-only file object, as a real popen handle always comes back even when the command fails
PRIM(sandbox_io_popen) {
    Runtime *r = rt(L);
    r->traceName("io.popen");
    bool ok = false;
    const std::string out = r->execute(luaL_optstring(L, 1, ""), &ok);
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}
PRIM(sandbox_getenv) {
    Runtime *r = rt(L);
    std::string k = luaL_checkstring(L, 1);
    if (k == "HOME") lua_pushstring(L, r->opt_.home.c_str());
    else lua_pushnil(L);
    return 1;
}
// print(): to the runtime's log (stderr in a plugin = MPC's journal), never stdout
PRIM(sandbox_print) {
    Runtime *r = rt(L);
    if (!r->opt_.log) return 0;
    int n = lua_gettop(L);
    for (int i = 1; i <= n; i++) {
        size_t len = 0;
        const char *s = luaL_tolstring(L, i, &len);
        if (i > 1) std::fputc('\t', r->opt_.log);
        std::fwrite(s, 1, len, r->opt_.log);
        lua_pop(L, 1);
    }
    std::fputc('\n', r->opt_.log);
    return 0;
}
PRIM(sandbox_path_ok) { lua_pushboolean(L, rt(L)->inJail(luaL_checkstring(L, 1))); return 1; }
PRIM(sandbox_map_path) { lua_pushstring(L, rt(L)->mapPath(luaL_checkstring(L, 1)).c_str()); return 1; }

// screen and other recorded no-ops: one closure per name so the trace shows which primitive ran
static int p_poll_start_vu(lua_State *L) { Runtime *R = rt(L); R->traceName("poll_start_vu"); R->vuOn_ = true; return 0; }
static int p_poll_stop_vu(lua_State *L) { Runtime *R = rt(L); R->traceName("poll_stop_vu"); R->vuOn_ = false; return 0; }
static int recordedNoop(lua_State *L) {
    Runtime *r = rt(L);
    const char *name = lua_tostring(L, lua_upvalueindex(2));
    r->trace(name, lua_gettop(L), 1);
    return 0;
}
static int unimplemented(lua_State *L) {
    Runtime *r = rt(L);
    const char *name = lua_tostring(L, lua_upvalueindex(2));
    r->trace(name, lua_gettop(L), 1);
    r->markUnimplemented(name);
    return 0;
}
// _norns.__index: any primitive not registered becomes a recorded, logged no-op (matron would have it; we do not yet)
static int nornsIndex(lua_State *L) {
    // stack: table, key
    Runtime *r = rt(L);
    const char *k = lua_tostring(L, 2);
    if (!k) return 0;
    lua_pushlightuserdata(L, r);
    lua_pushstring(L, k);
    lua_pushcclosure(L, unimplemented, 2);
    lua_pushvalue(L, 2);
    lua_pushvalue(L, -2);
    lua_rawset(L, 1);
    return 1;
}


// ------------------------------------------------------------------------------------------------ virtual grid
// matron's device_monome semantics: set/all with relative values clamped to 0-15 (absolute values are stored as
// given, as norns does; shown clamped), LEDs reach the device on monome_refresh. Coordinates outside the grid are
// ignored. Rotation: libmonome rotates on the device side; the mapping below (90 = clockwise) is not yet checked
// against a real grid.
void Runtime::Grid::toPhysical(int sx, int sy, int &px, int &py) const {
    switch (rotation & 3) {
    case 0: px = sx; py = sy; break;
    case 1: px = 15 - sy; py = sx; break;
    case 2: px = 15 - sx; py = 7 - sy; break;
    default: px = sy; py = 7 - sx; break;
    }
}
void Runtime::Grid::toScript(int px, int py, int &sx, int &sy) const {
    switch (rotation & 3) {
    case 0: sx = px; sy = py; break;
    case 1: sx = py; sy = 15 - px; break;
    case 2: sx = 15 - px; sy = 7 - py; break;
    default: sx = 7 - py; sy = px; break;
    }
}
static Runtime::Grid *gridArg(lua_State *L, Runtime *R) {
    return lua_touserdata(L, 1) == &R->grid_ ? &R->grid_ : nullptr;   // only our own device pointer is accepted
}
static int p_grid_set_led(lua_State *L) {
    Runtime *R = rt(L); R->trace("grid_set_led", lua_gettop(L), 1);
    Runtime::Grid *g = gridArg(L, R);
    const lua_Integer x = luaL_checkinteger(L, 2) - 1, y = luaL_checkinteger(L, 3) - 1, z = luaL_checkinteger(L, 4);
    const bool rel = lua_toboolean(L, 5);
    if (g && x >= 0 && y >= 0 && x < g->cols() && y < g->rows()) {
        int8_t &v = g->led[y][x];
        v = rel ? (int8_t)std::min<lua_Integer>(15, std::max<lua_Integer>(0, v + z)) : (int8_t)z;
    }
    return 0;
}
static int p_grid_all_led(lua_State *L) {
    Runtime *R = rt(L); R->trace("grid_all_led", lua_gettop(L), 1);
    Runtime::Grid *g = gridArg(L, R);
    const lua_Integer z = luaL_checkinteger(L, 2);
    const bool rel = lua_toboolean(L, 3);
    if (g)
        for (auto &row : g->led)
            for (auto &v : row) v = rel ? (int8_t)std::min<lua_Integer>(15, std::max<lua_Integer>(0, v + z)) : (int8_t)z;
    return 0;
}
static int p_grid_rows(lua_State *L) { Runtime *R = rt(L); Runtime::Grid *g = gridArg(L, R); lua_pushinteger(L, g ? g->rows() : 0); return 1; }
static int p_grid_cols(lua_State *L) { Runtime *R = rt(L); Runtime::Grid *g = gridArg(L, R); lua_pushinteger(L, g ? g->cols() : 0); return 1; }
static int p_grid_set_rotation(lua_State *L) {
    Runtime *R = rt(L); R->trace("grid_set_rotation", lua_gettop(L), 1);
    if (Runtime::Grid *g = gridArg(L, R)) g->rotation = (int)(luaL_checkinteger(L, 2) & 3);
    return 0;
}
static int p_grid_used(lua_State *L) { rt(L)->gridUsed_ = true; return 0; }
static int p_monome_refresh(lua_State *L) {
    Runtime *R = rt(L);
    Runtime::Grid *g = gridArg(L, R);
    if (!g) return 0;   // (refreshes do not mark the grid as used: norns' own script cleanup refreshes it)
    uint8_t phys[128] = {};
    for (int sy = 0; sy < g->rows(); sy++)
        for (int sx = 0; sx < g->cols(); sx++) {
            int px, py; g->toPhysical(sx, sy, px, py);
            const int v = g->led[sy][sx];
            phys[py * 16 + px] = (uint8_t)(v < 0 ? 0 : v > 15 ? 15 : v) * (uint8_t)g->intensity / 15;
        }
    std::lock_guard<std::mutex> lk(g->pubMutex);
    std::memcpy(g->pub, phys, sizeof phys);
    g->refreshes++;
    return 0;
}
static int p_monome_intensity(lua_State *L) {
    Runtime *R = rt(L);
    if (Runtime::Grid *g = gridArg(L, R)) g->intensity = (int)std::min<lua_Integer>(15, std::max<lua_Integer>(0, luaL_checkinteger(L, 2)));
    return 0;
}

void Runtime::addGrid() {
    if (grid_.added || !L_) return;
    grid_.added = true;
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "monome"); lua_remove(L_, -2);
    if (!lua_istable(L_, -1)) { lua_pop(L_, 1); return; }
    lua_getfield(L_, -1, "add"); lua_remove(L_, -2);
    lua_pushinteger(L_, 1); lua_pushstring(L_, "virtual"); lua_pushstring(L_, "monome 128"); lua_pushlightuserdata(L_, &grid_);
    call(4, 0);
}
void Runtime::gridKey(int x, int y, int z) {
    if (!grid_.added || x < 1 || x > 16 || y < 1 || y > 8) return;
    int sx, sy; grid_.toScript(x - 1, y - 1, sx, sy);
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "grid"); lua_remove(L_, -2);
    lua_getfield(L_, -1, "key"); lua_remove(L_, -2);
    lua_pushinteger(L_, 1); lua_pushinteger(L_, sx + 1); lua_pushinteger(L_, sy + 1); lua_pushinteger(L_, z ? 1 : 0);
    call(4, 0);
}
uint32_t Runtime::gridFrame(uint8_t out[128]) const {
    std::lock_guard<std::mutex> lk(grid_.pubMutex);
    std::memcpy(out, grid_.pub, sizeof grid_.pub);
    return grid_.refreshes;
}



#ifdef NORNSRT_SC
// ------------------------------------------------------------------------------------------------ embedded scsynth

static int32_t oscInt(const char *p) { return (int32_t)((uint8_t)p[0] << 24 | (uint8_t)p[1] << 16 | (uint8_t)p[2] << 8 | (uint8_t)p[3]); }

// scsynth's replies, on its own thread: "/n_end id" goes to the engine (on the control thread) so it can forget
// voices that freed themselves
static void scReply(const char *addr, const void *packet, size_t bytes, void *user) {
    Runtime *r = static_cast<Runtime *>(user);
    const char *p = (const char *)packet, *end = p + bytes;
    const char *tags = p + ((std::strlen(p) + 4) & ~(size_t)3);
    static const bool trace = std::getenv("NORNSRT_SC_TRACE") != nullptr;   // debugging: every reply on stderr
    if (trace) std::fprintf(stderr, "scsynth reply %s %s\n", addr, tags < end ? tags : "");
    if (tags >= end || tags[0] != ',') return;
    const char *arg = tags + ((std::strlen(tags) + 4) & ~(size_t)3);
    if (std::strcmp(addr, "/n_end") == 0 && tags[1] == 'i' && arg + 4 <= end) {
        const int node = oscInt(arg), gen = r->scGen_.load();
        r->post([r, gen, node] { if (gen == r->scGen_.load() && r->scEngine_) r->scEngine_->nodeEnded(node); });
    }
}

void Runtime::scStart(const sce::Desc &d) {
    if (scWorld_.load()) return;
    sch::Options o;
    o.sampleRate = opt_.sampleRate;
    if (opt_.randomSeed >= 0) o.seed = opt_.randomSeed;   // --seed: noise UGens repeat too
    World *w = sch::create(o);
    if (!w) { lastError_ = "scsynth could not start"; errors_++; return; }
    scGen_.fetch_add(1);
    sch::setReplyHandler(w, scReply, this);
    // the definitions go in before the World runs (no /d_recv round trip), so the engine's first commands find them
    // in real time and offline alike
    for (auto &b : d.defs) sch::loadDefs(w, b.data, b.size);
    auto send = [this, w](const std::vector<uint8_t> &m) { scTrace(m); sch::send(w, m.data(), m.size()); };
    send(sce::OscMsg("/notify").i(1).bytes());   // node notifications (/n_end) for voice bookkeeping
    send(sce::OscMsg("/error").i(0).bytes());    // no "Node not found" lines for voices that already ended
    scEngine_ = d.make();
    scEngine_->alloc(send);
    scPos_ = 0;
    std::memset(scOut_, 0, sizeof scOut_);
    scWorld_.store(w);   // the audio thread runs it from the next block
}

void Runtime::scStop() {
    World *w = scWorld_.exchange(nullptr);
    if (!w) return;
    while (scInUse_.load() != 0) std::this_thread::yield();   // no process() still inside it
    sch::destroy(w);
    scGen_.fetch_add(1);
    scEngine_.reset();
}

void Runtime::scSend(const std::vector<uint8_t> &packet) {
    if (World *w = scWorld_.load()) { scTrace(packet); sch::send(w, packet.data(), packet.size()); }
}

// NORNSRT_SC_TRACE: every packet for scsynth on stderr ("scsynth send <seconds> <hex>"), e.g. to replay it in scsynth
void Runtime::scTrace(const std::vector<uint8_t> &packet) {
    static const bool trace = std::getenv("NORNSRT_SC_TRACE") != nullptr;
    if (!trace) return;
    std::string hex;
    char b[3];
    for (uint8_t c : packet) { std::snprintf(b, sizeof b, "%02x", c); hex += b; }
    std::fprintf(stderr, "scsynth send %.6f %s\n", now_, hex.c_str());
}
#endif

// ------------------------------------------------------------------------------------------------ softcut state
std::string Runtime::softcutState() {
    std::string out;
    {
        std::lock_guard<std::mutex> g(ledgerMutex_);
        char line[160];
        for (auto &kv : ledger_) {
            const CutEntry &e = kv.second;
            std::snprintf(line, sizeof line, "%s %s %d %d %.9g\n", e.prim.c_str(), e.name.empty() ? "-" : e.name.c_str(), e.a, e.b, (double)e.v);
            out += line;
        }
    }
    char line[64];
    for (int i = 0; i < crone::SoftcutClient::NumVoices; i++) {
        std::snprintf(line, sizeof line, "pos - %d 0 %.9g\n", i, (double)cut_->getPosition(i));
        out += line;
    }
    return out;
}

void Runtime::restoreSoftcut(const std::string &text) {
    std::vector<CutEntry> es;
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p); if (e == std::string::npos) e = text.size();
        char prim[16] = {0}, name[64] = {0}; int a = 0, b = 0; double v = 0;
        if (std::sscanf(text.substr(p, e - p).c_str(), "%15s %63s %d %d %lf", prim, name, &a, &b, &v) == 5) es.push_back({prim, name, a, b, (float)v});
        p = e + 1;
    }
    auto voiceOk = [](int v) { return v >= 0 && v < crone::SoftcutClient::NumVoices; };
    auto cp = [&](const CutEntry &x) {
        if (!voiceOk(x.a)) return;
        if (x.name == "phase_quant") { cut_->setPhaseQuant(x.a, x.v); return; }
        if (x.name == "phase_offset") { cut_->setPhaseOffset(x.a, x.v); return; }
        auto it = kCutParam.find(x.name);
        if (it != kCutParam.end()) cut_->commands.post(it->second, x.a, x.v);
    };
    // 1 buffers and enables, 2 settings (not play/rec), 3 levels and routing, 4 positions, 5 play; recording off
    for (auto &x : es) if (x.prim == "ii" && x.name == "buffer" && voiceOk(x.a)) cut_->commands.post(Id::SET_CUT_BUFFER, x.a, x.b);
    for (auto &x : es) if (x.prim == "en" && voiceOk(x.a)) cut_->commands.post(Id::SET_ENABLED_CUT, x.a, x.v);
    for (auto &x : es) if (x.prim == "cp" && x.name != "play_flag" && x.name != "rec_flag") cp(x);
    for (auto &x : es) {
        if (x.prim == "lc" && voiceOk(x.a)) cut_->commands.post(Id::SET_LEVEL_CUT, x.a, x.v);
        else if (x.prim == "pc" && voiceOk(x.a)) cut_->commands.post(Id::SET_PAN_CUT, x.a, x.v);
        else if (x.prim == "li" && (x.a == 0 || x.a == 1) && voiceOk(x.b)) cut_->commands.post(Id::SET_LEVEL_IN_CUT, x.a, x.b, x.v);
        else if (x.prim == "lcc" && voiceOk(x.a) && voiceOk(x.b)) cut_->commands.post(Id::SET_LEVEL_CUT_CUT, x.a, x.b, x.v);
    }
    for (auto &x : es) if (x.prim == "pos" && voiceOk(x.a)) cut_->commands.post(Id::SET_CUT_POSITION, x.a, x.v);
    for (auto &x : es) if (x.prim == "cp" && x.name == "play_flag") cp(x);
    for (int v = 0; v < crone::SoftcutClient::NumVoices; v++) cut_->commands.post(Id::SET_CUT_REC_FLAG, v, 0.f);
    std::lock_guard<std::mutex> g(ledgerMutex_);   // the restored state is the new ledger (recording off)
    ledger_.clear();
    for (auto &x : es) {
        if (x.prim == "pos") continue;
        CutEntry y = x;
        if (y.prim == "cp" && y.name == "rec_flag") y.v = 0;
        ledger_[y.prim + "|" + y.name + "|" + std::to_string(y.a) + "|" + std::to_string(y.b)] = y;
    }
}

// ------------------------------------------------------------------------------------------------ project state
std::string Runtime::paramsState() {
    static const char *code = R"LUA(
if type(params) ~= "table" or type(params.params) ~= "table" then return "" end
local function quote(s) return '"'..s:gsub('"', '\\"')..'"' end   -- as paramset.lua
local t = {}
for _, p in ipairs(params.params) do
  if p.id and p.save and p.t ~= params.tTRIGGER and p.t ~= params.tSEPARATOR then
    t[#t + 1] = string.format("%s: %s", quote(p.id), p:get())
  end
end
return table.concat(t, "\n")
)LUA";
    if (!L_ || luaL_loadbuffer(L_, code, std::strlen(code), "=nornsrt-state") != LUA_OK) { if (L_) lua_pop(L_, 1); return ""; }
    if (!call(0, 1)) return "";
    std::string out = lua_isstring(L_, -1) ? lua_tostring(L_, -1) : "";
    lua_pop(L_, 1);
    return out;
}

bool Runtime::applyParamsState(const std::string &psetText) {
    if (!L_ || psetText.empty()) return false;
    lua_getglobal(L_, "norns");
    if (!lua_istable(L_, -1)) { lua_pop(L_, 1); return false; }
    lua_getfield(L_, -1, "state"); lua_remove(L_, -2);
    if (!lua_istable(L_, -1)) { lua_pop(L_, 1); return false; }
    lua_getfield(L_, -1, "data"); lua_remove(L_, -2);
    const std::string dir = lua_isstring(L_, -1) ? lua_tostring(L_, -1) : "";
    lua_pop(L_, 1);
    if (dir.empty() || !inJail(dir)) return false;
    const std::string path = dir + ".nornsrt-project.pset";
    if (FILE *f = std::fopen(path.c_str(), "w")) { std::fwrite(psetText.data(), 1, psetText.size(), f); std::fputc('\n', f); std::fclose(f); }
    else return false;
    // the script's action_read hook is for numbered psets (mlre loads its session files there and fails on a path):
    // project state carries parameter values only, so the hook is suspended for this read and always restored
    static const char *code = "local path = ...; local ar = params.action_read; params.action_read = nil; "
                              "local ok, err = pcall(params.read, params, path); params.action_read = ar; "
                              "if not ok then error(err, 0) end";
    bool ok = luaL_loadbuffer(L_, code, std::strlen(code), "=nornsrt-state") == LUA_OK;
    if (ok) { lua_pushstring(L_, path.c_str()); ok = call(1, 0); } else lua_pop(L_, 1);
    std::remove(path.c_str());
    return ok;
}


// ------------------------------------------------------------------------------------------------ MIDI
static Runtime::MidiDev *midiArg(lua_State *L, Runtime *R) {
    void *p = lua_touserdata(L, 1);
    for (int i = 0; i < R->midiCount_; i++) if (p == &R->midiDevs_[i]) return &R->midiDevs_[i];
    return nullptr;   // only our own device pointers are accepted
}
static int p_midi_send(lua_State *L) {
    Runtime *R = rt(L); R->trace("midi_send", lua_gettop(L), 1);
    Runtime::MidiDev *d = midiArg(L, R);
    luaL_checktype(L, 2, LUA_TTABLE);
    const size_t n = lua_rawlen(L, 2);
    if (!d || n == 0 || n > 4096 || R->midiOut_.size() >= 1024) return 0;   // bounded: a runaway script cannot grow it
    Runtime::MidiOut m{d->id, {}};
    m.bytes.reserve(n);
    for (size_t i = 1; i <= n; i++) {
        lua_rawgeti(L, 2, (lua_Integer)i);
        m.bytes.push_back((uint8_t)(lua_tointeger(L, -1) & 0xff));
        lua_pop(L, 1);
    }
    R->midiOut_.push_back(std::move(m));
    return 0;
}
static int p_midi_clock_receive(lua_State *L) {
    Runtime *R = rt(L);
    if (Runtime::MidiDev *d = midiArg(L, R)) d->clockIn = lua_toboolean(L, 2);
    return 0;
}
int Runtime::addMidi(const std::string &name) {
    if (!L_ || midiCount_ >= 8) return 0;
    MidiDev &d = midiDevs_[midiCount_];
    d.id = ++midiCount_;
    d.name = name;
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "midi"); lua_remove(L_, -2);
    lua_getfield(L_, -1, "add"); lua_remove(L_, -2);
    lua_pushinteger(L_, d.id); lua_pushstring(L_, name.c_str()); lua_pushlightuserdata(L_, &d);
    call(3, 0);
    return d.id;
}
void Runtime::midiIn(int id, const uint8_t *bytes, size_t n) {
    if (id < 1 || id > midiCount_ || n == 0) return;
    // as matron: every message reaches Lua; clockIn (midi_clock_receive) only selects devices for norns' MIDI
    // clock source, which is not implemented yet (the MPC's transport is the planned clock)
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "midi"); lua_remove(L_, -2);
    lua_getfield(L_, -1, "event"); lua_remove(L_, -2);
    lua_pushinteger(L_, id);
    lua_createtable(L_, (int)n, 0);
    for (size_t i = 0; i < n; i++) { lua_pushinteger(L_, bytes[i]); lua_rawseti(L_, -2, (lua_Integer)i + 1); }
    call(2, 0);
}
size_t Runtime::takeMidiOut(std::vector<MidiOut> &out) {
    const size_t n = midiOut_.size();
    for (auto &m : midiOut_) out.push_back(std::move(m));
    midiOut_.clear();
    return n;
}

void Runtime::registerPrimitives() {
    lua_newtable(L_);   // _norns
    auto reg = [this](const char *name, lua_CFunction f) {
        lua_pushlightuserdata(L_, this);
        lua_pushcclosure(L_, f, 1);
        lua_setfield(L_, -2, name);
    };
    auto quiet = [this](const char *name) {   // implemented as a recorded no-op on purpose
        lua_pushlightuserdata(L_, this);
        lua_pushstring(L_, name);
        lua_pushcclosure(L_, recordedNoop, 2);
        lua_setfield(L_, -2, name);
    };
    reg("cut_param", p_cut_param); reg("cut_param_ii", p_cut_param_ii); reg("cut_param_iif", p_cut_param_iif);
    reg("level_cut", p_level_cut); reg("pan_cut", p_pan_cut); reg("level_input_cut", p_level_input_cut);
    reg("level_cut_cut", p_level_cut_cut); reg("cut_enable", p_cut_enable);
    reg("cut_buffer_clear", p_cut_buffer_clear); reg("cut_buffer_clear_channel", p_cut_buffer_clear_channel);
    reg("cut_buffer_clear_region", p_cut_buffer_clear_region); reg("cut_buffer_clear_region_channel", p_cut_buffer_clear_region_channel);
    reg("cut_buffer_copy_mono", p_cut_buffer_copy_mono); reg("cut_buffer_copy_stereo", p_cut_buffer_copy_stereo);
    reg("cut_buffer_read_mono", p_cut_buffer_read_mono); reg("cut_buffer_read_stereo", p_cut_buffer_read_stereo);
    reg("cut_buffer_write_mono", p_cut_buffer_write_mono); reg("cut_buffer_write_stereo", p_cut_buffer_write_stereo);
    reg("cut_buffer_render", p_cut_buffer_render); reg("cut_query_position", p_cut_query_position); reg("cut_reset", p_cut_reset);
    reg("poll_start_cut_phase", p_poll_start_cut_phase); reg("poll_stop_cut_phase", p_poll_stop_cut_phase);
    reg("level_adc", p_level_adc); reg("level_dac", p_level_dac); reg("level_ext", p_level_ext);
    reg("level_cut_master", p_level_cut_master); reg("level_monitor", p_level_monitor);
    reg("level_monitor_rev", p_level_monitor_rev); reg("level_ext_rev", p_level_ext_rev); reg("level_cut_rev", p_level_cut_rev);
    reg("level_rev_dac", p_level_rev_dac); reg("comp_mix", p_comp_mix); reg("rev_on", p_rev_on); reg("rev_off", p_rev_off);
    reg("comp_on", p_comp_on); reg("comp_off", p_comp_off); reg("rev_param", p_rev_param); reg("comp_param", p_comp_param);
    reg("level_tape", p_level_tape); reg("level_tape_rev", p_level_tape_rev);
    reg("tape_record_open", p_tape_record_open); reg("tape_record_start", p_tape_record_start);
    reg("tape_record_pause", p_tape_record_pause); reg("tape_record_stop", p_tape_record_stop);
    reg("tape_play_open", p_tape_play_open); reg("tape_play_start", p_tape_play_start); reg("tape_play_pause", p_tape_play_pause);
    reg("tape_play_stop", p_tape_play_stop); reg("tape_play_loop", p_tape_play_loop); reg("tape_pause", p_tape_pause);
    reg("tape_resume", p_tape_resume); reg("tape_loop", p_tape_loop);
    reg("poll_start_tape", p_poll_start_tape); reg("poll_stop_tape", p_poll_stop_tape);
    reg("level_adc_cut", p_level_adc_cut); reg("level_ext_cut", p_level_ext_cut); reg("level_tape_cut", p_level_tape_cut);
    reg("metro_start", p_metro_start); reg("metro_stop", p_metro_stop); reg("metro_set_time", p_metro_set_time);
    reg("clock_schedule_sleep", p_clock_schedule_sleep); reg("clock_schedule_sync", p_clock_schedule_sync);
    reg("clock_cancel", p_clock_cancel); reg("clock_internal_set_tempo", p_clock_internal_set_tempo);
    reg("clock_set_source", p_clock_set_source); reg("clock_link_set_tempo", p_clock_link_set_tempo);
    reg("clock_link_set_quantum", p_clock_link_set_quantum); reg("clock_link_set_start_stop_sync", p_clock_link_set_start_stop_sync);
    reg("clock_get_time_beats", p_clock_get_time_beats); reg("clock_get_tempo", p_clock_get_tempo); reg("get_time", p_get_time);
    reg("start_poll", p_start_poll); reg("stop_poll", p_stop_poll); reg("set_poll_time", p_set_poll_time);
    reg("request_poll_value", p_request_poll_value);
    reg("report_engines", p_report_engines); reg("load_engine", p_load_engine); reg("nornsrt_problem", p_nornsrt_problem); reg("free_engine", p_free_engine);
    reg("send_command", p_send_command);
    reg("execute", p_execute); reg("system_cmd", p_system_cmd); reg("system_glob", p_system_glob);
    reg("sound_file_inspect", p_sound_file_inspect); reg("platform", p_platform);
    reg("platform_factory", p_platform_false); reg("platform_shield", p_platform_false);
    reg("audio_get_cpu_load", p_audio_get_cpu_load); reg("audio_get_xrun_count", p_zero);
    reg("audio_get_input_ports", p_empty_table); reg("audio_get_output_ports", p_empty_table);
    reg("audio_get_port_connections", p_empty_table); reg("clock_link_get_number_of_peers", p_clock_link_get_number_of_peers);
    reg("cpu_time_get_delta", p_zero); reg("wall_time_get_delta", p_zero);
    reg("poll_start_vu", p_poll_start_vu); reg("poll_stop_vu", p_poll_stop_vu);
    reg("midi_send", p_midi_send); reg("midi_clock_receive", p_midi_clock_receive);
    reg("grid_rows", p_grid_rows); reg("grid_cols", p_grid_cols); reg("grid_set_led", p_grid_set_led);
    reg("grid_all_led", p_grid_all_led); reg("grid_set_rotation", p_grid_set_rotation);
    reg("monome_refresh", p_monome_refresh); reg("nornsrt_grid_used", p_grid_used); reg("monome_intensity", p_monome_intensity);
    reg("screen_text_extents", p_text_extents); reg("screen_current_point", p_current_point); reg("screen_peek", p_screen_peek);
    reg("screen_poke", p_screen_poke); reg("screen_update", p_screen_update); reg("screen_level", p_screen_level);
    reg("screen_line_width", p_screen_line_width); reg("screen_line_cap", p_screen_line_cap); reg("screen_line_join", p_screen_line_join);
    reg("screen_miter_limit", p_screen_miter_limit); reg("screen_aa", p_screen_aa); reg("screen_font_face", p_screen_font_face);
    reg("screen_font_size", p_screen_font_size); reg("screen_move", p_screen_move); reg("screen_line", p_screen_line);
    reg("screen_move_rel", p_screen_move_rel); reg("screen_line_rel", p_screen_line_rel); reg("screen_curve", p_screen_curve);
    reg("screen_curve_rel", p_screen_curve_rel); reg("screen_arc", p_screen_arc); reg("screen_rect", p_screen_rect);
    reg("screen_close", p_screen_close); reg("screen_stroke", p_screen_stroke); reg("screen_fill", p_screen_fill);
    reg("screen_clear", p_screen_clear); reg("screen_text", p_screen_text); reg("screen_text_right", p_screen_text_right);
    reg("screen_text_center", p_screen_text_center); reg("screen_text_trim", p_screen_text_trim); reg("screen_save", p_screen_save);
    reg("screen_restore", p_screen_restore); reg("screen_rotate", p_screen_rotate); reg("screen_translate", p_screen_translate);
    // recorded no-ops: the screen (framebuffer comes later), and platform services with no MPC equivalent yet
    const char *quietNames[] = {
        "screen_gamma", "screen_brightness", "screen_contrast", "screen_invert", "screen_export_png", "screen_export_screenshot", "screen_display_png", "screen_set_operator", "screen_display_image_region",
        "start_audio", "restart_audio",
        "monitor_mix_mono", "monitor_mix_stereo", "gain_hp", "adc_rev", "audio_pitch_on", "audio_pitch_off", "audio_connect",
        "audio_disconnect", "clock_crow_in_div",
        "clock_link_set_transport_start", "clock_link_set_transport_stop",
        "clock_internal_start", "clock_internal_stop", "cpu_time_start_timer", "wall_time_start_timer", "usleep",
        "grid_tilt_enable", "grid_tilt_disable"};
    for (const char *n : quietNames) quiet(n);
    // anything else: logged no-op
    lua_newtable(L_);
    lua_pushlightuserdata(L_, this);
    lua_pushcclosure(L_, nornsIndex, 1);
    lua_setfield(L_, -2, "__index");
    lua_setmetatable(L_, -2);
    lua_setglobal(L_, "_norns");

    // sandbox helpers
    auto global = [this](const char *name, lua_CFunction f) { lua_pushlightuserdata(L_, this); lua_pushcclosure(L_, f, 1); lua_setglobal(L_, name); };
    global("__nornsrt_os_execute", p_sandbox_os_execute);
    global("__nornsrt_io_popen", p_sandbox_io_popen);
    global("__nornsrt_getenv", p_sandbox_getenv);
    global("__nornsrt_path_ok", p_sandbox_path_ok);
    global("__nornsrt_map_path", p_sandbox_map_path);
    global("print", p_sandbox_print);
}

// ------------------------------------------------------------------------------------------------ boot and load

static const char *kSandbox = R"LUA(
-- nornsrt sandbox: no shell, no native modules, file access limited to the norns home
os.execute = __nornsrt_os_execute
local popen_out = __nornsrt_io_popen
io.popen = function(cmd, mode)
  local out = popen_out(tostring(cmd or ""))
  local f, pos = {}, 1
  if mode == "w" then
    function f:write() return self end
    function f:close() return true end
    return f
  end
  local function readone(fmt)
    fmt = fmt or "l"
    if type(fmt) == "number" then
      if pos > #out then return nil end
      local s = out:sub(pos, pos + fmt - 1); pos = pos + fmt; return s
    end
    fmt = fmt:gsub("^%*", "")
    local c = fmt:sub(1, 1)
    if c == "a" then local s = out:sub(pos); pos = #out + 1; return s end
    if c == "n" then
      local s, e = out:find("^%s*[-+]?%d*%.?%d+[eE]?[-+]?%d*", pos)
      if not s then return nil end
      local v = tonumber(out:sub(s, e)); pos = e + 1; return v
    end
    if pos > #out then return nil end
    local nl = out:find("\n", pos, true)
    local line = nl and out:sub(pos, nl - 1) or out:sub(pos)
    local keep = nl and out:sub(pos, nl) or line
    pos = nl and nl + 1 or #out + 1
    return c == "L" and keep or line
  end
  function f:read(...)
    local n = select("#", ...)
    if n == 0 then return readone("l") end
    local r = {}
    for i = 1, n do r[i] = readone((select(i, ...))) end
    return table.unpack(r, 1, n)
  end
  function f:lines(fmt) return function() return readone(fmt or "l") end end
  function f:close() return true, "exit", 0 end
  function f:seek() return pos - 1 end
  function f:setvbuf() return true end
  return f
end
os.getenv = __nornsrt_getenv
os.exit = function() error("os.exit is not available") end
package.cpath = ""
package.loadlib = nil
local real_open, path_ok, map = io.open, __nornsrt_path_ok, __nornsrt_map_path
-- /home/we/... (norns' home, written out by some scripts) means this runtime's home
local function mapped(p) if type(p) == "string" then return map(p) end return p end
io.open = function(p, mode) p = mapped(p) if type(p) ~= "string" or not path_ok(p) then return nil, "nornsrt: path outside the norns home" end return real_open(p, mode) end
local real_lines = io.lines
io.lines = function(p, ...) p = mapped(p) if p ~= nil and (type(p) ~= "string" or not path_ok(p)) then error("nornsrt: path outside the norns home") end return real_lines(p, ...) end
os.remove = function(p) p = mapped(p) if not path_ok(p) then return nil, "nornsrt: path outside the norns home" end return nil, "nornsrt: use util/file helpers" end
local real_loadfile, real_dofile = loadfile, dofile
loadfile = function(p, ...) return real_loadfile(mapped(p), ...) end
dofile = function(p) return real_dofile(mapped(p)) end
os.rename = function(a, b) return nil, "nornsrt: os.rename is not available" end
__nornsrt_os_execute, __nornsrt_io_popen, __nornsrt_getenv, __nornsrt_path_ok, __nornsrt_map_path = nil, nil, nil, nil, nil
)LUA";

bool Runtime::boot() {
    if (!cut_) { lastError_ = "softcut buffers could not be allocated"; return false; }
    L_ = lua_newstate(luaAlloc, this);
    if (!L_) { lastError_ = "lua_newstate failed"; return false; }
    luaL_openlibs(L_);
    // lua-cjson as matron has it (weaver.cc lua_register_cjson): the global _json (norns' startup.lua: json = _json),
    // and require("cjson") (norns images install the module; scripts such as plonky, o-o-o, zxcvbn require it)
    luaL_getsubtable(L_, LUA_REGISTRYINDEX, LUA_PRELOAD_TABLE);
    lua_pushcfunction(L_, luaopen_cjson);
    lua_setfield(L_, -2, "cjson");
    lua_pop(L_, 1);
    luaL_requiref(L_, "cjson", luaopen_cjson, 0);
    lua_setglobal(L_, "_json");
    lua_sethook(L_, budgetHook, LUA_MASKCOUNT, 1000000);
    registerPrimitives();
    if (!runString(kSandbox, "=nornsrt-sandbox")) return false;
    if (opt_.randomSeed >= 0) {   // norns' startup.lua seeds from os.time(); tests pin it
        std::string pin = "do local rs = math.randomseed; math.randomseed = function() return rs(" + std::to_string(opt_.randomSeed) + ") end end";
        if (!runString(pin.c_str(), "=nornsrt-seed")) return false;
    }
    // version.txt is read by norns.lua; keep it in the home as norns does
    {
        std::ofstream v(opt_.home + "/version.txt");
        v << opt_.version << "\n";
    }
    {
        std::string cfg = "dofile('" + opt_.home + "/norns/lua/core/config.lua')";
        if (!runString(cfg.c_str(), "=config")) return false;
        if (!runString("require('core/norns')", "=norns")) return false;
        if (!runString("_startup()", "=startup")) return false;
        if (!runString("_post_startup()", "=post_startup")) return false;
        // a script that asks for an engine this port doesn't have: norns says "missing <name>, try SYSTEM > RESTART",
        // which can't help here. Say which engine is missing instead, and report it (the plugin's status line)
        if (!runString("do local se = norns.scripterror; norns.scripterror = function(msg)\n"
                       "  if type(msg) == 'string' and msg:sub(1, 8) == 'missing ' then\n"
                       "    local e = msg:sub(9)\n"
                       "    _norns.nornsrt_problem('no ' .. e .. ' engine in this port')\n"
                       "    return se('no engine ' .. e)\n"
                       "  end\n"
                       "  return se(msg)\n"
                       "end end", "=missing_engine")) return false;
        // softcut.BUFFER_SIZE is norns' buffer (2^24 frames at 48 kHz, 349.5 s); ours is per runtime (often shorter):
        // scripts that size their loops from it get the real length, not a region past the end
        {
            char bs[96];
            std::snprintf(bs, sizeof bs, "softcut.BUFFER_SIZE = %.9g", (double)cut_->bufferFrames() / (double)opt_.sampleRate);
            if (!runString(bs, "=buffer_size")) return false;
        }
        if (!runString("_norns.startup_status.ok()", "=startup_ok")) return false;
        runString("_norns.stat(0, 0, 0, 0, 0, 0, 0)", "=stat");   // matron sends hardware stats periodically
    }
    step(now_);   // deliver the engine report
    return errors_ == 0;
}

bool Runtime::load(const std::string &scriptPath) {
    // does the next script use a grid? set when it calls grid.connect() (wrapped here once)
    gridUsed_ = false;
    runString("if grid and not grid.__nornsrt_wrapped then local c = grid.connect; "
              "grid.connect = function(...) _norns.nornsrt_grid_used() return c(...) end; grid.__nornsrt_wrapped = true end",
              "=nornsrt-grid");
    lua_getglobal(L_, "norns");
    lua_getfield(L_, -1, "script");
    lua_getfield(L_, -1, "load");
    lua_remove(L_, -2);
    lua_remove(L_, -2);
    lua_pushstring(L_, scriptPath.c_str());
    return call(1, 0);
}

// ------------------------------------------------------------------------------------------------ control step

void Runtime::pollAudioEvents() {
    double onsetTime;
    while (onsets_.pop(onsetTime)) {   // Engine_SimpleDelay.sc: NetAddr("127.0.0.1", 10111).sendMsg("onset", 1, time)
        onsetCount_++;
        lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "osc"); lua_getfield(L_, -1, "event"); lua_remove(L_, -2); lua_remove(L_, -2);
        lua_pushstring(L_, "onset");
        lua_createtable(L_, 2, 0); lua_pushinteger(L_, 1); lua_rawseti(L_, -2, 1); lua_pushnumber(L_, onsetTime); lua_rawseti(L_, -2, 2);
        lua_createtable(L_, 2, 0); lua_pushstring(L_, "127.0.0.1"); lua_rawseti(L_, -2, 1); lua_pushstring(L_, "57120"); lua_rawseti(L_, -2, 2);
        call(3, 0);
    }
    crone::SoftcutClient::PhaseEvent e;
    while (cut_->phaseEvents.pop(e)) {
        lua_getglobal(L_, "_norns");
        lua_getfield(L_, -1, "softcut_phase");
        lua_remove(L_, -2);
        lua_pushinteger(L_, e.voice + 1);
        lua_pushnumber(L_, e.phase);
        call(2, 0);
    }
}

void Runtime::fireTimers() {
    for (int guard = 0; guard < 100000; guard++) {
        // earliest due event among metros, clocks, polls
        double best = now_ + 1e-12;
        int kind = -1;
        size_t which = 0;
        for (size_t i = 0; i < metros_.size(); i++)
            if (metros_[i].running && metros_[i].next <= best) { best = metros_[i].next; kind = 0; which = i; }
        for (size_t i = 0; i < clocks_.size(); i++) {
            const auto &w = clocks_[i].second;
            double at = w.sync ? beatTime0_ + (w.beat - beat0_) * 60.0 / tempo_ : w.at;
            if (w.sync && beats() > w.beat && at > now_) at = now_;   // tempo changed under it
            if (at <= best) { best = at; kind = 1; which = i; }
        }
        for (size_t i = 0; i < polls_.size(); i++)
            if (polls_[i].running && polls_[i].next <= best) { best = polls_[i].next; kind = 2; which = i; }
        if (kind < 0) return;
        if (kind == 0) {
            auto &m = metros_[which];
            if (m.count > 0 && m.stage >= m.count) { m.running = false; continue; }
            int idx = (int)which, stage = m.stage;
            m.stage += 1;
            m.next += m.period;
            lua_getglobal(L_, "_norns");
            lua_getfield(L_, -1, "metro");
            lua_remove(L_, -2);
            lua_pushinteger(L_, idx + 1);
            lua_pushinteger(L_, stage + 1);
            call(2, 0);
        } else if (kind == 1) {
            long id = clocks_[which].first;
            bool sync = clocks_[which].second.sync;
            clocks_.erase(clocks_.begin() + (long)which);
            lua_getglobal(L_, "clock");
            lua_getfield(L_, -1, "resume");
            lua_remove(L_, -2);
            lua_pushinteger(L_, id);
            lua_pushnumber(L_, sync ? beats() : now_);   // clock_scheduler: beat for sync, time for sleep
            call(2, 0);
        } else {
            polls_[which].next += polls_[which].period;
            deliverPoll(this, (int)which);
        }
    }
}

void Runtime::step(double now) {
    if (now > now_) now_ = now;
    std::deque<std::function<void()>> todo;
    {
        std::lock_guard<std::mutex> g(postMutex_);
        todo.swap(posted_);
    }
    for (auto &f : todo) { budgetLeft_ = opt_.instructionBudget; f(); }
    pollAudioEvents();
    hostClockTick();
    fireTimers();
    if (vuOn_ && now_ >= vuNext_) { vuNext_ = now_ + 0.05; vuTick(); }
    if (tapePollOn_ && now_ >= tapeNext_) { tapeNext_ = now_ + 0.05; tapeTick(); }
    // matron's screen thread posts EVENT_SCREEN_REFRESH at 60 Hz and weaver calls the global refresh()
    // (ssd1322.cc, weaver.cc w_handle_screen_refresh). norns keeps it norns.none while a script loads and in the
    // menu, and sets the script's own refresh in play mode; scripts such as lamellae draw only from it
    if (now_ >= screenRefreshNext_) {
        screenRefreshNext_ = now_ + 1.0 / 60.0;
        lua_getglobal(L_, "refresh");
        if (lua_isfunction(L_, -1)) { budgetLeft_ = opt_.instructionBudget; call(0, 0); }
        else lua_pop(L_, 1);
    }
}

// norns' VU scale (crone Taper::Vu, IEC 60268 perceptual taper; table from crone/src/Taper.cpp, GPL-3.0)
static float vuPos(float amp) {
    static const float tab[32] = {
        0.0f, 0.3018581857609061f, 0.3962114306366651f, 0.49056467551242405f,
        0.5335667553239385f, 0.5708631501283147f, 0.6081595449326909f, 0.645455939737067f,
        0.6827523345414431f, 0.7200487293458193f, 0.7523227322011328f, 0.7641168878106025f,
        0.7759110434200724f, 0.7877051990295422f, 0.7994993546390121f, 0.8112935102484821f,
        0.8230876658579519f, 0.8348818214674217f, 0.8466759770768917f, 0.8584701326863615f,
        0.8702642882958314f, 0.8820584439053013f, 0.8938525995147711f, 0.9056467551242411f,
        0.9174409107337109f, 0.9292350663431808f, 0.9410292219526505f, 0.9528233775621207f,
        0.9646175331715904f, 0.9764116887810603f, 0.9882058443905303f, 1.0f};
    if (!(amp > 0.f)) return 0.f;
    if (amp >= 1.f) return 1.f;
    const float f = amp * 31.f; const int i = (int)f;
    return tab[i] + (tab[i + 1] - tab[i]) * (f - (float)i);
}
void Runtime::vuTick() {
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "vu"); lua_remove(L_, -2);
    if (!lua_isfunction(L_, -1)) { lua_pop(L_, 1); return; }
    // order as weaver: in1 in2 out1 out2 eng1 eng2 mon1 mon2 cut1 cut2 tape1 tape2 (integers 0-64)
    for (int i = 0; i < 10; i++) lua_pushinteger(L_, (lua_Integer)(64 * vuPos(vuPeak_[i].load(std::memory_order_relaxed))));
    lua_pushinteger(L_, 0); lua_pushinteger(L_, 0);
    call(12, 0);
}

// ------------------------------------------------------------------------------------------------ host clock
// norns' "link" source, fed by the host (MPC) instead of an Ableton Link session, with matron's behaviour around it
// (clock_link.cc, clock.cc, clock_scheduler.cc): the beat line follows the host's song position at its tempo, bar
// phase kept to the host's bar (else the link quantum); with start/stop sync, the host's play sets beat = its position, sends waiting
// clock.sync to that beat at once (reset) and calls clock.transport.start, its stop calls clock.transport.stop.
// While the host is stopped the beat line runs on at its tempo, as a Link session does.
void Runtime::hostClockTick() {
    if (clockSource_ != 2 || !host_.valid) { hostEngaged_ = false; return; }
    // the grid to align to: the host's bar (its time signature) when it gives one, else norns' link quantum
    const double q = host_.barLen > 0 ? host_.barLen : linkQuantum_ >= 1 ? linkQuantum_ : 4;
    auto anchor = [&](double b) { beat0_ = b; beatTime0_ = now_; tempo_ = host_.bpm > 1 ? host_.bpm : 1; };
    auto alignToBar = [&] {   // beat = host position (mod quantum), moving the beat line as little as possible
        const double k = std::round((beats() - host_.ppq) / q);
        hostAlign_ = host_.ppq + k * q - host_.beat;
    };
    if (!hostEngaged_) {
        hostEngaged_ = true;
        hostStarts_ = host_.starts;
        hostStops_ = host_.stops;
        if (host_.playing) { alignToBar(); anchor(host_.beat + hostAlign_); rescheduleSync(false); }
        else setTempo(host_.bpm);
        return;
    }
    if (host_.stops != hostStops_) {
        hostStops_ = host_.stops;
        if (linkStartStop_) clockEvent("stop");
    }
    if (host_.starts != hostStarts_) {
        hostStarts_ = host_.starts;
        if (linkStartStop_) {
            hostAlign_ = host_.ppq - host_.beat;
            anchor(host_.ppq);
            rescheduleSync(true);
            clockEvent("start");
        } else {
            alignToBar();
            anchor(host_.beat + hostAlign_);
            rescheduleSync(false);
        }
        return;
    }
    if (host_.playing) anchor(host_.beat + hostAlign_);
    else if (host_.bpm > 1 && std::fabs(host_.bpm - tempo_) > 1e-9) setTempo(host_.bpm);
}

void Runtime::rescheduleSync(bool toZero) {
    const double b = beats();
    for (auto &c : clocks_)
        if (c.second.sync) c.second.beat = toZero ? 0 : nextClockBeat(b, c.second.syncBeat, c.second.syncOffset);
}

void Runtime::clockEvent(const char *which) {
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "clock"); lua_remove(L_, -2);
    if (!lua_istable(L_, -1)) { lua_pop(L_, 1); return; }
    lua_getfield(L_, -1, which); lua_remove(L_, -2);
    if (!lua_isfunction(L_, -1)) { lua_pop(L_, 1); return; }
    budgetLeft_ = opt_.instructionBudget;
    call(0, 0);
}

void Runtime::applyClockFollow(int mode) {
    char code[512];
    std::snprintf(code, sizeof code,
                  "pcall(function() local m = %d\n"
                  "  if m == 0 then if params:get('clock_source') == 3 then params:set('clock_source', 1) end\n"
                  "  else params:set('link_start_stop_sync', m == 2 and 2 or 1); params:set('clock_source', 3) end\n"
                  "end)", mode);
    budgetLeft_ = opt_.instructionBudget;
    runString(code, "=nornsrt-clock");
}

// crone MixerClient's tape poll: status (MixerClient::getTapeStatus) and, on a file closing, matron's
// EVENT_TAPE_*_CLOSE (tape_rec_file / tape_play_file with nil)
void Runtime::tapeTick() {
    auto &tape = fx_->tape;
    constexpr int Empty = 0, Ready = 1, Playing = 2, Paused = 3;
    const bool hasPlay = tape.playbackHasFile(), reading = tape.isReading(), primed = tape.playbackIsPrimed();
    const size_t playFrames = tape.playbackFramesTotal(), processed = tape.playbackFramesProcessed();
    const float playSr = tape.playbackFileSampleRate();
    const bool loop = tape.isLooping(), hasRec = tape.recordHasFile(), writing = tape.isWriting();
    const int playState = !hasPlay ? Empty : (!reading ? Ready : (tape.playbackIsPaused() ? Paused : Playing));
    float len = 0, pos = 0;
    if (playSr > 0.f) {
        len = playFrames > 0 ? (float)playFrames / playSr : 0.f;
        pos = (float)processed / playSr;
        if (len > 0.f && pos > len) {
            const bool wrap = loop || reading || (!reading && primed);
            pos = wrap && playFrames > 0 ? (float)(processed % playFrames) / playSr : len;
        }
    }
    const int recState = !hasRec ? Empty : (!writing ? Ready : (tape.recordIsPaused() ? Paused : Playing));
    const float recPos = hasRec ? (float)tape.recordFramesCaptured() / (float)opt_.sampleRate : 0.f;
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "tape_status"); lua_remove(L_, -2);
    if (lua_isfunction(L_, -1)) {
        lua_pushinteger(L_, playState); lua_pushnumber(L_, pos); lua_pushnumber(L_, len);
        lua_pushinteger(L_, recState); lua_pushnumber(L_, recPos); lua_pushinteger(L_, loop ? 1 : 0);
        call(6, 0);
    } else lua_pop(L_, 1);
    if (tapePrevRec_ && !hasRec) postTapeFile(this, "tape_rec_file", "", true);
    if (tapePrevPlay_ && !hasPlay) postTapeFile(this, "tape_play_file", "", true);
    tapePrevRec_ = hasRec;
    tapePrevPlay_ = hasPlay;
}

void Runtime::key(int n, int z) {
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "key"); lua_remove(L_, -2);
    lua_pushinteger(L_, n); lua_pushinteger(L_, z);
    call(2, 0);
}
void Runtime::enc(int n, int d) {
    lua_getglobal(L_, "_norns"); lua_getfield(L_, -1, "enc"); lua_remove(L_, -2);
    lua_pushinteger(L_, n); lua_pushinteger(L_, d);
    call(2, 0);
}

// ------------------------------------------------------------------------------------------------ audio

void Runtime::process(const float *inL, const float *inR, float *outL, float *outR, int n) {
    if (n > 2048) n = 2048;
    const float adc = levelAdc_.load(std::memory_order_relaxed), adcCut = levelAdcCut_.load(std::memory_order_relaxed);
    const float extCut = levelExtCut_.load(std::memory_order_relaxed);
    // engine (TestSine): sine with amp/hz lag, into the ext bus
    const float hz = sineHz_.load(std::memory_order_relaxed), amp = sineAmp_.load(std::memory_order_relaxed);
    const double sr = opt_.sampleRate;
    for (int i = 0; i < n; i++) {
        sineAmpNow_ += (amp - sineAmpNow_) * 0.001f;
        sineHzNow_ += (hz - sineHzNow_) * 0.002f;
        sinePhase_ += sineHzNow_ / sr;
        if (sinePhase_ >= 1) sinePhase_ -= 1;
        extL_[i] = extR_[i] = (float)std::sin(2 * M_PI * sinePhase_) * sineAmpNow_;
    }
#ifdef NORNSRT_SC
    // scsynth engines: their output is norns' engine bus (stereo); their input is the ADC, as SoundIn sees it
    scInUse_.fetch_add(1);   // seq_cst: pairs with scStop()
    if (World *w = scWorld_.load()) {
        const float *scInP[2] = {scIn_[0], scIn_[1]};
        float *scOutP[2] = {scOut_[0], scOut_[1]};
        for (int i = 0; i < n; i++) {
            scIn_[0][scPos_] = inL[i] * adc; scIn_[1][scPos_] = inR[i] * adc;
            extL_[i] += scOut_[0][scPos_]; extR_[i] += scOut_[1][scPos_];
            if (++scPos_ == 32) { sch::process(w, scInP, scOutP, 32); scPos_ = 0; }
        }
    }
    scInUse_.fetch_sub(1);
#endif
    // tape playback (crone: bus.tape at level_tape, into softcut, the reverb and the insert bus)
    Fx &fx = *fx_;
    const bool tapeOn = fx.tape.playbackHasFile();
    if (tapeOn) {
        float *dst[2] = {fx.tapeL, fx.tapeR};
        fx.tape.reader.process(dst, (size_t)n);
        const float g = levelTape_.load(std::memory_order_relaxed);
        for (int i = 0; i < n; i++) { fx.tapeL[i] *= g; fx.tapeR[i] *= g; }
    }
    const float tapeCut = tapeOn ? levelTapeCut_.load(std::memory_order_relaxed) : 0.f;
    for (int i = 0; i < n; i++) {
        float l = inL[i] * adc, r = inR[i] * adc;
        peakIn_[0] = std::max(peakIn_[0] * 0.9995f, std::fabs(l));
        peakIn_[1] = std::max(peakIn_[1] * 0.9995f, std::fabs(r));
        cutInL_[i] = l * adcCut + extL_[i] * extCut;
        cutInR_[i] = r * adcCut + extR_[i] * extCut;
        if (tapeOn) { cutInL_[i] += fx.tapeL[i] * tapeCut; cutInR_[i] += fx.tapeR[i] * tapeCut; }
    }
    if (engineId_.load(std::memory_order_relaxed) == 2) {   // SimpleDelay   // engine runs on the input as scsynth's SoundIn sees it (crone ext sink = adc source)
        for (int i = 0; i < n; i++) {
            coyoteIn_[coyoteFill_++] = inL[i] * adc + inR[i] * adc;
            if (coyoteFill_ == Coyote::kBlock) {
                coyoteFill_ = 0;
                if (!coyoteReady_) { coyote_.fastLagTime = 0.05f; coyote_.fastLagMul = 0.9f; coyote_.minDurArg = 0.2f; coyote_.init(sr, coyoteIn_[0]); coyoteReady_ = true; }
                coyote_.threshArg = std::pow(10.f, onsetThresholdDb_.load(std::memory_order_relaxed) / 20.f);   // threshold.dbamp
                float trig = coyote_.next(coyoteIn_);
                if (trig > 0 && onsetTrigPrev_ <= 0) onsets_.push((audioFrames_ + i) / sr);   // Trig.kr -> SendTrig.kr: rising edge
                onsetTrigPrev_ = trig;
            }
        }
    }
    audioFrames_ += n;
    cut_->render(cutInL_, cutInR_, cutOutL_, cutOutR_, (uint32_t)n);
    const float cutM = levelCutMaster_.load(std::memory_order_relaxed), mon = levelMonitor_.load(std::memory_order_relaxed);
    const float ext = levelExt_.load(std::memory_order_relaxed), dac = levelDac_.load(std::memory_order_relaxed);
    // crone MixerClient::process/processFx: sources (adc monitor, softcut, engine) -> aux (reverb) and insert
    // (compressor) buses -> dac. The monitor feeds the reverb before its level, as adc_monitor does in crone.
    const uint32_t seq = fxParamSeq_.load(std::memory_order_acquire);
    if (seq != fxParamApplied_) {
        fxParamApplied_ = seq;
        for (int i = 0; i < 5; i++) fx.reverb.getUi().setParamValue(i, revParam_[i].load(std::memory_order_relaxed));
        for (int i = 0; i < 6; i++) fx.comp.getUi().setParamValue(i, compParam_[i].load(std::memory_order_relaxed));
    }
    const bool revOn = revOn_.load(std::memory_order_relaxed) && reverbAllowed_.load(std::memory_order_relaxed);
    const bool compOn = compOn_.load(std::memory_order_relaxed);
    const float tapeRev = levelTapeRev_.load(std::memory_order_relaxed);
    const float monRev = levelMonitorRev_.load(std::memory_order_relaxed), cutRev = levelCutRev_.load(std::memory_order_relaxed);
    const float extRev = levelExtRev_.load(std::memory_order_relaxed), revDac = levelRevDac_.load(std::memory_order_relaxed);
    const float insMix = compMix_.load(std::memory_order_relaxed);
    for (int i = 0; i < n; i++) {
        fx.monL[i] = inL[i] * adc; fx.monR[i] = inR[i] * adc;   // read before writing (in place)
        fx.cutL[i] = cutOutL_[i] * cutM; fx.cutR[i] = cutOutR_[i] * cutM;
        fx.engL[i] = extL_[i] * ext; fx.engR[i] = extR_[i] * ext;
        fx.insL[i] = fx.monL[i] * mon + fx.cutL[i] + fx.engL[i];
        fx.insR[i] = fx.monR[i] * mon + fx.cutR[i] + fx.engR[i];
        if (tapeOn) { fx.insL[i] += fx.tapeL[i]; fx.insR[i] += fx.tapeR[i]; }
    }
    if (revOn) {
        for (int i = 0; i < n; i++) {
            fx.auxInL[i] = fx.monL[i] * monRev + fx.cutL[i] * cutRev + fx.engL[i] * extRev;
            fx.auxInR[i] = fx.monR[i] * monRev + fx.cutR[i] * cutRev + fx.engR[i] * extRev;
            if (tapeOn) { fx.auxInL[i] += fx.tapeL[i] * tapeRev; fx.auxInR[i] += fx.tapeR[i] * tapeRev; }
        }
        float *pin[2] = {fx.auxInL, fx.auxInR}, *pout[2] = {fx.auxOutL, fx.auxOutR};
        fx.reverb.processBlock(pin, pout, n);
        for (int i = 0; i < n; i++) { fx.insL[i] += fx.auxOutL[i] * revDac; fx.insR[i] += fx.auxOutR[i] * revDac; }
    }
    if (compOn) {
        float *pin[2] = {fx.insL, fx.insR}, *pout[2] = {fx.insOutL, fx.insOutR};
        fx.comp.processBlock(pin, pout, n);
        for (int i = 0; i < n; i++) {   // Bus::xfade(ins_in, ins_out, ins_mix)
            fx.insL[i] += (fx.insOutL[i] - fx.insL[i]) * insMix;
            fx.insR[i] += (fx.insOutR[i] - fx.insR[i]) * insMix;
        }
    }
    if (fx.tape.isWriting()) {   // crone records dac_sink: after the effects, before the master level
        const float *src[2] = {fx.insL, fx.insR};
        fx.tape.writer.process(src, (size_t)n);
    }
    for (int i = 0; i < n; i++) {
        const float mL = fx.monL[i] * mon, mR = fx.monR[i] * mon, cL = fx.cutL[i], cR = fx.cutR[i], eL = fx.engL[i], eR = fx.engR[i];
        float oL = fx.insL[i] * dac;
        float oR = fx.insR[i] * dac;
        outL[i] = oL; outR[i] = oR;
        peakOut_[0] = std::max(peakOut_[0] * 0.9995f, std::fabs(oL));
        peakOut_[1] = std::max(peakOut_[1] * 0.9995f, std::fabs(oR));
        peakMon_[0] = std::max(peakMon_[0] * 0.9995f, std::fabs(mL));
        peakMon_[1] = std::max(peakMon_[1] * 0.9995f, std::fabs(mR));
        peakCut_[0] = std::max(peakCut_[0] * 0.9995f, std::fabs(cL));
        peakCut_[1] = std::max(peakCut_[1] * 0.9995f, std::fabs(cR));
        peakEng_[0] = std::max(peakEng_[0] * 0.9995f, std::fabs(eL));
        peakEng_[1] = std::max(peakEng_[1] * 0.9995f, std::fabs(eR));
    }
    const float pk[10] = {peakIn_[0], peakIn_[1], peakOut_[0], peakOut_[1], peakEng_[0], peakEng_[1], peakMon_[0], peakMon_[1], peakCut_[0], peakCut_[1]};
    for (int i = 0; i < 10; i++) vuPeak_[i].store(pk[i], std::memory_order_relaxed);
    ampIn_[0].store(peakIn_[0], std::memory_order_relaxed); ampIn_[1].store(peakIn_[1], std::memory_order_relaxed);
    ampOut_[0].store(peakOut_[0], std::memory_order_relaxed); ampOut_[1].store(peakOut_[1], std::memory_order_relaxed);
}

} // namespace nornsrt

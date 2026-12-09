// SPDX-License-Identifier: GPL-3.0-or-later
//
// The SuperCollider engines (see sc_engines.h). Node and bus numbers: scsynth's audio buses 0-1 are the outputs and
// 2-3 the inputs, so private audio buses start at 4; nodes this file makes have fixed IDs from 1000, voices from 2000.
#include "sc_engines.h"
#include "sc_synthdefs.h"

#include <algorithm>
#include <deque>

namespace sce {
namespace {

float linlinClip(double x, double a, double b, double c, double d) {   // sclang's linlin (clip: \minmax)
    if (x <= a) return (float)c;
    if (x >= b) return (float)d;
    return (float)((x - a) / (b - a) * (d - c) + c);
}
double arg(const double *a, int n, int i, double dflt = 0) { return i < n ? a[i] : dflt; }

// ------------------------------------------------------------------------------------------------ PolyPerc
// norns sc/engines/Engine_PolyPerc.sc: hz starts a synth with the current values, the other commands store them
class PolyPerc : public Engine {
    float amp_ = 0.3f, pw_ = 0.5f, release_ = 0.5f, cutoff_ = 1000, gain_ = 2, pan_ = 0;

  public:
    void command(int idx, const double *a, int n, const Send &send) override {
        const float v = (float)arg(a, n, 0);
        switch (idx) {
        case 0: send(OscMsg("/s_new").s("PolyPerc").i(-1).i(0).i(0).s("out").i(0).s("freq").f(v).s("pw").f(pw_)
                         .s("amp").f(amp_).s("cutoff").f(cutoff_).s("gain").f(gain_).s("release").f(release_)
                         .s("pan").f(pan_).bytes()); break;
        case 1: amp_ = v; break;
        case 2: pw_ = v; break;
        case 3: release_ = v; break;
        case 4: cutoff_ = v; break;
        case 5: gain_ = v; break;
        case 6: pan_ = v; break;
        }
    }
};

// ------------------------------------------------------------------------------------------------ MollyThePoly
// markwheeler/molly_the_poly lib/Engine_MollyThePoly.sc v1.0.2 (Mark Eats, GPL-3.0): up to 10 voices in a group,
// an lfo synth (control bus + ring-mod audio bus) ahead of them and a mixer/chorus synth after them
enum Target { kVoices, kMixer, kLfo };
struct MollyParam { const char *name, *fmt; float dflt; Target target; };
// the engine's commands from oscWaveShape on, in addCommand order, with the engine's initial values
const MollyParam kMollyParams[] = {
    {"oscWaveShape", "i", 0, kVoices}, {"pwMod", "f", 0, kVoices}, {"pwModSource", "i", 0, kVoices},
    {"freqModLfo", "f", 0, kVoices}, {"freqModEnv", "f", 0, kVoices}, {"glide", "f", 0, kVoices},
    {"mainOscLevel", "f", 1, kVoices}, {"subOscLevel", "f", 0, kVoices}, {"subOscDetune", "f", 0, kVoices},
    {"noiseLevel", "f", 0, kVoices}, {"hpFilterCutoff", "f", 10, kVoices}, {"lpFilterType", "i", 0, kVoices},
    {"lpFilterCutoff", "f", 440, kVoices}, {"lpFilterResonance", "f", 0.2f, kVoices},
    {"lpFilterCutoffEnvSelect", "i", 0, kVoices}, {"lpFilterCutoffModEnv", "f", 0, kVoices},
    {"lpFilterCutoffModLfo", "f", 0, kVoices}, {"lpFilterTracking", "f", 1, kVoices}, {"lfoFade", "f", 0, kVoices},
    {"env1Attack", "f", 0.01f, kVoices}, {"env1Decay", "f", 0.3f, kVoices}, {"env1Sustain", "f", 0.5f, kVoices},
    {"env1Release", "f", 0.5f, kVoices}, {"env2Attack", "f", 0.01f, kVoices}, {"env2Decay", "f", 0.3f, kVoices},
    {"env2Sustain", "f", 0.5f, kVoices}, {"env2Release", "f", 0.5f, kVoices}, {"ampMod", "f", 0, kVoices},
    {"ringModFade", "f", 0, kVoices}, {"ringModMix", "f", 0, kVoices},
    {"amp", "f", 0.5f, kMixer}, {"chorusMix", "f", 0, kMixer},
    {"lfoFreq", "f", 5, kLfo}, {"lfoWaveShape", "i", 0, kLfo}, {"ringModFreq", "f", 50, kLfo},
};
constexpr int kMollyNotes = 11;   // noteOn ... timbreAll come first
constexpr int kMollyParams_n = sizeof kMollyParams / sizeof kMollyParams[0];

class Molly : public Engine {
    enum { kGroup = 1000, kLfoNode = 1001, kMixerNode = 1002, kLfoBus = 0, kRingModBus = 4, kMixerBus = 5, kMaxVoices = 10 };
    struct Voice { int id, node; bool gate; };
    std::deque<Voice> voices_;   // newest first (voiceList.addFirst)
    int nextNode_ = 2000;
    float values_[kMollyParams_n];
    float pitchBendRatio_ = 1, channelPressure_ = 0, timbre_ = 0, lastFreq_ = 0;

    Voice *find(int id) {
        for (auto &v : voices_) if (v.id == id) return &v;
        return nullptr;
    }
    void remove(int node) {
        voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [node](const Voice &v) { return v.node == node; }), voices_.end());
    }
    static std::vector<uint8_t> set(int node, const char *ctl, float v) { return OscMsg("/n_set").i(node).s(ctl).f(v).bytes(); }

  public:
    Molly() { for (int i = 0; i < kMollyParams_n; i++) values_[i] = kMollyParams[i].dflt; }

    void alloc(const Send &send) override {
        send(OscMsg("/g_new").i(kGroup).i(0).i(0).bytes());                                   // voiceGroup, addToHead
        send(OscMsg("/s_new").s("lfo").i(kLfoNode).i(0).i(0)                                  // lfo, addToHead
                 .s("lfoOut").i(kLfoBus).s("ringModOut").i(kRingModBus).bytes());
        send(OscMsg("/s_new").s("mixer").i(kMixerNode).i(1).i(0)                              // mixer, addToTail
                 .s("in").i(kMixerBus).s("out").i(0).bytes());
    }

    void command(int idx, const double *a, int n, const Send &send) override {
        const int id = (int)arg(a, n, 0);
        switch (idx) {
        case 0: {   // noteOn(id, freq, vel)
            const float freq = (float)arg(a, n, 1), vel = linlinClip(arg(a, n, 2), 0, 1, 0.3, 1);
            Voice *steal = find(id);
            if (!steal && (int)voices_.size() >= kMaxVoices) {
                for (auto &v : voices_) if (!v.gate) { steal = &v; break; }
                if (!steal) steal = &voices_.back();
            }
            if (steal) {
                send(OscMsg("/n_set").i(steal->node).s("gate").f(0).s("killGate").f(0).bytes());
                remove(steal->node);
            }
            if (lastFreq_ == 0) lastFreq_ = freq;
            const int node = nextNode_++;
            if (nextNode_ < 2000) nextNode_ = 2000;
            OscMsg m("/s_new");
            m.s("voice").i(node).i(0).i(kGroup)
                .s("out").i(kMixerBus).s("lfoIn").i(kLfoBus).s("ringModIn").i(kRingModBus)
                .s("freq").f(freq).s("pitchBendRatio").f(pitchBendRatio_).s("gate").f(1).s("vel").f(vel)
                .s("pressure").f(channelPressure_).s("timbre").f(timbre_).s("lastFreq").f(lastFreq_);
            for (int i = 0; i < kMollyParams_n; i++)
                if (kMollyParams[i].target == kVoices) m.s(kMollyParams[i].name).f(values_[i]);
            send(m.bytes());
            voices_.push_front({id, node, true});
            lastFreq_ = freq;
            break;
        }
        case 1:   // noteOff(id)
            if (Voice *v = find(id)) { send(set(v->node, "gate", 0)); v->gate = false; }
            break;
        case 2:   // noteOffAll
            send(set(kGroup, "gate", 0));
            for (auto &v : voices_) v.gate = false;
            break;
        case 3:   // noteKill(id)
            if (Voice *v = find(id)) {
                send(OscMsg("/n_set").i(v->node).s("gate").f(0).s("killGate").f(0).bytes());
                remove(v->node);
            }
            break;
        case 4:   // noteKillAll
            send(OscMsg("/n_set").i(kGroup).s("gate").f(0).s("killGate").f(0).bytes());
            voices_.clear();
            break;
        case 5: if (Voice *v = find(id)) send(set(v->node, "pitchBendRatio", (float)arg(a, n, 1))); break;
        case 6: pitchBendRatio_ = (float)arg(a, n, 0, 1); send(set(kGroup, "pitchBendRatio", pitchBendRatio_)); break;
        case 7: if (Voice *v = find(id)) send(set(v->node, "pressure", (float)arg(a, n, 1))); break;
        case 8: channelPressure_ = (float)arg(a, n, 0); send(set(kGroup, "pressure", channelPressure_)); break;
        case 9: if (Voice *v = find(id)) send(set(v->node, "timbre", (float)arg(a, n, 1))); break;
        case 10: timbre_ = (float)arg(a, n, 0); send(set(kGroup, "timbre", timbre_)); break;
        default: {
            const int p = idx - kMollyNotes;
            if (p < 0 || p >= kMollyParams_n) break;
            const float v = (float)arg(a, n, 0);
            const MollyParam &d = kMollyParams[p];
            if (d.target == kVoices) values_[p] = v;   // mixer and lfo values live in their synths
            send(set(d.target == kVoices ? kGroup : d.target == kMixer ? kMixerNode : kLfoNode, d.name, v));
        }
        }
    }

    void nodeEnded(int node) override { remove(node); }   // .onFree({ voiceList.remove(newVoice) })
};

std::vector<std::pair<const char *, const char *>> mollyCommands() {
    std::vector<std::pair<const char *, const char *>> c = {
        {"noteOn", "iff"}, {"noteOff", "i"}, {"noteOffAll", ""}, {"noteKill", "i"}, {"noteKillAll", ""},
        {"pitchBend", "if"}, {"pitchBendAll", "f"}, {"pressure", "if"}, {"pressureAll", "f"}, {"timbre", "if"},
        {"timbreAll", "f"}};
    for (auto &p : kMollyParams) c.push_back({p.name, p.fmt});
    return c;
}

template <class T> std::unique_ptr<Engine> make() { return std::unique_ptr<Engine>(new T); }
template <size_t N> std::vector<Blob> blobs(const SynthDefBlob (&b)[N]) {
    std::vector<Blob> v;
    for (auto &x : b) v.push_back({x.data, x.size});
    return v;
}

} // namespace

const std::vector<Desc> &engines() {
    static const std::vector<Desc> list = {
        {"PolyPerc", {{"hz", "f"}, {"amp", "f"}, {"pw", "f"}, {"release", "f"}, {"cutoff", "f"}, {"gain", "f"}, {"pan", "f"}},
         {{kSynthDef_PolyPerc, kSynthDef_PolyPerc_size}}, make<PolyPerc>},
        {"MollyThePoly", mollyCommands(), blobs(kSynthDefs_MollyThePoly), make<Molly>},
    };
    return list;
}

const Desc *find(const std::string &name) {
    for (auto &d : engines()) if (name == d.name) return &d;
    return nullptr;
}

} // namespace sce

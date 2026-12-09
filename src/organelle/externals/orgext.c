/* orgext: Pd objects the Organelle patches expect, built into the plugin's libpd.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * On an Organelle these are externals (.pd_linux) or come with the OS. The plugin never loads binaries (libpd is
 * built without dlopen), so each one is either compiled from its published source (clocker, clockfill,
 * midiclocker: owenosborn/clocker; moog~: ggee; folder_list: hcs; midifile: mrpeach) or is a stand-in here:
 *
 *   routeOSC   mrpeach's OSC address router, as mother.pd uses it: input a list (or message) whose first element
 *              is an OSC address ("/encoder/turn 1"); [routeOSC /encoder/turn /fs] sends the data of a full match
 *              out of the matching outlet (a bang when there is none), a prefix match ("/encoder" on
 *              "/encoder/turn") the remaining address and data; anything else out of the last outlet.
 *   abl_link~  Ableton Link, replaced by the MPC's clock: tempo and beat follow the MPC's transport when the MPC
 *              reports a tempo (beat = the MPC's song position while it plays, free-running at its tempo when
 *              stopped), the object's own tempo otherwise. Outlets as the real one: step, phase, beat, tempo.
 *              "#abl_link_num_peers" gets 1 while the MPC drives it, 0 otherwise.
 *   shell      ggee's shell runs commands; here only what patches do with it: "ls <dir>" (one symbol per entry, then
 *              a bang on the right outlet) and "mkdir <dir>", inside the patch's own folder. Everything else is
 *              refused with a message in the log.
 *   strippath  ext13: a path in, its last component out.
 *
 * Paths: pdorg_pathmap (set by the runtime, called from Pd's sys_open/sys_fopen, see src/pdlib/build.sh) maps the
 * Organelle's absolute paths (/tmp/patch, /usbdrive, /sdcard, /root/version) to the plugin's folders.
 */
#include "m_pd.h"
#include "g_canvas.h"
#include <dirent.h>
#include <errno.h>
#include <glob.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/stat.h>

/* ---------------------------------------------------------------------------------------------- host hooks */

/* set by the runtime; Pd's sys_open/sys_fopen call it (patched in): nonzero = 'out' holds the mapped path */
int (*pdorg_pathmap)(const char *in, char *out, int size) = 0;

/* the MPC's clock for the tick being computed: set by the runtime on the audio thread before each 64-frame tick,
 * read by abl_link~'s perform routine on the same thread */
typedef struct { int valid, playing; double bpm, beat; } t_orgext_clock;
static __thread t_orgext_clock orgext_tick;
void orgext_set_tick_clock(int valid, int playing, double bpm, double beat)
{
    orgext_tick.valid = valid; orgext_tick.playing = playing; orgext_tick.bpm = bpm; orgext_tick.beat = beat;
}

static const char *orgext_map(const char *in, char *buf, int size)
{
    if (pdorg_pathmap && pdorg_pathmap(in, buf, size)) return buf;
    return in;
}

/* hcs folder_list calls this instead of glob() (src/pdlib/build.sh): its patterns go through the same mapping */
int orgext_glob(const char *pattern, int flags, int (*errfunc)(const char *, int), glob_t *pglob)
{
    char buf[MAXPDSTRING];
    return glob(orgext_map(pattern, buf, sizeof buf), flags, errfunc, pglob);
}

/* ---------------------------------------------------------------------------------------------- routeOSC */

static t_class *routeosc_class;
typedef struct {
    t_object x_obj;
    int x_n;
    t_symbol **x_addr;
    t_outlet **x_out;
    t_outlet *x_reject;
} t_routeosc;

static void *routeosc_new(t_symbol *s, int argc, t_atom *argv)
{
    t_routeosc *x = (t_routeosc *)pd_new(routeosc_class);
    int i;
    (void)s;
    x->x_n = argc;
    x->x_addr = (t_symbol **)getbytes(sizeof(t_symbol *) * (argc ? argc : 1));
    x->x_out = (t_outlet **)getbytes(sizeof(t_outlet *) * (argc ? argc : 1));
    for (i = 0; i < argc; i++) {
        if (argv[i].a_type == A_SYMBOL) x->x_addr[i] = argv[i].a_w.w_symbol;
        else { char b[32]; snprintf(b, sizeof b, "/%g", argv[i].a_w.w_float); x->x_addr[i] = gensym(b); }
        x->x_out[i] = outlet_new(&x->x_obj, 0);
    }
    x->x_reject = outlet_new(&x->x_obj, 0);
    return x;
}

static void routeosc_free(t_routeosc *x)
{
    freebytes(x->x_addr, sizeof(t_symbol *) * (x->x_n ? x->x_n : 1));
    freebytes(x->x_out, sizeof(t_outlet *) * (x->x_n ? x->x_n : 1));
}

/* the address: leading symbols that start with '/', joined ("/encoder" "/turn" -> "/encoder/turn") */
static void routeosc_dispatch(t_routeosc *x, int argc, t_atom *argv)
{
    char addr[MAXPDSTRING];
    int k = 0, i;
    addr[0] = 0;
    while (k < argc && argv[k].a_type == A_SYMBOL && argv[k].a_w.w_symbol->s_name[0] == '/') {
        if (strlen(addr) + strlen(argv[k].a_w.w_symbol->s_name) >= sizeof addr - 1) break;
        strcat(addr, argv[k].a_w.w_symbol->s_name);
        k++;
    }
    if (!k) { outlet_list(x->x_reject, &s_list, argc, argv); return; }
    for (i = 0; i < x->x_n; i++) {
        const char *p = x->x_addr[i]->s_name;
        const size_t lp = strlen(p);
        if (strcmp(addr, p) == 0 || (strcmp(p, "/*") == 0)) {
            if (argc - k == 0) outlet_bang(x->x_out[i]);
            else outlet_list(x->x_out[i], &s_list, argc - k, argv + k);
            return;
        }
        if (strncmp(addr, p, lp) == 0 && addr[lp] == '/') {
            t_atom *out = (t_atom *)getbytes(sizeof(t_atom) * (argc - k + 1));
            SETSYMBOL(out, gensym(addr + lp));
            if (argc - k) memcpy(out + 1, argv + k, sizeof(t_atom) * (argc - k));
            outlet_list(x->x_out[i], &s_list, argc - k + 1, out);
            freebytes(out, sizeof(t_atom) * (argc - k + 1));
            return;
        }
    }
    outlet_list(x->x_reject, &s_list, argc, argv);
}

static void routeosc_list(t_routeosc *x, t_symbol *s, int argc, t_atom *argv)
{
    (void)s;
    routeosc_dispatch(x, argc, argv);
}

static void routeosc_anything(t_routeosc *x, t_symbol *s, int argc, t_atom *argv)
{
    t_atom *a = (t_atom *)getbytes(sizeof(t_atom) * (argc + 1));
    SETSYMBOL(a, s);
    if (argc) memcpy(a + 1, argv, sizeof(t_atom) * argc);
    routeosc_dispatch(x, argc + 1, a);
    freebytes(a, sizeof(t_atom) * (argc + 1));
}

static void routeosc_setup(void)
{
    routeosc_class = class_new(gensym("routeOSC"), (t_newmethod)routeosc_new, (t_method)routeosc_free,
                               sizeof(t_routeosc), 0, A_GIMME, 0);
    class_addlist(routeosc_class, routeosc_list);
    class_addanything(routeosc_class, routeosc_anything);
}

/* ---------------------------------------------------------------------------------------------- abl_link~ */

static t_class *abllink_class;
typedef struct {
    t_object x_obj;
    t_float x_f;
    t_outlet *o_step, *o_phase, *o_beat, *o_tempo;
    t_clock *x_clock;
    double resolution, quantum, tempo;   /* own tempo, used when the MPC reports none */
    double beat;                          /* beat time at the end of the last tick */
    double lastStep;
    int haveStep, peers, peersSent;
    double sr;
} t_abllink;

static void abllink_tick(t_abllink *x)
{
    const double beat = x->beat, tempo = orgext_tick.valid ? orgext_tick.bpm : x->tempo;
    double phase = fmod(beat, x->quantum);
    if (phase < 0) phase += x->quantum;
    if (x->peers != x->peersSent) {
        t_symbol *s = gensym("#abl_link_num_peers");
        x->peersSent = x->peers;
        if (s->s_thing) pd_float(s->s_thing, (t_float)x->peers);
    }
    outlet_float(x->o_tempo, (t_float)tempo);
    outlet_float(x->o_beat, (t_float)beat);
    outlet_float(x->o_phase, (t_float)phase);
    {
        const double step = floor(beat * x->resolution);
        if (!x->haveStep || step > x->lastStep) {
            x->haveStep = 1;
            x->lastStep = step;
            outlet_float(x->o_step, (t_float)step);
        } else if (step < x->lastStep - 1) {   /* went backwards (locate, loop): silent until it passes again */
            x->lastStep = step;
        }
    }
}

static t_int *abllink_perform(t_int *w)
{
    t_abllink *x = (t_abllink *)(w[1]);
    const int n = (int)(w[2]);
    if (orgext_tick.valid && orgext_tick.playing) x->beat = orgext_tick.beat;
    else x->beat += n * (orgext_tick.valid ? orgext_tick.bpm : x->tempo) / 60.0 / x->sr;
    x->peers = orgext_tick.valid ? 1 : 0;
    clock_delay(x->x_clock, 0);
    return w + 3;
}

static void abllink_dsp(t_abllink *x, t_signal **sp)
{
    x->sr = sp[0]->s_sr > 0 ? sp[0]->s_sr : 44100;
    dsp_add(abllink_perform, 2, x, (t_int)sp[0]->s_n);
}

static void abllink_connect(t_abllink *x, t_floatarg f) { (void)x; (void)f; }
static void abllink_resolution(t_abllink *x, t_floatarg f) { x->resolution = f > 0 ? f : 1; x->haveStep = 0; }
static void abllink_tempo(t_abllink *x, t_floatarg f) { if (f > 0) x->tempo = f; }
static void abllink_reset(t_abllink *x, t_floatarg b, t_floatarg q)
{
    x->beat = b; x->haveStep = 0;
    if (q > 0) x->quantum = q;
}

static void *abllink_new(t_floatarg res, t_floatarg beat, t_floatarg quantum, t_floatarg tempo)
{
    t_abllink *x = (t_abllink *)pd_new(abllink_class);
    x->resolution = res > 0 ? res : 1;
    x->beat = beat;
    x->quantum = quantum > 0 ? quantum : 4;
    x->tempo = tempo > 0 ? tempo : 120;
    x->haveStep = 0; x->lastStep = 0; x->peers = 0; x->peersSent = -1; x->sr = 44100;
    x->o_step = outlet_new(&x->x_obj, &s_float);
    x->o_phase = outlet_new(&x->x_obj, &s_float);
    x->o_beat = outlet_new(&x->x_obj, &s_float);
    x->o_tempo = outlet_new(&x->x_obj, &s_float);
    x->x_clock = clock_new(x, (t_method)abllink_tick);
    return x;
}

static void abllink_free(t_abllink *x) { clock_free(x->x_clock); }

static void abllink_setup(void)
{
    abllink_class = class_new(gensym("abl_link~"), (t_newmethod)abllink_new, (t_method)abllink_free,
                              sizeof(t_abllink), 0, A_DEFFLOAT, A_DEFFLOAT, A_DEFFLOAT, A_DEFFLOAT, 0);
    CLASS_MAINSIGNALIN(abllink_class, t_abllink, x_f);
    class_addmethod(abllink_class, (t_method)abllink_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(abllink_class, (t_method)abllink_connect, gensym("connect"), A_DEFFLOAT, 0);
    class_addmethod(abllink_class, (t_method)abllink_resolution, gensym("resolution"), A_DEFFLOAT, 0);
    class_addmethod(abllink_class, (t_method)abllink_tempo, gensym("tempo"), A_DEFFLOAT, 0);
    class_addmethod(abllink_class, (t_method)abllink_reset, gensym("reset"), A_DEFFLOAT, A_DEFFLOAT, 0);
}

/* ---------------------------------------------------------------------------------------------- shell */

static t_class *shell_class;
typedef struct { t_object x_obj; t_canvas *x_canvas; t_outlet *x_done; } t_shell;

static void *shell_new(void)
{
    t_shell *x = (t_shell *)pd_new(shell_class);
    x->x_canvas = canvas_getcurrent();
    outlet_new(&x->x_obj, 0);
    x->x_done = outlet_new(&x->x_obj, &s_bang);
    return x;
}

static void shell_path(t_shell *x, const char *arg, char *out, int size)
{
    char tmp[MAXPDSTRING], mapped[MAXPDSTRING];
    if (arg[0] == '/') snprintf(tmp, sizeof tmp, "%s", arg);
    else snprintf(tmp, sizeof tmp, "%s/%s", canvas_getdir(x->x_canvas)->s_name, arg);
    snprintf(out, size, "%s", orgext_map(tmp, mapped, sizeof mapped));
}

static int shell_cmp(const void *a, const void *b) { return strcmp(*(const char **)a, *(const char **)b); }

static void shell_anything(t_shell *x, t_symbol *s, int argc, t_atom *argv)
{
    char path[MAXPDSTRING], arg[MAXPDSTRING];
    arg[0] = 0;
    if (argc > 0) atom_string(argv, arg, sizeof arg);
    if (!strcmp(s->s_name, "ls")) {
        DIR *d;
        shell_path(x, argc > 0 ? arg : ".", path, sizeof path);
        if ((d = opendir(path))) {
            struct dirent *e;
            char *names[1024];
            int n = 0, i;
            while ((e = readdir(d)) && n < 1024)
                if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
            closedir(d);
            qsort(names, (size_t)n, sizeof *names, shell_cmp);
            for (i = 0; i < n; i++) { outlet_symbol(x->x_obj.ob_outlet, gensym(names[i])); free(names[i]); }
        }
        outlet_bang(x->x_done);
    } else if (!strcmp(s->s_name, "mkdir") && argc > 0) {
        char cur[MAXPDSTRING];
        size_t i;
        int k = 0;
        if (!strcmp(arg, "-p") && argc > 1) atom_string(argv + 1, arg, sizeof arg);
        shell_path(x, arg, path, sizeof path);
        for (i = 1; path[i] && i < sizeof cur - 1; i++)
            if (path[i] == '/') { memcpy(cur, path, i); cur[i] = 0; mkdir(cur, 0755); }
        k = mkdir(path, 0755);
        (void)k;
        outlet_bang(x->x_done);
    } else if (!strcmp(s->s_name, "sync")) {
        outlet_bang(x->x_done);
    } else {
        post("shell: '%s' is not available on the MPC", s->s_name);
        outlet_bang(x->x_done);
    }
}

static void shell_setup(void)
{
    shell_class = class_new(gensym("shell"), (t_newmethod)shell_new, 0, sizeof(t_shell), 0, 0);
    class_addanything(shell_class, shell_anything);
}

/* ---------------------------------------------------------------------------------------------- strippath */

static t_class *strippath_class;
typedef struct { t_object x_obj; } t_strippath;
static void *strippath_new(void) { t_strippath *x = (t_strippath *)pd_new(strippath_class); outlet_new(&x->x_obj, &s_symbol); return x; }
static void strippath_symbol(t_strippath *x, t_symbol *s)
{
    const char *p = strrchr(s->s_name, '/');
    outlet_symbol(x->x_obj.ob_outlet, gensym(p ? p + 1 : s->s_name));
}
static void strippath_setup(void)
{
    strippath_class = class_new(gensym("strippath"), (t_newmethod)strippath_new, 0, sizeof(t_strippath), 0, 0);
    class_addsymbol(strippath_class, strippath_symbol);
}

/* ---------------------------------------------------------------------------------------------- fopen */

/* C&G's waveplayer~ opens its files with fopen() (patched to call this, src/pdlib/build.sh): relative paths are
 * relative to the patch's folder there (Pd runs in /tmp/patch on an Organelle), so they go through the mapping */
FILE *orgext_fopen(const char *path, const char *mode)
{
    char buf[MAXPDSTRING];
    return fopen(orgext_map(path, buf, sizeof buf), mode);
}

/* ---------------------------------------------------------------------------------------------- clockfix */

/* C&G's clockfix (CG-Pd-Library; only the binary is published): makes sure every tick 0-359 of a 360-per-beat
 * clock comes out, in order, when the clock skips some (ticks shorter than a Pd block at high tempos). Rebuilt from
 * the published ARM binary's behaviour: a jump forward by more than one outputs the ticks in between (at most 20),
 * a wrap past 359 likewise, modulo 360; one step forward or an exact wrap outputs the tick itself; negative input
 * is ignored; the very first input 0 is output once. */
static t_class *clockfix_class;
typedef struct { t_object x_obj; int last, first; } t_clockfix;
static void *clockfix_new(void)
{
    t_clockfix *x = (t_clockfix *)pd_new(clockfix_class);
    x->last = 0; x->first = 1;
    outlet_new(&x->x_obj, &s_float);
    return x;
}
static void clockfix_float(t_clockfix *x, t_floatarg f)
{
    const int n = (int)f;
    int d, c, k;
    if (n < 0) return;
    if (x->first) { x->first = 0; if (n == 0) outlet_float(x->x_obj.ob_outlet, 0); }
    if (n == x->last) return;
    d = n - x->last;
    if (d > 1) {
        c = d < 20 ? d : 20;
        for (k = 1; k <= c; k++) outlet_float(x->x_obj.ob_outlet, (t_float)(x->last + k));
    } else if (d < 0 && d != -359) {
        c = 360 - x->last + n; if (c > 20) c = 20;
        for (k = 1; k <= c; k++) outlet_float(x->x_obj.ob_outlet, (t_float)((x->last + k) % 360));
    } else outlet_float(x->x_obj.ob_outlet, (t_float)n);
    x->last = n;
}
static void clockfix_setup(void)
{
    clockfix_class = class_new(gensym("clockfix"), (t_newmethod)clockfix_new, 0, sizeof(t_clockfix), 0, 0);
    class_addfloat(clockfix_class, clockfix_float);
}

/* ---------------------------------------------------------------------------------------------- tanh~ */

static t_class *tanh_class;
typedef struct { t_object x_obj; t_float x_f; } t_tanhs;
static t_int *tanh_perform(t_int *w)
{
    t_sample *in = (t_sample *)(w[1]), *out = (t_sample *)(w[2]);
    int n = (int)(w[3]);
    while (n--) *out++ = tanhf(*in++);
    return w + 4;
}
static void tanh_dsp(t_tanhs *x, t_signal **sp) { (void)x; dsp_add(tanh_perform, 3, sp[0]->s_vec, sp[1]->s_vec, (t_int)sp[0]->s_n); }
static void *tanh_new(void) { t_tanhs *x = (t_tanhs *)pd_new(tanh_class); x->x_f = 0; outlet_new(&x->x_obj, &s_signal); return x; }
static void tanh_setup(void)
{
    tanh_class = class_new(gensym("tanh~"), (t_newmethod)tanh_new, 0, sizeof(t_tanhs), 0, 0);
    CLASS_MAINSIGNALIN(tanh_class, t_tanhs, x_f);
    class_addmethod(tanh_class, (t_method)tanh_dsp, gensym("dsp"), A_CANT, 0);
}

/* ---------------------------------------------------------------------------------------------- pvu~ */

/* iemlib's peak meter: every <metro> ms (default 300) the peak since the last report, in dB (0 dB = 1.0, floor
 * -99.9), falling by at most what <release> ms (default 2000) allow from a higher previous value */
static t_class *pvu_class;
typedef struct { t_object x_obj; t_float x_f; t_clock *x_clock; float peak, shown, metro, release; } t_pvu;
static void pvu_tick(t_pvu *x)
{
    float db = x->peak > 0.0000100f ? 20.f * log10f(x->peak) : -99.9f;
    const float fall = 100.f * x->metro / (x->release > 1 ? x->release : 1);
    if (db < x->shown - fall) db = x->shown - fall;
    x->shown = db;
    x->peak = 0;
    outlet_float(x->x_obj.ob_outlet, db);
    clock_delay(x->x_clock, x->metro);
}
static t_int *pvu_perform(t_int *w)
{
    t_pvu *x = (t_pvu *)(w[1]);
    t_sample *in = (t_sample *)(w[2]);
    int n = (int)(w[3]);
    float p = x->peak;
    while (n--) { const float a = fabsf(*in++); if (a > p) p = a; }
    x->peak = p;
    return w + 4;
}
static void pvu_dsp(t_pvu *x, t_signal **sp) { dsp_add(pvu_perform, 3, x, sp[0]->s_vec, (t_int)sp[0]->s_n); }
static void *pvu_new(t_floatarg metro, t_floatarg release)
{
    t_pvu *x = (t_pvu *)pd_new(pvu_class);
    x->x_f = 0; x->peak = 0; x->shown = -99.9f;
    x->metro = metro >= 10 ? metro : 300; x->release = release > 0 ? release : 2000;
    outlet_new(&x->x_obj, &s_float);
    x->x_clock = clock_new(x, (t_method)pvu_tick);
    clock_delay(x->x_clock, x->metro);
    return x;
}
static void pvu_free(t_pvu *x) { clock_free(x->x_clock); }
static void pvu_setup(void)
{
    pvu_class = class_new(gensym("pvu~"), (t_newmethod)pvu_new, (t_method)pvu_free, sizeof(t_pvu), 0, A_DEFFLOAT, A_DEFFLOAT, 0);
    CLASS_MAINSIGNALIN(pvu_class, t_pvu, x_f);
    class_addmethod(pvu_class, (t_method)pvu_dsp, gensym("dsp"), A_CANT, 0);
}

/* ---------------------------------------------------------------------------------------------- else/dir */

/* ELSE's [dir] (porres/pd-else), as the Organelle patches use it: files of one directory, sorted, optionally only
 * one extension (-ext .wav). Outlets: file names (dump/bang: each as a symbol; seek/next: one), the directory,
 * the number of files, the open flag. open <dir> (relative to the current one, or absolute), reopen, reset (the
 * patch's folder), dir, n, seek <n> (from 1, wrapping), next, ext <sym>. */
static t_class *edir_class;
typedef struct {
    t_object x_obj;
    t_canvas *x_canvas;
    t_symbol *x_dir, *x_ext;
    char **files;
    int n, seek;
    t_outlet *o_dir, *o_n, *o_flag;
} t_edir;

static void edir_clear(t_edir *x)
{
    int i;
    for (i = 0; i < x->n; i++) free(x->files[i]);
    free(x->files); x->files = 0; x->n = 0;
}

static int edir_load(t_edir *x, const char *dir)
{
    char buf[MAXPDSTRING];
    DIR *d = opendir(orgext_map(dir, buf, sizeof buf));
    struct dirent *e;
    int cap = 0;
    if (!d) return 0;
    edir_clear(x);
    while ((e = readdir(d))) {
        const char *nm = e->d_name;
        char full[MAXPDSTRING];
        struct stat st;
        if (nm[0] == '.') continue;
        snprintf(full, sizeof full, "%s/%s", orgext_map(dir, buf, sizeof buf), nm);
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (x->x_ext && *x->x_ext->s_name) {
            const size_t ln = strlen(nm), le = strlen(x->x_ext->s_name);
            if (ln < le || strcasecmp(nm + ln - le, x->x_ext->s_name)) continue;
        }
        if (x->n == cap) { cap = cap ? cap * 2 : 32; x->files = (char **)realloc(x->files, sizeof(char *) * (size_t)cap); }
        x->files[x->n++] = strdup(nm);
    }
    closedir(d);
    qsort(x->files, (size_t)x->n, sizeof(char *), shell_cmp);
    x->x_dir = gensym(dir);
    x->seek = 0;
    return 1;
}

static void edir_resolve(t_edir *x, const char *rel, char *out, int size)
{
    if (rel[0] == '/') snprintf(out, (size_t)size, "%s", rel);
    else snprintf(out, (size_t)size, "%s/%s", x->x_dir->s_name, rel);
}

static void edir_open(t_edir *x, t_symbol *s)
{
    char p[MAXPDSTRING];
    if (!s || !*s->s_name) { outlet_float(x->o_flag, 0); return; }
    edir_resolve(x, s->s_name, p, sizeof p);
    outlet_float(x->o_flag, edir_load(x, p) ? 1 : 0);
}
static void edir_reopen(t_edir *x) { edir_load(x, x->x_dir->s_name); }
static void edir_reset(t_edir *x) { edir_load(x, canvas_getdir(x->x_canvas)->s_name); }
static void edir_dir(t_edir *x) { outlet_symbol(x->o_dir, x->x_dir); }
static void edir_n(t_edir *x) { outlet_float(x->o_n, (t_float)x->n); }
static void edir_dump(t_edir *x)
{
    int i;
    for (i = 0; i < x->n; i++) outlet_symbol(x->x_obj.ob_outlet, gensym(x->files[i]));
    outlet_float(x->o_n, (t_float)x->n);
}
static void edir_seek(t_edir *x, t_floatarg f)
{
    int k = (int)f;
    if (!x->n) return;
    if (k < 1) k = 1;
    k = (k - 1) % x->n;
    x->seek = k;
    outlet_symbol(x->x_obj.ob_outlet, gensym(x->files[k]));
}
static void edir_next(t_edir *x) { if (x->n) edir_seek(x, (t_float)((x->seek + 1) % x->n + 1)); }
static void edir_ext(t_edir *x, t_symbol *s) { x->x_ext = s; edir_reopen(x); }

static void *edir_new(t_symbol *s, int argc, t_atom *argv)
{
    t_edir *x = (t_edir *)pd_new(edir_class);
    t_symbol *open = 0;
    int level = 0, i;
    t_canvas *c;
    (void)s;
    x->x_canvas = canvas_getcurrent();
    x->x_ext = &s_; x->files = 0; x->n = 0; x->seek = 0;
    for (i = 0; i < argc; i++) {
        if (argv[i].a_type == A_SYMBOL && !strcmp(argv[i].a_w.w_symbol->s_name, "-ext") && i + 1 < argc) {
            x->x_ext = atom_getsymbol(argv + i + 1); i++;
        } else if (argv[i].a_type == A_FLOAT) level = (int)argv[i].a_w.w_float;
        else if (argv[i].a_type == A_SYMBOL) open = argv[i].a_w.w_symbol;
    }
    c = x->x_canvas;
    while (level-- > 0 && c && c->gl_owner) c = canvas_getrootfor(c->gl_owner);
    x->x_canvas = c ? c : x->x_canvas;
    outlet_new(&x->x_obj, 0);
    x->o_dir = outlet_new(&x->x_obj, &s_symbol);
    x->o_n = outlet_new(&x->x_obj, &s_float);
    x->o_flag = outlet_new(&x->x_obj, &s_float);
    x->x_dir = canvas_getdir(x->x_canvas);
    edir_load(x, x->x_dir->s_name);
    if (open) { char p[MAXPDSTRING]; edir_resolve(x, open->s_name, p, sizeof p); edir_load(x, p); }
    return x;
}
static void edir_free(t_edir *x) { edir_clear(x); }
static void edir_setup(void)
{
    edir_class = class_new(gensym("else/dir"), (t_newmethod)edir_new, (t_method)edir_free, sizeof(t_edir), 0, A_GIMME, 0);
    class_addbang(edir_class, edir_dump);
    class_addmethod(edir_class, (t_method)edir_dump, gensym("dump"), 0);
    class_addmethod(edir_class, (t_method)edir_open, gensym("open"), A_DEFSYM, 0);
    class_addmethod(edir_class, (t_method)edir_reopen, gensym("reopen"), 0);
    class_addmethod(edir_class, (t_method)edir_reset, gensym("reset"), 0);
    class_addmethod(edir_class, (t_method)edir_dir, gensym("dir"), 0);
    class_addmethod(edir_class, (t_method)edir_n, gensym("n"), 0);
    class_addmethod(edir_class, (t_method)edir_seek, gensym("seek"), A_FLOAT, 0);
    class_addmethod(edir_class, (t_method)edir_next, gensym("next"), 0);
    class_addmethod(edir_class, (t_method)edir_ext, gensym("ext"), A_DEFSYM, 0);
}

/* ---------------------------------------------------------------------------------------------- setup */

void clocker_setup(void);
void clockfill_setup(void);
void midiclocker_setup(void);
void moog_tilde_setup(void);
void folder_list_setup(void);
void midifile_setup(void);
void freeverb_tilde_setup(void);
void waveplayer_tilde_setup(void);

void orgext_setup(void)
{
    routeosc_setup();
    abllink_setup();
    shell_setup();
    strippath_setup();
    clocker_setup();
    clockfill_setup();
    midiclocker_setup();
    moog_tilde_setup();
    folder_list_setup();
    midifile_setup();
    freeverb_tilde_setup();
    waveplayer_tilde_setup();
    clockfix_setup();
    tanh_setup();
    pvu_setup();
    edir_setup();
}

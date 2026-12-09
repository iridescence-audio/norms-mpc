/* pd~ and stdout for the Organelle patches, inside one process.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * On an Organelle some patches put part of themselves in a second Pd process with [pd~] ("pd~ start -nogui
 * sub.pd"), to use a second core. Here the sub-patch runs in a second libpd instance owned by the runtime
 * (src/organelle/orgrt.cpp): created and freed on the control thread (creating an instance inside a running Pd tick
 * would deadlock on Pd's global lock), processed by the audio thread right after each tick of the parent, so its
 * audio arrives one 64-frame block later (pd~ itself adds at least that through its FIFO).
 *
 * As Pd's pd~: creation flags -ninsig n, -noutsig n (default 2 and 2; -sr, -fifo, -pddir, -scheddir accepted and
 * ignored); the first inlet takes signal and messages; outlets: messages from the sub-patch's [stdout], then the
 * signals. "pd~ start <flags> file.pd [args]" starts (the file relative to the patch), "pd~ stop" stops; anything
 * else ("vol-in 0.5") is evaluated in the sub-patch as a message to that receiver. [stdout] in the sub-patch
 * sends back to [pd~]'s first outlet.
 */
#include "m_pd.h"
#include <stdio.h>
#include <string.h>

void *orgrt_sub_new(int nin, int nout);
void orgrt_sub_start(void *s, const char *dir, const char *file);
void orgrt_sub_stop(void *s);
void orgrt_sub_free(void *s);
void orgrt_sub_send(void *s, const char *text);
void orgrt_sub_io(void *s, t_sample **in, t_sample **out, int n);
int orgrt_sub_take(void *s, char *buf, int size);
void orgrt_sub_stdout(const char *text);

static t_class *pdtilde_class;
typedef struct {
    t_object x_obj;
    t_float x_f;
    t_canvas *x_canvas;
    int nin, nout, n;
    void *sub;
    t_outlet *x_msg;
    t_clock *x_clock;
    t_sample **ins, **outs;
} t_pdtilde;

static void pdtilde_tick(t_pdtilde *x)
{
    char buf[MAXPDSTRING * 4];
    t_binbuf *b = binbuf_new();
    while (orgrt_sub_take(x->sub, buf, sizeof buf)) {
        int ac, i, start = 0;
        t_atom *av;
        binbuf_clear(b);
        binbuf_text(b, buf, strlen(buf));
        ac = binbuf_getnatom(b); av = binbuf_getvec(b);
        for (i = 0; i <= ac; i++) {
            if (i < ac && av[i].a_type != A_SEMI && av[i].a_type != A_COMMA) continue;
            if (i > start) {
                if (av[start].a_type == A_SYMBOL) outlet_anything(x->x_msg, av[start].a_w.w_symbol, i - start - 1, av + start + 1);
                else outlet_list(x->x_msg, &s_list, i - start, av + start);
            }
            start = i + 1;
        }
    }
    binbuf_free(b);
}

static t_int *pdtilde_perform(t_int *w)
{
    t_pdtilde *x = (t_pdtilde *)(w[1]);
    orgrt_sub_io(x->sub, x->ins, x->outs, x->n);
    clock_delay(x->x_clock, 0);   /* the [stdout] messages of the sub's last block, from the scheduler */
    return w + 2;
}

static void pdtilde_dsp(t_pdtilde *x, t_signal **sp)
{
    int i;
    x->n = sp[0]->s_n;
    for (i = 0; i < x->nin; i++) x->ins[i] = sp[i]->s_vec;
    for (i = 0; i < x->nout; i++) x->outs[i] = sp[(x->nin ? x->nin : 1) + i]->s_vec;
    dsp_add(pdtilde_perform, 1, x);
}

static void pdtilde_pdtilde(t_pdtilde *x, t_symbol *s, int argc, t_atom *argv)
{
    (void)s;
    if (argc > 0 && argv[0].a_type == A_SYMBOL && !strcmp(argv[0].a_w.w_symbol->s_name, "start")) {
        int i;
        for (i = 1; i < argc; i++) {
            if (argv[i].a_type != A_SYMBOL) continue;
            {
                const char *f = argv[i].a_w.w_symbol->s_name;
                const size_t l = strlen(f);
                if (l > 3 && !strcmp(f + l - 3, ".pd")) {
                    orgrt_sub_start(x->sub, canvas_getdir(x->x_canvas)->s_name, f);
                    return;
                }
            }
        }
        pd_error(x, "pd~ start: no .pd file given");
    } else if (argc > 0 && argv[0].a_type == A_SYMBOL && !strcmp(argv[0].a_w.w_symbol->s_name, "stop")) {
        orgrt_sub_stop(x->sub);
    }
}

static void pdtilde_anything(t_pdtilde *x, t_symbol *s, int argc, t_atom *argv)
{
    char buf[MAXPDSTRING * 4];
    int i;
    size_t at;
    snprintf(buf, sizeof buf, "%s", s->s_name);
    at = strlen(buf);
    for (i = 0; i < argc && at < sizeof buf - 64; i++) {
        buf[at++] = ' ';
        atom_string(argv + i, buf + at, (unsigned)(sizeof buf - at - 2));
        at = strlen(buf);
    }
    if (at < sizeof buf - 2) { buf[at++] = ';'; buf[at] = 0; }
    orgrt_sub_send(x->sub, buf);
}

static void *pdtilde_new(t_symbol *s, int argc, t_atom *argv)
{
    t_pdtilde *x = (t_pdtilde *)pd_new(pdtilde_class);
    int nin = 2, nout = 2, j;
    (void)s;
    while (argc > 0 && argv[0].a_type == A_SYMBOL && argv[0].a_w.w_symbol->s_name[0] == '-') {
        const char *f = argv[0].a_w.w_symbol->s_name;
        if (!strcmp(f, "-ninsig") && argc > 1) nin = (int)atom_getfloatarg(1, argc, argv);
        else if (!strcmp(f, "-noutsig") && argc > 1) nout = (int)atom_getfloatarg(1, argc, argv);
        if ((!strcmp(f, "-ninsig") || !strcmp(f, "-noutsig") || !strcmp(f, "-sr") || !strcmp(f, "-fifo") ||
             !strcmp(f, "-pddir") || !strcmp(f, "-scheddir")) && argc > 1) { argc -= 2; argv += 2; }
        else { argc--; argv++; }
    }
    if (nin < 0) nin = 0;
    if (nout < 0) nout = 0;
    if (nin > 16) nin = 16;
    if (nout > 16) nout = 16;
    x->nin = nin; x->nout = nout; x->n = 64; x->x_f = 0;
    x->x_canvas = canvas_getcurrent();
    x->ins = (t_sample **)getbytes(sizeof(t_sample *) * 16);
    x->outs = (t_sample **)getbytes(sizeof(t_sample *) * 16);
    for (j = 1; j < nin; j++) inlet_new(&x->x_obj, &x->x_obj.ob_pd, &s_signal, &s_signal);
    x->x_msg = outlet_new(&x->x_obj, 0);
    for (j = 0; j < nout; j++) outlet_new(&x->x_obj, &s_signal);
    x->x_clock = clock_new(x, (t_method)pdtilde_tick);
    x->sub = orgrt_sub_new(nin, nout);
    return x;
}

static void pdtilde_free(t_pdtilde *x)
{
    clock_free(x->x_clock);
    orgrt_sub_free(x->sub);
    freebytes(x->ins, sizeof(t_sample *) * 16);
    freebytes(x->outs, sizeof(t_sample *) * 16);
}

/* libpd_init calls this (LIBPD_EXTRA): our pd~ instead of Pd's subprocess one */
void pd_tilde_setup(void)
{
    pdtilde_class = class_new(gensym("pd~"), (t_newmethod)pdtilde_new, (t_method)pdtilde_free, sizeof(t_pdtilde), 0, A_GIMME, 0);
    CLASS_MAINSIGNALIN(pdtilde_class, t_pdtilde, x_f);
    class_addmethod(pdtilde_class, (t_method)pdtilde_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(pdtilde_class, (t_method)pdtilde_pdtilde, gensym("pd~"), A_GIMME, 0);
    class_addanything(pdtilde_class, pdtilde_anything);
}

/* ---------------------------------------------------------------------------------------------- stdout */

static t_class *stdout_class;
typedef struct { t_object x_obj; } t_stdout;
static void *stdout_new(void) { return pd_new(stdout_class); }
static void stdout_anything(t_stdout *x, t_symbol *s, int argc, t_atom *argv)
{
    char buf[MAXPDSTRING * 4];
    int i;
    size_t at;
    (void)x;
    snprintf(buf, sizeof buf, "%s", s->s_name);
    at = strlen(buf);
    for (i = 0; i < argc && at < sizeof buf - 64; i++) {
        buf[at++] = ' ';
        atom_string(argv + i, buf + at, (unsigned)(sizeof buf - at - 2));
        at = strlen(buf);
    }
    if (at < sizeof buf - 2) { buf[at++] = ';'; buf[at] = 0; }
    orgrt_sub_stdout(buf);
}

/* libpd_init calls this (LIBPD_EXTRA): [stdout] talks to the parent's [pd~], not to the process's stdout */
void stdout_setup(void)
{
    stdout_class = class_new(gensym("stdout"), (t_newmethod)stdout_new, 0, sizeof(t_stdout), 0, 0);
    class_addanything(stdout_class, stdout_anything);
}

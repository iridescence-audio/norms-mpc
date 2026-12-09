/* freeverb~ for the Organelle patches: Jezar at Dreampoint's Freeverb (public domain), written for this port with the
 * interface of Olaf Matthes' Pd external that the patches load: two signal inlets and outlets (left, right) and the
 * messages roomsize, damping, width, wet, dry (0-1), freeze and bypass (0/1). Defaults and scalings are Freeverb's
 * (room 0.5, damping 0.5, wet 1/3, dry 0, width 1). Tunings are Freeverb's 44.1 kHz ones, scaled to the sample rate.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "m_pd.h"
#include <string.h>

#define NCOMB 8
#define NAP 4
#define SPREAD 23
static const int combTuning[NCOMB] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
static const int apTuning[NAP] = {556, 441, 341, 225};
#define FIXEDGAIN 0.015f
#define SCALEWET 3.f
#define SCALEDRY 2.f
#define SCALEDAMP 0.4f
#define SCALEROOM 0.28f
#define OFFSETROOM 0.7f
#define MAXLEN 4096   /* 1617 + 23 at up to 96 kHz, rounded up */

typedef struct { float buf[MAXLEN]; int len, idx; float store, feedback, damp1, damp2; } t_comb;
typedef struct { float buf[MAXLEN]; int len, idx; } t_ap;

static t_class *freeverb_class;
typedef struct {
    t_object x_obj;
    t_float x_f;
    t_comb combL[NCOMB], combR[NCOMB];
    t_ap apL[NAP], apR[NAP];
    float room, damp, wet, dry, width;   /* 0-1 settings */
    float gain, roomsize1, damp1, wet1, wet2, dry1;
    int freeze, bypass;
} t_freeverb;

static void fv_update(t_freeverb *x)
{
    int i;
    const float wet = x->wet * SCALEWET;
    x->wet1 = wet * (x->width / 2 + 0.5f);
    x->wet2 = wet * ((1 - x->width) / 2);
    x->dry1 = x->dry * SCALEDRY;
    if (x->freeze) { x->roomsize1 = 1; x->damp1 = 0; x->gain = 0; }
    else { x->roomsize1 = x->room * SCALEROOM + OFFSETROOM; x->damp1 = x->damp * SCALEDAMP; x->gain = FIXEDGAIN; }
    for (i = 0; i < NCOMB; i++) {
        x->combL[i].feedback = x->combR[i].feedback = x->roomsize1;
        x->combL[i].damp1 = x->combR[i].damp1 = x->damp1;
        x->combL[i].damp2 = x->combR[i].damp2 = 1 - x->damp1;
    }
}

static inline float comb_tick(t_comb *c, float in)
{
    float out = c->buf[c->idx];
    c->store = out * c->damp2 + c->store * c->damp1;
    c->buf[c->idx] = in + c->store * c->feedback;
    if (++c->idx >= c->len) c->idx = 0;
    return out;
}

static inline float ap_tick(t_ap *a, float in)
{
    float b = a->buf[a->idx];
    float out = -in + b;
    a->buf[a->idx] = in + b * 0.5f;
    if (++a->idx >= a->len) a->idx = 0;
    return out;
}

static t_int *freeverb_perform(t_int *w)
{
    t_freeverb *x = (t_freeverb *)(w[1]);
    t_sample *inL = (t_sample *)(w[2]), *inR = (t_sample *)(w[3]), *outL = (t_sample *)(w[4]), *outR = (t_sample *)(w[5]);
    int n = (int)(w[6]), i, k;
    for (i = 0; i < n; i++) {
        const float l = inL[i], r = inR[i];
        float oL = 0, oR = 0;
        const float input = (l + r) * x->gain;
        if (x->bypass) { outL[i] = l; outR[i] = r; continue; }
        for (k = 0; k < NCOMB; k++) { oL += comb_tick(&x->combL[k], input); oR += comb_tick(&x->combR[k], input); }
        for (k = 0; k < NAP; k++) { oL = ap_tick(&x->apL[k], oL); oR = ap_tick(&x->apR[k], oR); }
        outL[i] = oL * x->wet1 + oR * x->wet2 + l * x->dry1;
        outR[i] = oR * x->wet1 + oL * x->wet2 + r * x->dry1;
    }
    return w + 7;
}

static void freeverb_dsp(t_freeverb *x, t_signal **sp)
{
    const float scale = sp[0]->s_sr > 0 ? sp[0]->s_sr / 44100.f : 1.f;
    int i;
    for (i = 0; i < NCOMB; i++) {
        int l = (int)(combTuning[i] * scale), r = (int)((combTuning[i] + SPREAD) * scale);
        x->combL[i].len = l < 1 ? 1 : l > MAXLEN ? MAXLEN : l;
        x->combR[i].len = r < 1 ? 1 : r > MAXLEN ? MAXLEN : r;
        if (x->combL[i].idx >= x->combL[i].len) x->combL[i].idx = 0;
        if (x->combR[i].idx >= x->combR[i].len) x->combR[i].idx = 0;
    }
    for (i = 0; i < NAP; i++) {
        int l = (int)(apTuning[i] * scale), r = (int)((apTuning[i] + SPREAD) * scale);
        x->apL[i].len = l < 1 ? 1 : l > MAXLEN ? MAXLEN : l;
        x->apR[i].len = r < 1 ? 1 : r > MAXLEN ? MAXLEN : r;
        if (x->apL[i].idx >= x->apL[i].len) x->apL[i].idx = 0;
        if (x->apR[i].idx >= x->apR[i].len) x->apR[i].idx = 0;
    }
    dsp_add(freeverb_perform, 6, x, sp[0]->s_vec, sp[1]->s_vec, sp[2]->s_vec, sp[3]->s_vec, (t_int)sp[0]->s_n);
}

static float clamp01(t_floatarg f) { return f < 0 ? 0 : f > 1 ? 1 : (float)f; }
static void fv_roomsize(t_freeverb *x, t_floatarg f) { x->room = clamp01(f); fv_update(x); }
static void fv_damping(t_freeverb *x, t_floatarg f) { x->damp = clamp01(f); fv_update(x); }
static void fv_width(t_freeverb *x, t_floatarg f) { x->width = clamp01(f); fv_update(x); }
static void fv_wet(t_freeverb *x, t_floatarg f) { x->wet = clamp01(f); fv_update(x); }
static void fv_dry(t_freeverb *x, t_floatarg f) { x->dry = clamp01(f); fv_update(x); }
static void fv_freeze(t_freeverb *x, t_floatarg f) { x->freeze = f != 0; fv_update(x); }
static void fv_bypass(t_freeverb *x, t_floatarg f) { x->bypass = f != 0; }
static void fv_print(t_freeverb *x)
{
    post("freeverb~: roomsize %g damping %g width %g wet %g dry %g freeze %d bypass %d", x->room, x->damp, x->width,
         x->wet, x->dry, x->freeze, x->bypass);
}

static void *freeverb_new(void)
{
    t_freeverb *x = (t_freeverb *)pd_new(freeverb_class);
    memset((char *)x + sizeof(t_object), 0, sizeof(t_freeverb) - sizeof(t_object));
    inlet_new(&x->x_obj, &x->x_obj.ob_pd, &s_signal, &s_signal);
    outlet_new(&x->x_obj, &s_signal);
    outlet_new(&x->x_obj, &s_signal);
    x->room = 0.5f; x->damp = 0.5f; x->wet = 1.f / SCALEWET; x->dry = 0; x->width = 1;
    fv_update(x);
    return x;
}

void freeverb_tilde_setup(void)
{
    freeverb_class = class_new(gensym("freeverb~"), (t_newmethod)freeverb_new, 0, sizeof(t_freeverb), 0, 0);
    CLASS_MAINSIGNALIN(freeverb_class, t_freeverb, x_f);
    class_addmethod(freeverb_class, (t_method)freeverb_dsp, gensym("dsp"), A_CANT, 0);
    class_addmethod(freeverb_class, (t_method)fv_roomsize, gensym("roomsize"), A_FLOAT, 0);
    class_addmethod(freeverb_class, (t_method)fv_damping, gensym("damping"), A_FLOAT, 0);
    class_addmethod(freeverb_class, (t_method)fv_width, gensym("width"), A_FLOAT, 0);
    class_addmethod(freeverb_class, (t_method)fv_wet, gensym("wet"), A_FLOAT, 0);
    class_addmethod(freeverb_class, (t_method)fv_dry, gensym("dry"), A_FLOAT, 0);
    class_addmethod(freeverb_class, (t_method)fv_freeze, gensym("freeze"), A_FLOAT, 0);
    class_addmethod(freeverb_class, (t_method)fv_bypass, gensym("bypass"), A_FLOAT, 0);
    class_addmethod(freeverb_class, (t_method)fv_print, gensym("print"), 0);
}

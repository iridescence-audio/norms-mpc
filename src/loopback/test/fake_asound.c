/* stand-in for libasound.so.2 in the hook test: "reads" a ramp, "writes" anything, never touches hardware */
typedef long sframes_t;
typedef unsigned long uframes_t;
sframes_t snd_pcm_readi(void *pcm, void *buf, uframes_t n) { int *p = (int *)buf; for (uframes_t i = 0; i < 2 * n; i++) p[i] = (int)(i * 1000); return (sframes_t)n; }
sframes_t snd_pcm_writei(void *pcm, const void *buf, uframes_t n) { return (sframes_t)n; }
sframes_t snd_pcm_readn(void *pcm, void **bufs, uframes_t n) { return (sframes_t)n; }
sframes_t snd_pcm_writen(void *pcm, void **bufs, uframes_t n) { return (sframes_t)n; }
/* stream formats as the MPC app's (capture pcm = (void *)1: 2 ch, playback = (void *)2: 6 ch; S32_LE, 44100, 128) */
typedef struct { void *pcm; } fake_params;
#include <stdlib.h>
int snd_pcm_hw_params_malloc(void **p) { *p = calloc(1, sizeof(fake_params)); return 0; }
void snd_pcm_hw_params_free(void *p) { free(p); }
int snd_pcm_hw_params_current(void *pcm, void *p) { ((fake_params *)p)->pcm = pcm; return 0; }
int snd_pcm_hw_params_get_channels(const void *p, unsigned *v) { *v = ((const fake_params *)p)->pcm == (void *)1 ? 2 : 6; return 0; }
int snd_pcm_hw_params_get_rate(const void *p, unsigned *v, int *d) { *v = 44100; return 0; }
int snd_pcm_hw_params_get_period_size(const void *p, unsigned long *v, int *d) { *v = 128; return 0; }
int snd_pcm_hw_params_get_buffer_size(const void *p, unsigned long *v) { *v = 256; return 0; }
int snd_pcm_hw_params_get_format(const void *p, int *v) { *v = 10; return 0; }
const char *snd_pcm_name(void *pcm) { return "fake"; }
const char *snd_pcm_format_name(int f) { return "S32_LE"; }
int snd_pcm_format_physical_width(int f) { return 32; }

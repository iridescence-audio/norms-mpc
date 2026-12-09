// The libsndfile C calls crone's Tape.h makes, on dr_wav (as sndfile_drwav.h does for BufDiskWorker): open a WAV
// for reading (whatever dr_wav reads: PCM, float, A/mu-law; RF64, W64, AIFF) or for writing (WAV PCM 8/16/24/32-bit,
// clipped as SFC_SET_CLIPPING asks), read/write interleaved float frames, seek to a frame, close.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "third_party/dr_wav.h"

#ifndef SFM_READ
#define SFM_READ 0x10
#endif
#ifndef SFM_WRITE
#define SFM_WRITE 0x20
#endif
#ifndef SF_FORMAT_WAV
#define SF_FORMAT_WAV 0x010000
#endif
#ifndef SF_FORMAT_PCM_24
#define SF_FORMAT_PCM_24 0x0003
#endif
#ifndef SFC_SET_CLIPPING
#define SFC_SET_CLIPPING 0x10C0
#endif
#ifndef SF_TRUE
#define SF_TRUE 1
#endif
#define SF_FORMAT_PCM_16 0x0002
#define SF_FORMAT_PCM_32 0x0004
#define SF_FORMAT_PCM_U8 0x0005
#define SF_FORMAT_SUBMASK 0x0000FFFF
#define SF_ERR_NO_ERROR 0

typedef int64_t sf_count_t;
struct SF_INFO {
    sf_count_t frames;
    int samplerate, channels, format, sections, seekable;
};
struct SNDFILE {
    drwav wav;
    bool writing;
    int bits;
    std::vector<uint8_t> scratch;
};

inline SNDFILE *sf_open(const char *path, int mode, SF_INFO *info) {
    auto *f = new SNDFILE{};
    if (mode == SFM_WRITE) {
        const int sub = info->format & SF_FORMAT_SUBMASK;
        f->bits = sub == SF_FORMAT_PCM_U8 ? 8 : sub == SF_FORMAT_PCM_16 ? 16 : sub == SF_FORMAT_PCM_32 ? 32 : 24;
        drwav_data_format fmt{};
        fmt.container = drwav_container_riff;
        fmt.format = DR_WAVE_FORMAT_PCM;
        fmt.channels = (drwav_uint32)info->channels;
        fmt.sampleRate = (drwav_uint32)info->samplerate;
        fmt.bitsPerSample = (drwav_uint32)f->bits;
        if (!drwav_init_file_write(&f->wav, path, &fmt, nullptr)) { delete f; return nullptr; }
        f->writing = true;
        return f;
    }
    if (!drwav_init_file(&f->wav, path, nullptr)) { delete f; return nullptr; }
    info->frames = (sf_count_t)f->wav.totalPCMFrameCount;
    info->samplerate = (int)f->wav.sampleRate;
    info->channels = (int)f->wav.channels;
    info->format = SF_FORMAT_WAV;
    info->sections = 1;
    info->seekable = 1;
    return f;
}
inline int sf_close(SNDFILE *f) {
    if (!f) return 0;
    drwav_uninit(&f->wav);
    delete f;
    return 0;
}
inline sf_count_t sf_readf_float(SNDFILE *f, float *p, sf_count_t n) {
    return f && !f->writing ? (sf_count_t)drwav_read_pcm_frames_f32(&f->wav, (drwav_uint64)n, p) : 0;
}
inline sf_count_t sf_writef_float(SNDFILE *f, const float *p, sf_count_t n) {
    if (!f || !f->writing) return 0;
    const size_t count = (size_t)n * f->wav.channels, bytes = (size_t)f->bits / 8;
    f->scratch.resize(count * bytes);
    uint8_t *d = f->scratch.data();
    for (size_t i = 0; i < count; i++) {
        const double x = p[i] > 1.f ? 1.0 : p[i] < -1.f ? -1.0 : (double)p[i];
        if (f->bits == 8) { long v = std::lrint(x * 127.0) + 128; *d++ = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); continue; }
        const double full = f->bits == 16 ? 32768.0 : f->bits == 24 ? 8388608.0 : 2147483648.0;
        long long v = std::llrint(x * full);
        if (v > (long long)full - 1) v = (long long)full - 1;
        for (size_t b = 0; b < bytes; b++) *d++ = (uint8_t)((v >> (8 * b)) & 0xff);
    }
    return (sf_count_t)drwav_write_pcm_frames(&f->wav, (drwav_uint64)n, f->scratch.data());
}
inline sf_count_t sf_seek(SNDFILE *f, sf_count_t frame, int /*whence: SEEK_SET*/) {
    return f && !f->writing && drwav_seek_to_pcm_frame(&f->wav, (drwav_uint64)frame) ? frame : -1;
}
inline int sf_error(SNDFILE *) { return SF_ERR_NO_ERROR; }
inline const char *sf_strerror(SNDFILE *) { return "dr_wav could not open or read the file"; }
inline int sf_command(SNDFILE *, int, void *, int) { return 0; }   // clipping is always on

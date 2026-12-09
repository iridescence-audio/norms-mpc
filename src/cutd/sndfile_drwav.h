// cutd: the subset of libsndfile's C++ API (sndfile.hh) that crone's BufDiskWorker uses, on dr_wav.
// Reads WAV (PCM 8/16/24/32, float, A-law, mu-law), RF64, W64 and AIFF; writes WAV PCM 24-bit with clipping, as norns.
// Not supported (libsndfile reads them on norns): FLAC, OGG, CAF.
#pragma once
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include "third_party/dr_wav.h"

#define SF_SEEK_SET 0
#define SFM_READ 0x10
#define SFM_WRITE 0x20
#define SF_FORMAT_WAV 0x010000
#define SF_FORMAT_PCM_24 0x0003
#define SFC_SET_CLIPPING 0x10C0
#define SF_TRUE 1

class SndfileHandle {
    drwav wav_{};
    bool ok_ = false;
    std::vector<uint8_t> scratch_;
  public:
    explicit SndfileHandle(const std::string &path) { ok_ = drwav_init_file(&wav_, path.c_str(), nullptr); }
    SndfileHandle(const std::string &path, int /*mode*/, int /*format*/, int channels, int sr) {
        drwav_data_format f{};
        f.container = drwav_container_riff;
        f.format = DR_WAVE_FORMAT_PCM;
        f.channels = (drwav_uint32)channels;
        f.sampleRate = (drwav_uint32)sr;
        f.bitsPerSample = 24;
        ok_ = drwav_init_file_write(&wav_, path.c_str(), &f, nullptr);
    }
    ~SndfileHandle() { if (ok_) drwav_uninit(&wav_); }
    SndfileHandle(const SndfileHandle &) = delete;
    SndfileHandle &operator=(const SndfileHandle &) = delete;
    bool operator!() const { return !ok_; }
    explicit operator bool() const { return ok_; }
    int64_t frames() const { return ok_ ? (int64_t)wav_.totalPCMFrameCount : 0; }
    int channels() const { return ok_ ? (int)wav_.channels : 0; }
    int samplerate() const { return ok_ ? (int)wav_.sampleRate : 0; }
    int64_t seek(int64_t frame, int /*whence: SF_SEEK_SET*/) {
        return (ok_ && drwav_seek_to_pcm_frame(&wav_, (drwav_uint64)frame)) ? frame : -1;
    }
    int64_t readf(float *p, int64_t n) { return ok_ ? (int64_t)drwav_read_pcm_frames_f32(&wav_, (drwav_uint64)n, p) : 0; }
    int64_t read(float *p, int64_t samples) {
        if (!ok_ || wav_.channels == 0) return 0;
        return (int64_t)drwav_read_pcm_frames_f32(&wav_, (drwav_uint64)(samples / wav_.channels), p) * wav_.channels;
    }
    int64_t writef(const float *p, int64_t n) {   // float -> 24-bit PCM, clipped (libsndfile's SFC_SET_CLIPPING)
        if (!ok_) return 0;
        const size_t count = (size_t)n * wav_.channels;
        scratch_.resize(count * 3);
        for (size_t i = 0; i < count; i++) {
            float x = p[i];
            int32_t v = x >= 1.f ? 0x7FFFFF : x <= -1.f ? -0x800000 : (int32_t)lrintf(x * 8388608.f);
            if (v > 0x7FFFFF) v = 0x7FFFFF;
            scratch_[3 * i] = (uint8_t)(v & 0xff);
            scratch_[3 * i + 1] = (uint8_t)((v >> 8) & 0xff);
            scratch_[3 * i + 2] = (uint8_t)((v >> 16) & 0xff);
        }
        return (int64_t)drwav_write_pcm_frames(&wav_, (drwav_uint64)n, scratch_.data());
    }
    int command(int, void *, int) { return 0; }   // clipping is always on
};

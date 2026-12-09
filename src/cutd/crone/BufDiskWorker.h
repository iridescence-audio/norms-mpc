//
// Created by emb on 11/30/19.
//
/*
 * BufDiskWorker is an Audio Buffer Disk Interface static class.
 *
 * it requires users to _register_ buffers (returns numerical index for registered buf)
 * disk read/write work can be requested for registered buffers, executed in background thread
 *
 * TODO:
 *  - callback for request completion?
 *  - use condvar for signaling, instead of sleep+poll
 */

#ifndef CRONE_BUFMANAGER_H
#define CRONE_BUFMANAGER_H

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>

namespace crone {
// class for asynchronous management of mono audio buffers
class BufDiskWorker {
  public:
    typedef std::function<void(float secPerSample, float start, size_t count, float *samples)> RenderCallback;

  private:
    enum class JobType {
        Clear,
        ClearWithFade,
        Copy,
        ReadMono,
        ReadStereo,
        WriteMono,
        WriteStereo,
        Render,
    };
    struct Job {
        JobType type;
        size_t bufIdx[2];
        std::string path;
        float startSrc;
        float startDst;
        float dur;
        int chan;
        float fadeTime;
        float preserve;
        float mix;
        bool reverse;
        int samples;
        RenderCallback renderCallback;
    };
    struct BufDesc {
        float *data;
        size_t frames;
    };
    std::queue<Job> jobQ;
    std::mutex qMut;
    std::condition_variable qCv;
    std::unique_ptr<std::thread> worker;
    static constexpr size_t maxBufs = 16;
    std::array<BufDesc, maxBufs> bufs;
    int numBufs = 0;
    std::atomic<bool> shouldQuit{false};   // cutd: per instance, joinable worker
    std::atomic<int> pendingJobs{0};   // cutd
    static constexpr int sleepPeriodMs = 100;
    int sampleRate = 48000;
    static constexpr int ioBufFrames = 1024;

    int secToFrame(float seconds);
    float raisedCosFade(float unitphase);
    float mixFade(float x, float y, float a, float b);

    template <typename Step>
    void copyLoop(float *dst, const float *src,
                         size_t frDur, size_t frFadeTime,
                         float preserve, float x, float phi,
                         Step &&step);

    void requestJob(Job &job);

  public:
    // cutd: one worker per SoftcutClient (was a process-wide static class)
    BufDiskWorker() = default;
    ~BufDiskWorker() { stop(); }
    void stop();
    // cutd: jobs requested and not yet finished (lets an offline renderer wait for file loads)
    int pending() const { return pendingJobs.load(); }
    // initialize with sample rate
    void init(int sr);

    // register a buffer to manage.
    // returns index to be used in work requests
    int registerBuffer(float *data, size_t frames);

    // clear a portion of a mono buffer
    void requestClear(size_t idx, float start = 0, float dur = -1);

    void requestClearWithFade(size_t idx, float start = 0, float dur = -1,
                                     float fadeTime = 0, float preserve = 0);

    void requestCopy(size_t srcIdx, size_t dstIdx,
                            float srcStart = 0, float dstStart = 0, float dur = -1,
                            float fadeTime = 0, float preserve = 0, bool reverse = false);

    // read mono soundfile to mono buffer
    void
    requestReadMono(size_t idx, std::string path, float startSrc = 0, float startDst = 0, float dur = -1,
                    int chanSrc = 0, float preserve = 0, float mix = 1);

    // read and de-interleave stereo soundfile to 2x mono buffers
    void
    requestReadStereo(size_t idx0, size_t idx1, std::string path, float startSrc = 0, float startDst = 0,
                      float dur = -1, float preserve = 0, float mix = 1);

    // write mono buf to mono soundfile
    void requestWriteMono(size_t idx, std::string path, float start = 0, float dur = -1);

    // write and interleave two mono buffers to one stereo file
    void requestWriteStereo(size_t idx0, size_t idx1, std::string path, float start = 0, float dur = -1);

    void requestRender(size_t idx, float start, float dur, int count, RenderCallback callback);

  private:
    void workLoop();

    void clearBuffer(BufDesc &buf, float start = 0, float dur = -1);

    void clearBufferWithFade(BufDesc &buf, float start = 0, float dur = -1, float fadeTime = 0, float preserve = 0);

    void copyBuffer(BufDesc &buf0, BufDesc &buf1,
                           float srcStart = 0, float dstStart = 0, float dur = -1,
                           float fadeTime = 0, float preserve = 0, bool reverse = false);

    void readBufferMono(const std::string &path, BufDesc &buf,
                               float startSrc = 0, float startDst = 0, float dur = -1, int chanSrc = 0,
                               float preserve = 0, float mix = 1) noexcept;

    void readBufferStereo(const std::string &path, BufDesc &buf0, BufDesc &buf1,
                                 float startSrc = 0, float startDst = 0, float dur = -1,
                                 float preserve = 0, float mix = 1) noexcept;

    void writeBufferMono(const std::string &path, BufDesc &buf,
                                float start = 0, float dur = -1) noexcept;

    void writeBufferStereo(const std::string &path, BufDesc &buf0, BufDesc &buf1,
                                  float start = 0, float dur = -1) noexcept;

    void render(BufDesc &buf, float start, float dur, size_t samples, RenderCallback callback);
};

} // namespace crone

#endif // CRONE_BUFMANAGER_H

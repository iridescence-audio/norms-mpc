// cutd replacement for crone/src/Client.h: the same template interface (stereo source/sink pairs, process,
// setSampleRate, handleCommand) without JACK. A frontend points source/sink at its buffers and calls render().
#ifndef CRONE_CLIENT_H
#define CRONE_CLIENT_H
#include <array>
#include <cstdint>
#include "Commands.h"
typedef uint32_t jack_nframes_t;
typedef float jack_default_audio_sample_t;
struct jack_client_t { uint32_t sr; };
inline uint32_t jack_get_sample_rate(jack_client_t *c) { return c ? c->sr : 48000; }

namespace crone {
template <int NumIns, int NumOuts>
class Client {
    typedef const float *Source[2];
    typedef float *Sink[2];
    jack_client_t self_{48000};
  protected:
    jack_client_t *client = &self_;
    std::array<Source, NumIns / 2> source{};
    std::array<Sink, NumOuts / 2> sink{};
    virtual void process(jack_nframes_t numFrames) = 0;
    virtual void setSampleRate(jack_nframes_t sr) = 0;
  public:
    explicit Client(const char *) {}
    virtual ~Client() = default;
    virtual void handleCommand(Commands::CommandPacket *p) = 0;
    void setup(uint32_t sr) { self_.sr = sr; this->setSampleRate(sr); }
    uint32_t sampleRate() const { return self_.sr; }
    // stereo pair 0 in -> stereo pair 0 out; in and out may alias (process() copies the input into its busses first)
    void render(const float *inL, const float *inR, float *outL, float *outR, uint32_t n) {
        source[0][0] = inL; source[0][1] = inR; sink[0][0] = outL; sink[0][1] = outR;
        this->process(n);
    }
};
}
#endif

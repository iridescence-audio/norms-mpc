//
// Created by ezra on 11/16/18.
//
// cutd: upstream's TestBuffers held 6 x 131072 floats (3 MB) inside every ReadWriteHead, i.e. 18.9 MB per 6-voice
// Softcut, and init() zeroed all of it on every voice reset. Nothing reads it (update() and print() are never
// called; it is a debugging aid), so it is an empty stub here: same interface, no memory, no work. Output is
// unaffected (src/cutd/test/run_equiv.sh: bit-identical with upstream).

#ifndef Softcut_TESTBUFFERS_H
#define Softcut_TESTBUFFERS_H

namespace softcut {
class TestBuffers {
public:
    typedef enum { Read, Write, Fade, State, Pre, Rec, numChannels } Channel;
    void init() {}
    void update(float, float, float, float, float, float) {}
    void print() {}
};
}

#endif //Softcut_TESTBUFFERS_H

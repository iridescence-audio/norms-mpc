// the hook built as a shared library, as it is inside a plugin
#include "alsa_hook.h"
#include <cstdio>
extern "C" int hook_install(char *what, int n) { std::string w; int r = alsahook::install(w); std::snprintf(what, n, "%s", w.c_str()); return r; }
extern "C" void hook_uninstall() { alsahook::uninstall(); }
extern "C" unsigned long hook_calls(int write) { auto &s = alsahook::stats(); return (unsigned long)(write ? s.write.calls.load() : s.read.calls.load()); }
extern "C" float hook_peak() { return alsahook::stats().read.peak.load(); }
extern "C" void hook_set_format() { auto &s = alsahook::stats(); s.readChannels = 2; s.readBytes = 4; s.writeChannels = 6; s.writeBytes = 4; }
extern "C" void hook_set_source(int src) { alsahook::stats().source.store(src); }
extern "C" int hook_source() { return alsahook::stats().source.load(); }
extern "C" unsigned hook_guard_trips() { return alsahook::stats().guardTrips.load(); }
extern "C" void hook_set_delay(int frames) { alsahook::stats().delayFrames.store(frames); }

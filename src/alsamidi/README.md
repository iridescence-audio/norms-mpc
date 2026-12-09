# alsamidi — norns MIDI devices through the ALSA sequencer

GPL-3.0-or-later. `libasound.so.2` is `dlopen`ed (already loaded in MPC's process on the Live II), so nothing is
linked or shipped. Raw MIDI ↔ sequencer events through alsa-lib's own `snd_midi_event` coder; only the address and
queue bytes of `snd_seq_event_t` are written directly (ALSA ABI offsets 3, 12–15).

Used by the norns plugin's **MIDI** switch (0.6.0): the client "norns" subscribes to every hardware input (DIN A/B,
USB devices; rescanned every 2 s) in addition to MPC's own subscriptions, and lists them to norns. Device 1 is
"MPC": MPC's MIDI engine connects itself to a new sequencer client in both directions (seen on the Live II,
2026-11-18), so a MIDI track routed to "norns" reaches the script, and a script sending to that device reaches
MPC's subscribers.

Tests on the Live II (MPC OS 3.10.1, from `/tmp`, nothing left behind):

| Test | Result |
|---|---|
| `test/seq_test` loopback between two own clients: note on/off, CC, pitch bend, clock, program change, sysex | 7/7 byte-exact (event layout right on armv7) |
| `seq_test subscribe`: connect to 20:2 and 20:3 | both added next to MPC's 129:0/129:1; gone on close |
| plugin (`vstbench`, MIDI on) | client "norns", subscribed to 20:2, 20:3; **MPC subscribed itself** (129:9 → norns:in, norns:out → 129:8) |
| plugin with an echo script, `seq_test probe` acting as MPC | notes in → script → echo out to subscribers: 3/3 |
| cost, Cranes, MIDI on | 9.19 % of one core all threads (8.8 % off) |

Not yet tested: a real keyboard on DIN or USB, a MIDI track whose output is set to "norns" in MPC's UI, hot-plug
of a USB device while running, and MPC's handling of what scripts send to it.

# Loopback

Internal resampling for the MPC Live II: an audio track can record the MPC's own output.

**Use.** Load Loopback as an insert on any track (it passes that track's audio through; Level scales it). Set
**Source** to the output pair you want to record: *Main 1/2* (everything you hear), *Out 3/4* or *Out 5/6* (route a
track's output there to record just that track). Every audio track recording **Input 1,2** now records that audio.
*physical* (default) gives Input 1,2 back to the real inputs; so does removing the plugin.

**Monitoring.** With *Main 1/2*, set the recording track's Monitor to Off, or it feeds back into itself. If the looped
signal sits at full scale for ~50 ms the feedback guard switches Source back to physical.

**Timing.** Recordings land one period (128 samples, 2.9 ms) after the beat, every time: the MPC uses the input it
reads after writing a period for the next period, and it shifts audio-track recordings by nothing (measured on a
Live II with a click at 120 BPM). Nudge the region 128 samples earlier if it has to be sample-exact.

**How.** The MPC app reads its inputs and writes its outputs with ALSA's `snd_pcm_readi` / `snd_pcm_writei`; the
plugin points the app's calls at wrappers (`src/loopback/alsa_hook`) that copy the chosen output pair into the next
input read. Nothing outside the MPC app's process changes. One hook per process: remove Loopback Probe first.
Two editions: `./build.sh` makes the public one (iridescence, uid IrLb, `README.public.md`); `EDITION=personal ./build.sh`
the owner's (manufacturer "monome", uid NrLb). Never load both: one hook per process.

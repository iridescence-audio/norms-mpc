# Loopback

Internal resampling for the MPC: an audio track can record the MPC's own output.

**Tested on:** MPC Live II, MPC OS 3.10.1. Other MPCs and OS versions are untested.

**How it works, up front:** the plugin redirects the MPC app's own audio calls (`snd_pcm_readi` / `snd_pcm_writei`)
inside the MPC app's process, to copy an output pair into the next input read. It needs no root, changes no files and
nothing outside the MPC app; removing the plugin, or Source = physical, gives the real inputs back. Only one such hook
per MPC app: don't load two Loopbacks, or Loopback next to another plugin that hooks the same calls.

## Use

Load Loopback as an insert on any track (it passes that track's audio through; **Level** scales it). Set **Source**
to the output pair to record: *Main 1/2* (everything you hear), *Out 3/4* or *Out 5/6* (route a track's output there
to record just that track). Every audio track recording **Input 1,2** now records that audio. *physical* (default)
gives Input 1,2 back to the real inputs.

**Monitoring.** With *Main 1/2*, set the recording track's Monitor to Off, or it feeds back into itself. If the looped
signal sits at full scale for about 50 ms, the feedback guard switches Source back to physical.

**Timing.** Recordings land one period (128 samples, 2.9 ms) after the beat, every time. Nudge the region 128
samples earlier if it has to be sample-exact.

## Install

From the OpenMPC catalogue, or copy the folder `iridescence - VST - Loopback` into `VST2 Plugins` on the MPC's
drive and restart the MPC app.

## Source and licence

GPL-3.0-or-later. Source and build instructions: https://github.com/@REPO@

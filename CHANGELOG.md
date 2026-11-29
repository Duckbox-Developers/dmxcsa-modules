# Changelog

## 2.0-preview3

- Much lower CPU load: CSA-ALT now takes a fraction of a core, on a HiSilicon
  box about a fifth of before. On DreamOne/DreamTwo the work runs on the fast
  cores.
- PiP and QuadPiP (mosaic): all windows start reliably, also with several
  CSA-ALT channels from different tuners, a window that does not start no
  longer leaves the others black, and closing a window no longer crashes the
  receiver on Vu+.
- DreamOne/DreamTwo under DreamOS: the picture in picture window is no longer
  black on CSA-ALT channels.
- Recording a CSA-ALT channel while watching another no longer makes the sound
  stutter.
- Receivers that hand the stream over in blocks (several Broadcom models):
  smoother start and fewer sound dropouts, also with MPEG audio.
- Restarting enigma2 or switching between players no longer leaves a CSA-ALT
  channel without picture on Vu+.
- More receivers: HiSilicon models on both the old 4.4.35 and the new 4.4.176
  kernel, GTMedia GT/GTX Combo, kernels up to 7.x.

## 2.0-preview2

- Late control words cause fewer dropouts: the playback delay adapts at once and
  no longer jumps up after a short outage of the source.
- Picture in picture: CSA-ALT channels show a picture in the small window too,
  also when it comes from a second tuner.
- Vu+ receivers with Fast Channel Change: CSA-ALT channels show a picture again
  and no longer freeze after watching a recording.
- Vu+ receivers: far fewer sound dropouts in the first seconds after switching
  to a CSA-ALT channel.
- DreamOne/DreamTwo: no longer freeze under DreamOS when switching channels, and
  the sound comes back by itself after a short dropout.
- Receivers whose DVB devices are numbered differently, such as older Dreamboxes
  on kernel 3.2, play live TV again with the module installed.
- More receivers: newer kernels, DM900/DM920 without NEON, DreamOne/DreamTwo with
  the 4.9.113 kernel.

## 2.0 preview1

First public preview.

- in-kernel CSA-ALT descrambler with a software bitslice engine
- per-service shadow demux with a playback delay buffer, automatic or fixed
- control words, pids and algorithm taken from the CA ioctls (`extended_cw_api = 1`)
- live status at `/proc/dmxcsa` and a sysfs active-node attribute
- prebuilt modules plus opkg and Debian installers per receiver, with boot autoload

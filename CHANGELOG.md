# Changelog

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

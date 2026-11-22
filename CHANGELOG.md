# Changelog

## 2.0 preview1

First public preview.

- in-kernel CSA-ALT descrambler with a software bitslice engine
- per-service shadow demux with a playback delay buffer, automatic or fixed
- control words, pids and algorithm taken from the CA ioctls (`extended_cw_api = 1`)
- live status at `/proc/dmxcsa` and a sysfs active-node attribute
- prebuilt modules plus opkg and Debian installers per receiver, with boot autoload

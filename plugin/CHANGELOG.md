# Changelog

## 1.0.4

- The dmxcsa load next to the CPU is the share of the whole box in the
  last second, from the module's new "load" line, so the two can be
  compared; older modules still give their average over the channel.
- The dmxcsa load has a decimal comma like the other numbers.
- The bar of the last 30 seconds stands still while nothing is
  descrambled and goes on with the next CSA-ALT channel, without a grey
  block for the switch.
- The text of the status pill sits centered next to its dot.

## 1.0.3

- A line under the chain shows the reader and the ECM time from the
  softcam's `ecm.info`: green below 500 ms, yellow below 1500 ms, red above.
- The settings go to the module again when it was loaded anew while
  enigma2 runs; until now it then ran with its defaults, e.g. an automatic
  delay where a fixed one was set.
- A fixed delay shows "fixed" again.
- Channel names on Python 2 images (VTI) no longer lose characters.
- A port for Neutrino (Lua), with the same translations.

## 1.0.2

- The blue button opens the dmxcsa settings: on/off, CW delay
  compensation, decoder start delay and, where the image shows toasts, CW
  notifications. Images that keep these settings themselves keep doing so;
  on the others the plugin writes them to the module at every start.
- The monitor shows its version next to the author.

## 1.0.1

- Runs on Python 2.7 as well as 3, so on DreamOS and VTI too.
- The box line names box and image on images without BoxInfo as well.

## 1.0.0

- The live monitor of keggy6893's dmxcsa Updater as a plugin of its own:
  in the plugin and extensions menu, green shows `/proc/dmxcsa`, yellow the
  late and bad control words, with a 30-second history. No updater,
  services or OSCam changes.

# Changelog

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

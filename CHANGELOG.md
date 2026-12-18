# Changelog: LilyGo T5 S3 fork

Releases of this fork are tagged `vX.Y.Z-t5s3.N`: upstream CrossPoint X.Y.Z,
fork release N. The main T5 S3 features are listed in the
[README](README.md#this-fork-lilygo-t5-s3-47). Upstream changes are in the
upstream release notes.

## v2.1.0-t5s3.1 (unreleased)

Based on upstream CrossPoint 2.1.0.

### Removed

- The fork's own rendering features. Rendering, gray mode, glyph fallback, the
  touch UI, Home, Settings and the frontlight now come from upstream. Removed:
  "True Gray Rendering", "Quick B/W Preview", "Gray Text Darkness", "Text
  Weight (B/W)", 8-bit gray images, display calibration, the frontlight popup
  and the SD font glyph store.

### Changed

- The home key now uses upstream's home button gestures (tap, double tap, long
  press). The fork's "Short Home Button Click" setting is carried over to the
  tap action once.
- Old "Short Power Button Click" settings are converted to the new numbering
  once, keeping the chosen action. The setting is now called "Short BOOT
  Button Click", and its "Page Up" choice is now "Previous Page".
- An SD card reading font that lacks a character (for example Latin letters
  in a CJK-only font) now takes it from the built-in reader font of the
  nearest size. Upstream 2.1.0 showed nothing for such characters.
- USB Transfer: a card write or flush that fails now stops the transfer with
  an "SD card error" message, and the computer's "Eject" is refused while data
  is not safely on the card. Before, the error was only counted.
- USB Transfer ends when, after a computer has connected, the USB link is
  lost or suspended for 3 seconds (an unplugged cable looks like this), or
  when no computer connects within 5 minutes. Before, it could keep the
  reader awake until the battery ran out.
- Holding IO48 to shut down no longer also runs its short-click action.
- Battery History, the battery log, touch sleep and the touch status icon
  now only exist in T5 S3 builds.
- The firmware version shows the fork release (`2.1.0-t5s3.1`); development
  builds show the branch and commit.

### Build

- Host unit tests run with CMake presets (`pixi run test`), including a new test
  for the USB Transfer engine and one for the settings migration.
- USB mode switching for the TinyUSB builds moved to
  `scripts/t5s3_tinyusb.py`, so a clean build works with pioarduino 55.03.311.
- M5GFX 0.2.20 is pinned by its git commit; the PlatformIO registry no longer
  serves that version.
- New `pixi run setup` pins PlatformIO Core 6.1.19 inside the platform's own
  Python environment, as upstream CI does; newer cores break the build.

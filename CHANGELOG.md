# Changelog: LilyGo T5 S3 fork

Releases of this fork are tagged `vX.Y.Z-t5s3.N`: upstream CrossPoint X.Y.Z,
fork release N. The main T5 S3 features are listed in the
[README](README.md#this-fork-lilygo-t5-s3-47). Upstream changes are in the
upstream release notes.

## v2.1.0-t5s3.1 (unreleased)

Based on upstream CrossPoint 2.1.0.

### Added

- On the T5 S3, pages with JPEG or PNG images show in 16 gray levels with
  one refresh. Images are decoded once with upstream's decoders and saved
  next to the book cache (`.px8` files). A page with an image that is not
  decoded yet shows its text and an image frame first.
- While you read, the reader decodes the images of the next pages, including
  the first page of the next chapter. Turning to such a page needs no wait.
- Progressive JPEGs on T5 S3 image pages show in full detail. Upstream shows
  them from their 1/8-size preview, which the T5 S3 still uses for files it
  cannot decode in full (for example, CMYK JPEGs).
- Settings > Display > Text Weight (Thin, Regular, Bold) for black-and-white
  text, menus included, and Gray Text Darkness (Soft, Medium, Dark) for how
  dark text edges are on pages with images, on the T5 S3.
- On the T5 S3, lists, screen titles and the home screen's book text are one
  size larger: 14 pt for titles and rows, 12 pt for second lines (before 12
  and 10 pt). A `.cpfont` UI font now also needs a 14 pt file there (update
  older families in Manage Fonts); TTF and OTF fonts need nothing new.
- When the SD card font used for non-Latin UI text lacks a UI size, that
  text uses the family's next smaller size instead of replacement boxes.
- Developer tools: `scripts/devkit` (`pixi run devkit`) captures serial logs,
  screenshots (also the gray antialiasing pass), files from the card, page
  turn timings, a battery drain report and crash dumps. Files, gray
  screenshots and the battery report need the fork's serial test hooks.

### Removed

- The fork's own rendering features. Text rendering, gray mode for text pages,
  glyph fallback, the touch UI, Home, Settings and the frontlight now come
  from upstream. Removed: "True Gray Rendering", "Quick B/W Preview", display
  calibration, the frontlight popup and the SD font glyph store. Text pages use
  upstream's gray mode, which measured faster than the fork's single 16-level
  refresh.

### Changed

- The home key now uses upstream's home button gestures. On the T5 S3, a
  tap switches the frontlight, a long press goes Home, and a swipe up from
  the bottom edge opens the reader menu (the center tap turns pages). On
  update, the home key and reader menu gestures are reset once to this
  layout, replacing the fork's "Short Home Button Click" setting; change them
  again in Settings > Controls.
- CJK books that draw dashes with box-drawing lines ("──") show them as em
  dashes when the font lacks them, instead of "�".
- CJK lines with box-drawing dashes ("──") are laid out with the dashes'
  real width. Before, a closing bracket after them could be drawn over the
  next character.
- Word spaces no longer disappear in Latin text set in a CJK-only SD card
  font after a CJK book was opened.
- On the T5 S3, a large CJK page reads its glyph data from the card once
  instead of twice, so a book's first page shows about a third of a second
  sooner.
- On the T5 S3, the reader no longer gets stuck restarting after it freezes
  while idle on battery. An idle freeze left the wake-up settings of the
  button and touch pins active through the restart, so every start ended in
  a watchdog reset; only download mode could recover the device. The cause
  of the freeze is not known yet. Idle light sleep stays on: its wake-up code
  no longer takes over the touch interrupt, and it logs its wake-ups once a
  minute (SD card log) to help find the freeze. An 11-hour idle run on
  battery had no freeze and averaged about 4 mA.
- In UI text (book titles, status bar), Latin letters and
  digits that an SD card font lacks come from the built-in UI font.
- On the T5 S3, menus and popups no longer keep a highlighted row: a row
  flashes only while you touch it.
- USB Transfer starts again. After 2.1.0 it failed with "USB mass storage
  start failed", because it asked for the card after unmounting it. If it
  still cannot start, the reader takes the card back; before, leaving that
  screen could crash the reader.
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

# CrossPoint devkit

Host-side tools for debugging a reader over USB serial. Nothing here is built
into the firmware. One entry point:

```sh
python scripts/devkit/cpdev.py <command> ...
```

## Setup

Needs Python 3.9 or newer, `pyserial`, and `Pillow` for the image commands
(`shot`, `imgdiff`). Any of these work:

```sh
pixi run devkit <command> ...      # pixi task; uses a separate env, pixi.lock unchanged
pixi exec --spec pyserial --spec pillow python scripts/devkit/cpdev.py <command> ...
pip install pyserial pillow         # then run cpdev.py with your Python
```

The serial port is found automatically when only one is present
(`/dev/cu.usbmodem*` on macOS, `/dev/ttyACM*` on Linux). Otherwise pass
`--port`. Opening the port sets DTR (TinyUSB sends nothing without it) and
keeps RTS low, so it does not reset the reader.

## Sending commands

Many commands take steps written as `CMD@seconds`: send `CMD:<CMD>`, then wait
that many seconds (default 1) and collect the output. Example:
`"KEY NEXT@2" "KEY NEXT@2"`.

If a command with a known reply (`KEY`, `TAP`, `LIGHT`, `LS`, `CAT`, `BATTLOG`,
...) gets no answer, the tool prints "command not supported by this firmware"
instead of waiting forever. Commands without a reply (`HOME`, `SPINE`, ...)
are sent blind.

## Commands

| Command | Upstream firmware | Needs fork test hooks |
| --- | --- | --- |
| `log`, `bootwatch`, `turns` (file input), `imgdiff`, `coredump` | yes | no |
| `shot` | yes (`CMD:SCREENSHOT`) | `--gray`, and steps run before the shot |
| `send` | `SCREENSHOT` only | other commands |
| `ls`, `cat` | no | `LS`, `CAT` |
| `battery` (from the device) | no | `CAT` or `BATTLOG` |

The test hooks are compiled in with `-DCROSSPOINT_SERIAL_TEST_HOOKS` (see the
`cmd ==` chain in `src/main.cpp`). The `TURN` timing lines also need them.
On the T5S3 they are in `lilygo_t5s3` and `lilygo_t5s3_hwcdc`, not in the
release env. `LS`, `CAT`, `BATTLOG` and `OPEN` exist only on the T5S3, and
`shot --gray` needs a T5S3 build.

**log**: capture serial output with host timestamps. Keeps going when the
port disappears and comes back (reboot, crash). Stops after `--secs`, after
the last step, or on Ctrl-C.

```sh
cpdev.py log --out run.log --secs 120 "OPEN /books/test.epub@8" "KEY NEXT@3"
```

**send**: send steps and print what comes back.

```sh
cpdev.py send "BATTERY@1" "LS /@2"
```

**shot**: screenshot to PNG. The panel size comes from the byte count (T5S3
960x540, X4 800x480, X3 792x528, ...; see `framebuffer.py`). Landscape panels
are turned to portrait (`--rotate -90`) like `scripts/debugging_monitor.py`.
Use `--size WxH` and `--rotate` for other cases. A few lost bytes are padded
white with a warning.

```sh
cpdev.py shot after.png "KEY NEXT@3"
```

`shot --gray` asks for `CMD:SCREENSHOT GRAY` (fork test hook): the frame plus
the two gray planes of the last antialiasing pass. It writes an 8-bit PNG
(black 0, dark gray 85, light gray 170, white 255; change with
`--levels 0,85,170,255`), the frame alone as `OUT-bw.png`, the raw three
planes as `OUT.raw`, and prints how many pixels have each level. numpy makes
the decoding faster but is not needed.

```sh
cpdev.py shot --gray page.png
```

**imgdiff**: compare two screenshots. Prints the number of changed pixels and
their bounding box; the output image shows B faded with changes in red. Exit
code 1 when the images differ.

```sh
cpdev.py imgdiff before.png after.png diff.png
```

**ls / cat**: list a folder or fetch a file from the SD card. The `CAT` hook
prints `[CAT] begin <size>`, the raw file, then `[CAT] end`; exactly `<size>`
bytes are kept, so binary files work. With an older hook that has no begin
line, the text before `[CAT] end` is used and lines that look like log lines
are dropped (`--keep-logs` keeps them).

```sh
cpdev.py ls /.crosspoint
cpdev.py cat /crash_report.txt --out crash_report.txt
```

**turns**: page-turn timing from saved logs: count and min/median/max of
`total` and `bw_shown`, first turn after each boot shown separately, plus
`[ERS] Page render` fields such as `prewarm` (debug log level only).

```sh
cpdev.py turns run.log
```

**battery**: drain summary of `/.crosspoint/battery.csv`. Reads the file with
`CAT` and adds the not-yet-saved RAM rows from `BATTLOG` (falls back to
`BATTLOG` alone). Or read local files with `--csv`. Shows each boot (rows,
on-battery rows, % start to end, %/h and mAh/h), then on-battery current
grouped by light sleep, front light, idle and touch sleep flags.

```sh
cpdev.py battery --save battery.csv
cpdev.py battery --csv battery.csv
```

**coredump**: read and decode the ESP-IDF core dump. Puts a T5S3 into the ROM
flasher (1200-baud touch, then waits for the new port), reads the coredump
partition with esptool, resets back to the app (`--after hard_reset`, the
reset `scripts/t5s3_flash.sh` uses), and decodes with
`esp_coredump` and gdb. Prints the crashed task, exception cause and
backtraces; the full report is saved next to the `.bin` as `.txt`. Use the ELF
of the exact build that crashed. The partition offset comes from the
partition CSV of the ELF's env in `platformio*.ini` (or `--offset/--size`).
Tools default to PlatformIO's (`~/.platformio`); see `--python`, `--gdb`,
`--chip`.

```sh
cpdev.py coredump --elf .pio/build/lilygo_t5s3/firmware.elf
cpdev.py coredump --elf .pio/build/lilygo_t5s3/firmware.elf --core coredump.bin   # decode again offline
```

**bootwatch**: print every port appearing and disappearing with timestamps,
and any bytes read. Ends with the mean gap between appearances: a steady gap
(e.g. every ~2 s) means a boot loop.

```sh
cpdev.py bootwatch --secs 30
```

## Debugging recipes

**Before/after layout check.** Open the same page, take a shot, change the
code or setting, flash, open the page again, take a second shot, compare:

```sh
cpdev.py shot before.png "OPEN /books/test.epub@8"
# change, build, flash
cpdev.py shot after.png "OPEN /books/test.epub@8"
cpdev.py imgdiff before.png after.png diff.png   # count + bounding box of changes
```

**Antialiasing check.** Show a page with a gray pass, then look at the gray
PNG next to `-bw.png`, and at the histogram: no `dark`/`light` pixels means
the gray pass did not run or was not captured; compare the counts before and
after a font or contrast change.

```sh
cpdev.py shot --gray aa.png "KEY NEXT@4"
```

**Battery drain report.** Use the reader on battery for a while, then plug it
in and run `cpdev.py battery --save battery.csv`. Compare the mean mA of the
mode groups (for example light sleep on vs off while idle) and the mAh/h per
boot. Keep the saved CSV to compare later builds with `--csv`.

**Coredump after a freeze or crash.** If the reader still boots, run
`cpdev.py coredump --elf .pio/build/<env>/firmware.elf` with the ELF of the
running build. If it is stuck or loops, follow the recovery recipe below. A
hang without a panic leaves no core dump unless a watchdog fired: then use
`cpdev.py log --out freeze.log` to catch the last lines before it stops.

## Recovery recipe (boot loop or no serial port)

1. Unplug USB. Hold **BOOT**, plug USB in, release BOOT. The chip is now in
   the ROM flasher, on a different port than the app.
2. Read the crash: `cpdev.py coredump --no-touch --elf .pio/build/<env>/firmware.elf`.
   This resets back to the app. If no port comes back, replug USB.
3. If the app still loops, enter the ROM flasher again (step 1) and flash a
   good build (`pixi run flash`).
4. If the chip stays in the ROM flasher, unplug USB and press the power
   button, or power-cycle. (`--after watchdog_reset` also leaves it, but on a
   T5S3 the app's USB port then stayed down until a replug.)

## Tests

```sh
python scripts/devkit/test_devkit.py
```

Offline, with synthetic data only. The image test is skipped without Pillow.

#!/usr/bin/env bash
# Flash a T5S3 build. Usage: scripts/t5s3_flash.sh [env]   (default lilygo_t5s3)
#
# The main build runs the USB port in TinyUSB (OTG) mode, which esptool cannot
# reset into the ROM flasher on its own. Opening the reader's serial port at
# 1200 baud makes the firmware reboot into the flasher, which then shows up as
# a different port (the chip's built-in USB serial/JTAG, e.g. usbmodem2101).
# If the chip is already in the flasher, or runs the old serial/JTAG build,
# this just flashes.
set -euo pipefail
ENV="${1:-lilygo_t5s3}"
cd "$(dirname "$0")/.."
PIO="$(command -v pio || echo "$HOME/.platformio/penv/bin/pio")"

"$PIO" run -e "$ENV"

list_ports() { ls /dev/cu.usbmodem* 2>/dev/null || true; }
before="$(list_ports)"
count="$(printf '%s\n' "$before" | grep -c usbmodem || true)"

if [ "$count" = "1" ]; then
  port="$before"
  # Try the 1200-baud reset; a port that is already the ROM flasher ignores it.
  python3 - "$port" <<'EOF' || true
import sys, time
try:
    import serial
except ImportError:
    sys.exit(0)
try:
    s = serial.Serial(sys.argv[1], 1200)
    s.dtr = False
    time.sleep(0.3)
    s.close()
except Exception:
    pass
EOF
  # Wait for the flasher port (it differs from the app port) to appear.
  for _ in $(seq 1 20); do
    sleep 0.5
    now="$(list_ports)"
    newport="$(comm -13 <(printf '%s\n' "$before" | sort) <(printf '%s\n' "$now" | sort) | head -1)"
    if [ -n "$newport" ]; then port="$newport"; break; fi
  done
  # The app port vanished and the same name came back (already in flasher, or
  # serial/JTAG build): use whatever is there now.
  [ -e "$port" ] || port="$(list_ports | head -1)"
elif [ "$count" = "0" ]; then
  echo "No /dev/cu.usbmodem* port. Hold BOOT while plugging in the reader, then retry." >&2
  exit 1
else
  port="$(printf '%s\n' "$before" | head -1)"
fi

echo "Flashing $ENV via $port"
# The ROM flasher port sometimes is not ready on the first try: retry once.
if ! "$PIO" run -e "$ENV" -t upload --upload-port "$port"; then
  echo "Upload failed, retrying in 3 s..."
  sleep 3
  [ -e "$port" ] || port="$(list_ports | head -1)"
  "$PIO" run -e "$ENV" -t upload --upload-port "$port"
fi

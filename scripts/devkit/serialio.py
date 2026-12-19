"""Serial helpers shared by the devkit commands.

Conventions follow scripts/debugging_monitor.py: 115200 baud, RTS low (DTR on, see open_port),
commands sent as "CMD:<name>\\n".
"""

from __future__ import annotations

import glob
import platform
import sys
import time
from collections.abc import Callable, Iterable
from dataclasses import dataclass
from datetime import datetime

DEFAULT_BAUD = 115200
ESPRESSIF_VID = 0x303A

# Reply markers for commands whose answer can be recognized. A command not in
# this table is sent "blind": we only wait its delay and print what arrives.
REPLY_MARKERS: dict[str, tuple[bytes, ...]] = {
    "SCREENSHOT": (b"SCREENSHOT_START:", b"GRAYSHOT_START:", b"[SHOT] "),
    "KEY": (b"KEY_OK", b"KEY_ERR"),
    "TAP": (b"TAP_OK", b"TAP_ERR"),
    "LIGHT": (b"LIGHT_OK", b"LIGHT_ERR"),
    "LS": (b"[LS] ",),
    "CAT": (b"[CAT] end",),
    "RM": (b"[TEST] rm ",),
    "OPEN": (b"[TEST] Open ",),
    "BATTLOG": (b"[BATLOG] ",),
    "BATTERY": (b"[BATT] ",),
    "GRAY8": (b"[GRAY8] ",),
}

NOT_SUPPORTED = "no reply: command not supported by this firmware (needs CROSSPOINT_SERIAL_TEST_HOOKS?)"


def require_serial():
    """Import pyserial or exit with an install hint."""
    try:
        import serial  # pylint: disable=import-outside-toplevel

        return serial
    except ImportError:
        sys.exit(
            "pyserial is not installed. Run: pip install pyserial\n"
            "  or: pixi exec --spec pyserial --spec pillow python scripts/devkit/cpdev.py ..."
        )


def now_stamp() -> str:
    return datetime.now().strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]


@dataclass
class CmdStep:
    """One "cmd@delay" argument: send `cmd`, then wait `delay` seconds."""

    cmd: str
    delay: float


def parse_steps(args: Iterable[str], default_delay: float = 1.0) -> list[CmdStep]:
    """Parse "KEY NEXT@2" style arguments. A missing "@delay" uses default_delay."""
    steps = []
    for arg in args:
        cmd, sep, delay = arg.rpartition("@")
        if not sep:
            cmd, delay = arg, ""
        try:
            secs = float(delay) if delay else default_delay
        except ValueError:
            # "@" was part of the command itself.
            cmd, secs = arg, default_delay
        cmd = cmd.strip()
        if cmd.upper().startswith("CMD:"):
            cmd = cmd[4:]
        if cmd:
            steps.append(CmdStep(cmd, secs))
    return steps


def command_name(cmd: str) -> str:
    return cmd.split(" ", 1)[0].split(":", 1)[0].upper()


def list_ports() -> list[str]:
    """Candidate device ports, sorted. Same rules as debugging_monitor.py, but
    macOS uses /dev/cu.* (opening /dev/tty.* can block)."""
    system = platform.system()
    if system == "Darwin":
        return sorted(glob.glob("/dev/cu.usbmodem*"))
    if system == "Linux":
        return sorted(glob.glob("/dev/ttyACM*") + glob.glob("/dev/ttyUSB*"))
    require_serial()
    from serial.tools import list_ports as lp  # pylint: disable=import-outside-toplevel

    out = []
    for p in lp.comports():
        if p.vid == ESPRESSIF_VID or any(s in (p.description or "") for s in ("CP210x", "CH340", "USB Serial")):
            out.append(p.device)
    return sorted(out)


def port_info(port: str) -> str:
    """'VID:PID description' for a port, or '' if unknown."""
    try:
        from serial.tools import list_ports as lp  # pylint: disable=import-outside-toplevel
    except ImportError:
        return ""
    for p in lp.comports():
        if p.device == port or p.device.replace("/dev/tty.", "/dev/cu.") == port:
            vidpid = f"{p.vid:04X}:{p.pid:04X}" if p.vid is not None else "?"
            return f"{vidpid} {p.description or ''}".strip()
    return ""


def pick_port(port: str | None, wait: float = 0.0) -> str:
    """Return `port`, or the single detected port. Waits up to `wait` seconds
    for one to appear. Exits with a message when it cannot choose."""
    if port:
        return port
    deadline = time.monotonic() + wait
    while True:
        ports = list_ports()
        if len(ports) == 1:
            return ports[0]
        if len(ports) > 1:
            sys.exit("Several serial ports found, pass --port:\n  " + "\n  ".join(ports))
        if time.monotonic() >= deadline:
            sys.exit("No serial port found. Is the reader plugged in and awake?")
        time.sleep(0.2)


def open_port(port: str, baud: int = DEFAULT_BAUD, timeout: float = 0.1):
    """Open with DTR on and RTS off.

    TinyUSB CDC ports (T5S3 app) send nothing until DTR says a terminal is
    attached. On a USB-Serial/JTAG port (C3) RTS drives the reset, so DTR
    alone does not reset the chip.
    """
    serial = require_serial()
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = timeout
    ser.dtr = True
    ser.rts = False
    ser.open()
    return ser


def send(ser, cmd: str) -> None:
    ser.write(f"CMD:{cmd}\n".encode())
    ser.flush()


def read_for(ser, secs: float, until: Callable[[bytes], bool] | None = None) -> bytes:
    """Read for `secs` seconds, or until `until(buffer)` is true."""
    buf = bytearray()
    deadline = time.monotonic() + secs
    while time.monotonic() < deadline:
        buf += ser.read(max(1, ser.in_waiting or 1))
        if until and until(bytes(buf)):
            break
    return bytes(buf)


def run_step(ser, step: CmdStep) -> tuple[bytes, bool | None]:
    """Send one step and collect output for its delay.

    Returns (output, replied): replied is None for commands without a known
    reply marker, else whether a marker was seen. A known reply ends the wait
    early only for commands that finish with a fixed marker (CAT)."""
    markers = REPLY_MARKERS.get(command_name(step.cmd))
    send(ser, step.cmd)
    ends_early = command_name(step.cmd) == "CAT"
    data = read_for(
        ser,
        step.delay,
        (lambda b: any(m in b for m in markers)) if (markers and ends_early) else None,
    )
    if markers is None:
        return data, None
    return data, any(m in data for m in markers)


def touch_1200(port: str) -> None:
    """Open at 1200 baud and close: the T5S3 TinyUSB build reboots into the
    ROM flasher (see scripts/t5s3_flash.sh). A ROM port ignores it."""
    serial = require_serial()
    try:
        s = serial.Serial(port, 1200)
        s.dtr = False
        time.sleep(0.3)
        s.close()
    except (serial.SerialException, OSError):
        pass


def wait_new_port(before: list[str], old: str, secs: float = 10.0) -> str | None:
    """After a reset: wait for a port not in `before`, or for `old` to vanish
    and come back. Returns the port, or None on timeout."""
    deadline = time.monotonic() + secs
    vanished = False
    while time.monotonic() < deadline:
        time.sleep(0.25)
        now = list_ports()
        fresh = [p for p in now if p not in before]
        if fresh:
            return fresh[0]
        if old not in now:
            vanished = True
        elif vanished:
            return old
    return None

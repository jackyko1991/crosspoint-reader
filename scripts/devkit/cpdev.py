#!/usr/bin/env python3
"""CrossPoint device debug toolkit. Run with -h, or see scripts/devkit/README.md."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

# pylint: disable=wrong-import-position
import battery
import coredump
import framebuffer
import logparse
import serialio as sio

REPO = Path(__file__).resolve().parents[2]
LOG_PREFIX_RE = re.compile(rb"^\[\d+\] \[(ERR|WRN|INF|DBG)\] \[[^\]]+\] ")


def emit(text: str, out) -> None:
    print(text, flush=True)
    if out:
        out.write(text + "\n")
        out.flush()


def decode(data: bytes) -> str:
    return data.decode("utf-8", errors="replace")


def connect(args, wait: float = 3.0):
    port = sio.pick_port(args.port, wait=wait)
    return sio.open_port(port, args.baud)


def run_steps(ser, steps: list[sio.CmdStep]) -> bool:
    """Run steps, print their output. Returns False if a command got no reply."""
    ok = True
    for step in steps:
        data, replied = sio.run_step(ser, step)
        print(f">>> CMD:{step.cmd}")
        if data:
            print(decode(data).rstrip("\n"))
        if replied is False:
            print(f"!!! {step.cmd}: {sio.NOT_SUPPORTED}")
            ok = False
    return ok


# --- log ---------------------------------------------------------------------


def cmd_log(args) -> int:
    steps = sio.parse_steps(args.steps)
    serial = sio.require_serial()
    out = open(args.out, "a", encoding="utf-8") if args.out else None  # pylint: disable=consider-using-with
    deadline = time.monotonic() + args.secs if args.secs else None
    if deadline is None and steps:
        deadline = time.monotonic() + sum(s.delay for s in steps) + 1.0
    next_at = 0.0
    last_port = args.port

    def done() -> bool:
        return deadline is not None and time.monotonic() >= deadline

    try:
        while not done():
            ports = sio.list_ports()
            port = args.port if args.port in ports else (last_port if last_port in ports else None)
            if not port and not args.port and len(ports) == 1:
                port = ports[0]
            if not port:
                if not args.port and len(ports) > 1 and not last_port:
                    sys.exit("Several serial ports found, pass --port:\n  " + "\n  ".join(ports))
                time.sleep(0.2)
                continue
            try:
                ser = sio.open_port(port, args.baud)
            except (serial.SerialException, OSError):
                time.sleep(0.3)
                continue
            last_port = port
            emit(f"{sio.now_stamp()} --- connected {port} {sio.port_info(port)}", out)
            buf = b""
            try:
                while not done():
                    if steps and time.monotonic() >= next_at:
                        step = steps.pop(0)
                        sio.send(ser, step.cmd)
                        emit(f"{sio.now_stamp()} >>> CMD:{step.cmd}", out)
                        next_at = time.monotonic() + step.delay
                    buf += ser.read(max(1, ser.in_waiting))
                    *lines, buf = buf.split(b"\n")
                    if len(buf) > 4096:
                        lines, buf = lines + [buf], b""
                    for line in lines:
                        emit(f"{sio.now_stamp()} {decode(line).rstrip()}", out)
            except (serial.SerialException, OSError):
                if buf:
                    emit(f"{sio.now_stamp()} {decode(buf).rstrip()}", out)
                emit(f"{sio.now_stamp()} --- disconnected {port}", out)
            finally:
                try:
                    ser.close()
                except (serial.SerialException, OSError):
                    pass
    except KeyboardInterrupt:
        pass
    finally:
        if out:
            out.close()
    return 0


# --- send / shot ---------------------------------------------------------------


def cmd_send(args) -> int:
    with connect(args) as ser:
        return 0 if run_steps(ser, sio.parse_steps(args.steps)) else 2


class NoGrayPlanes(Exception):
    """The firmware has no gray pass captured yet."""


def take_screenshot(ser, timeout: float, gray: bool = False) -> framebuffer.Capture | None:
    """None if no START reply arrives (no SCREENSHOT GRAY hook, for gray)."""
    start_marker = framebuffer.GRAY_START if gray else framebuffer.START
    sio.send(ser, "SCREENSHOT GRAY" if gray else "SCREENSHOT")
    buf = bytearray()
    deadline = time.monotonic() + timeout
    start_deadline = time.monotonic() + min(timeout, 3.0)
    while time.monotonic() < deadline:
        buf += ser.read(max(1, ser.in_waiting))
        if framebuffer.capture_done(bytes(buf), gray):
            break
        if gray and framebuffer.GRAY_MISSING in buf:
            raise NoGrayPlanes
        if time.monotonic() > start_deadline and not framebuffer.find_start(bytes(buf), start_marker):
            return None
    return framebuffer.parse_capture(bytes(buf), pad=0 if gray else 0xFF, gray=gray)


def cmd_shot(args) -> int:
    levels = framebuffer.parse_levels(args.levels)
    with connect(args) as ser:
        run_steps(ser, sio.parse_steps(args.steps))
        try:
            cap = take_screenshot(ser, args.timeout, args.gray)
        except NoGrayPlanes:
            print("The device has no gray planes yet: show a page with a gray (antialiasing) pass first.")
            return 2
    if cap is None:
        name = "GRAYSHOT_START (SCREENSHOT GRAY needs the fork test hook)" if args.gray else "SCREENSHOT_START"
        print(f"No {name} reply from the device.", file=sys.stderr)
        return 2
    raw = args.raw or (str(Path(args.out).with_suffix(".raw")) if args.gray else None)
    if raw:
        Path(raw).write_bytes(cap.data)
    if cap.missing or not cap.complete:
        print(
            f"warning: got {cap.received} of {cap.expected} bytes"
            f"{'' if cap.complete else ', no END marker'}; missing bytes padded",
            file=sys.stderr,
        )
    plane = cap.expected // 3 if args.gray else cap.expected
    width, height = framebuffer.parse_size(args.size) if args.size else framebuffer.size_for_bytes(plane)
    if width // 8 * height != plane:
        print(f"error: {width}x{height} needs {width // 8 * height} bytes a plane, got {plane}", file=sys.stderr)
        return 1
    rotate = args.rotate if args.rotate is not None else framebuffer.default_rotation(width, height)
    if not args.gray:
        framebuffer.to_image(cap.data, width, height, rotate).save(args.out)
        print(f"saved {args.out} ({width}x{height} panel, rotate {rotate})")
        return 0
    cats = framebuffer.gray_categories(cap.data)
    framebuffer.gray_image(cats, width, height, rotate, levels).save(args.out)
    bw_path = Path(args.out).with_name(Path(args.out).stem + "-bw.png")
    framebuffer.to_image(cap.data[:plane], width, height, rotate).save(bw_path)
    print(f"saved {args.out}, {bw_path} and {raw} ({width}x{height} panel, rotate {rotate})")
    print(format_histogram(framebuffer.gray_histogram(cats)))
    return 0


def format_histogram(hist: dict[str, int]) -> str:
    total = sum(hist.values()) or 1
    return "\n".join(f"  {name:<6} {n:>8}  {100.0 * n / total:6.2f}%" for name, n in hist.items())


def cmd_imgdiff(args) -> int:
    d = framebuffer.diff_images(args.a, args.b, args.out)
    pct = 100.0 * d.count / d.total if d.total else 0
    print(f"{d.count} pixels differ ({pct:.3f}%)" + (f", bbox left,top,right,bottom = {d.bbox}" if d.bbox else ""))
    if args.out:
        print(f"saved {args.out}")
    return 1 if d.count else 0


# --- cat / ls ------------------------------------------------------------------


CAT_BEGIN_RE = re.compile(rb"\[CAT\] begin (\d+)\r?\n")
CAT_END = b"[CAT] end"


def cat_done(buf: bytes) -> bool:
    """With a begin line: all <size> bytes and the end marker after them.
    Without one: the end marker anywhere."""
    m = CAT_BEGIN_RE.search(buf)
    if m:
        return buf.find(CAT_END, m.end() + int(m.group(1))) >= 0
    return CAT_END in buf


def parse_cat(data: bytes, keep_logs: bool = False) -> bytes:
    """File bytes from a CAT reply.

    Current hook: "[CAT] begin <size>", exactly <size> raw bytes, "\n[CAT] end".
    Older hooks without a begin line: the text before "[CAT] end", minus
    lines that look like log lines (unless keep_logs)."""
    m = CAT_BEGIN_RE.search(data)
    if m:
        size = int(m.group(1))
        body = data[m.end() : m.end() + size]
        if len(body) < size:
            print(f"warning: got {len(body)} of {size} bytes", file=sys.stderr)
        return body
    body = data[: data.rfind(CAT_END)]
    lines = body.splitlines(keepends=True)
    starts = [i for i, line in enumerate(lines) if line.startswith(b"[CAT] ")]
    if starts:
        lines = lines[starts[-1] + 1 :]
    if not keep_logs:
        lines = [line for line in lines if not LOG_PREFIX_RE.match(line)]
    return b"".join(lines)


def fetch_cat(ser, path: str, timeout: float, keep_logs: bool = False) -> bytes | None:
    """File bytes from CMD:CAT, or None if the firmware has no CAT hook."""
    ser.reset_input_buffer()
    sio.send(ser, f"CAT {path}")
    # Give up early when nothing "[CAT]" arrives: no hook in this firmware.
    first_reply_by = time.monotonic() + min(timeout, 3.0)
    data = sio.read_for(
        ser, timeout, lambda b: cat_done(b) or (b"[CAT]" not in b and time.monotonic() > first_reply_by)
    )
    if CAT_END not in data:
        return None
    return parse_cat(data, keep_logs)


def cmd_cat(args) -> int:
    with connect(args) as ser:
        data = fetch_cat(ser, args.path, args.timeout, args.keep_logs)
    if data is None:
        print(f"CAT: {sio.NOT_SUPPORTED}", file=sys.stderr)
        return 2
    if args.out:
        Path(args.out).write_bytes(data)
        print(f"saved {args.out} ({len(data)} bytes)")
    else:
        sys.stdout.buffer.write(data)
    return 0


def cmd_ls(args) -> int:
    with connect(args) as ser:
        data, replied = sio.run_step(ser, sio.CmdStep(f"LS {args.dir}", args.wait))
    if not replied:
        print(f"LS: {sio.NOT_SUPPORTED}", file=sys.stderr)
        return 2
    for line in decode(data).splitlines():
        if "[LS] " in line:
            print(line.split("[LS] ", 1)[1])
    return 0


# --- turns / battery -----------------------------------------------------------


def cmd_turns(args) -> int:
    log = logparse.TurnLog()
    for name in args.files:
        with open(name, encoding="utf-8", errors="replace") as f:
            logparse.parse_turns(f, log)
    print(logparse.format_turns(log))
    return 0


def cmd_battery(args) -> int:
    lines: list[str] = []
    if args.csv:
        for name in args.csv:
            with open(name, encoding="utf-8", errors="replace") as f:
                lines += f.read().splitlines()
    else:
        with connect(args) as ser:
            data = fetch_cat(ser, battery.CSV_PATH, args.timeout)
            if data is None:
                print("CAT not supported: using the RAM history only (CMD:BATTLOG).", file=sys.stderr)
            else:
                lines += decode(data).splitlines()
            ram, replied = sio.run_step(ser, sio.CmdStep("BATTLOG", 3.0))
            if replied:
                lines += decode(ram).splitlines()
            elif data is None:
                print(f"BATTLOG: {sio.NOT_SUPPORTED}", file=sys.stderr)
                return 2
    rows = battery.parse_rows(lines)
    if args.save:
        with open(args.save, "w", encoding="utf-8") as f:
            f.write(battery.HEADER + "\n")
            for r in rows:
                f.write(f"{r.boot},{r.uptime_s},{r.mv},{r.ma},{r.avg_ma},{r.remain_mah},{r.pct},{r.flags}\n")
    print(battery.summarize(rows))
    return 0


# --- coredump ------------------------------------------------------------------


def cmd_coredump(args) -> int:
    python = args.python or coredump.find_python()
    gdb = args.gdb or coredump.find_gdb(args.chip)
    if args.offset is not None and args.size is not None:
        offset, size = args.offset, args.size
    else:
        csv_path = (
            Path(args.partitions)
            if args.partitions
            else coredump.partition_csv_for(REPO, coredump.env_from_elf(args.elf))
        )
        offset, size = coredump.coredump_partition(csv_path)
        print(f"coredump partition: {hex(offset)} size {hex(size)} ({csv_path.name})")

    if args.core:
        core = args.core
    else:
        port = sio.pick_port(args.port, wait=2.0)
        if not args.no_touch:
            before = sio.list_ports()
            print(f"1200-baud touch on {port} to enter the ROM flasher...")
            sio.touch_1200(port)
            new = sio.wait_new_port(before, port, secs=10.0)
            if new:
                port = new
            else:
                print("No new port appeared; trying the same port (already in the flasher?).")
        print(f"reading flash via {port} {sio.port_info(port)}")
        core = args.out
        cmd = coredump.read_flash_cmd(python, args.chip, port, offset, size, core, args.before, args.after)
        if subprocess.run(cmd, check=False).returncode != 0:
            print(
                "esptool failed. Recovery: hold BOOT while plugging USB in, then retry with --no-touch.",
                file=sys.stderr,
            )
            return 1

    data = Path(core).read_bytes()
    if coredump.is_erased(data):
        print("No core dump stored (partition is erased).")
        return 0
    print(f"decoding {core} with {gdb}")
    res = subprocess.run(coredump.decode_cmd(python, gdb, core, args.elf), capture_output=True, text=True, check=False)
    report = res.stdout + res.stderr
    report_path = Path(core).with_suffix(".txt")
    report_path.write_text(report, encoding="utf-8")
    print(report if args.full else coredump.summarize_report(report))
    print(f"\nfull report: {report_path}")
    return 0 if res.returncode == 0 else 1


# --- bootwatch -----------------------------------------------------------------


def cmd_bootwatch(args) -> int:
    serial = sio.require_serial()
    t0 = time.monotonic()
    known: list[str] = []
    open_ports: dict[str, object] = {}
    appear_times: list[float] = []

    def stamp() -> str:
        return f"{sio.now_stamp()} +{time.monotonic() - t0:7.2f}s"

    print(f"{stamp()} watching serial ports (Ctrl-C to stop)")
    try:
        while not args.secs or time.monotonic() - t0 < args.secs:
            now = sio.list_ports()
            for p in now:
                if p not in known:
                    appear_times.append(time.monotonic())
                    print(f"{stamp()} + appeared {p} {sio.port_info(p)}")
            for p in known:
                if p not in now:
                    print(f"{stamp()} - gone     {p}")
                    ser = open_ports.pop(p, None)
                    if ser:
                        try:
                            ser.close()
                        except (serial.SerialException, OSError):
                            pass
            known = now
            for p in now:
                if args.no_read:
                    break
                if p not in open_ports:
                    try:
                        open_ports[p] = sio.open_port(p, args.baud, timeout=0)
                    except (serial.SerialException, OSError):
                        continue
                try:
                    data = open_ports[p].read(4096)
                except (serial.SerialException, OSError):
                    open_ports.pop(p, None)
                    continue
                for line in decode(data).splitlines():
                    if line.strip():
                        print(f"{stamp()}   {Path(p).name}: {line.rstrip()}")
            time.sleep(0.05)
    except KeyboardInterrupt:
        pass
    if len(appear_times) > 1:
        gaps = [b - a for a, b in zip(appear_times, appear_times[1:])]
        print(
            f"{len(appear_times)} port appearances, mean gap {sum(gaps) / len(gaps):.2f}s (a steady gap means a boot loop)"
        )
    else:
        print(f"{len(appear_times)} port appearance(s)")
    return 0


# --- CLI -----------------------------------------------------------------------


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="cpdev", description=__doc__)
    sub = p.add_subparsers(dest="command", required=True)

    def device(sp):
        sp.add_argument("--port", help="serial port (default: the only one found)")
        sp.add_argument("--baud", type=int, default=sio.DEFAULT_BAUD)
        return sp

    steps_help = 'commands to send first, each "CMD@seconds" (wait after sending), e.g. "KEY NEXT@2"'

    sp = device(sub.add_parser("log", help="capture serial output to a file, across resets"))
    sp.add_argument("--secs", type=float, help="stop after N seconds (default: Ctrl-C, or after the last command)")
    sp.add_argument("--out", help="append to this file")
    sp.add_argument("steps", nargs="*", help=steps_help)
    sp.set_defaults(func=cmd_log)

    sp = device(sub.add_parser("send", help="send commands and print the replies"))
    sp.add_argument("steps", nargs="+", help=steps_help)
    sp.set_defaults(func=cmd_send)

    sp = device(sub.add_parser("shot", help="screenshot to PNG"))
    sp.add_argument("out", help="output image (PNG)")
    sp.add_argument("--size", help="panel size WxH (default: from the byte count)")
    sp.add_argument("--rotate", type=int, choices=[0, 90, 180, 270, -90], help="default: -90 for landscape panels")
    sp.add_argument("--raw", help="also save the raw framebuffer bytes here (gray: default OUT.raw)")
    sp.add_argument(
        "--gray",
        action="store_true",
        help="frame plus gray planes (fork hook): 8-bit PNG, OUT-bw.png, OUT.raw and a level histogram",
    )
    sp.add_argument(
        "--levels",
        default=",".join(str(v) for v in framebuffer.LEVELS),
        help="gray PNG values for black,dark,light,white (default %(default)s)",
    )
    sp.add_argument("--timeout", type=float, default=15.0)
    sp.add_argument("steps", nargs="*", help=steps_help)
    sp.set_defaults(func=cmd_shot)

    sp = sub.add_parser("imgdiff", help="highlight differing pixels of two images")
    sp.add_argument("a")
    sp.add_argument("b")
    sp.add_argument("out", nargs="?", help="diff image: B faded, changed pixels red")
    sp.set_defaults(func=cmd_imgdiff)

    sp = device(sub.add_parser("cat", help="print a file from the SD card (needs the CAT test hook)"))
    sp.add_argument("path")
    sp.add_argument("--out")
    sp.add_argument("--timeout", type=float, default=30.0)
    sp.add_argument("--keep-logs", action="store_true", help="do not drop lines that look like log lines")
    sp.set_defaults(func=cmd_cat)

    sp = device(sub.add_parser("ls", help="list an SD card folder (needs the LS test hook)"))
    sp.add_argument("dir")
    sp.add_argument("--wait", type=float, default=2.0)
    sp.set_defaults(func=cmd_ls)

    sp = sub.add_parser("turns", help="page-turn and render timing summary from log files")
    sp.add_argument("files", nargs="+")
    sp.set_defaults(func=cmd_turns)

    sp = device(sub.add_parser("battery", help="battery drain summary from battery.csv"))
    sp.add_argument("--csv", nargs="+", help="local file(s) instead of reading the device")
    sp.add_argument("--save", help="write the merged rows to this CSV")
    sp.add_argument("--timeout", type=float, default=60.0)
    sp.set_defaults(func=cmd_battery)

    sp = device(sub.add_parser("coredump", help="read and decode the core dump (ESP32 ROM flasher)"))
    sp.add_argument(
        "--elf", required=True, help="firmware ELF of the build that crashed, e.g. .pio/build/<env>/firmware.elf"
    )
    sp.add_argument("--chip", default="esp32s3")
    sp.add_argument("--gdb", help="gdb path (default: from ~/.platformio/packages)")
    sp.add_argument("--python", help="Python with esptool and esp_coredump (default: PlatformIO's)")
    sp.add_argument("--partitions", help="partition CSV (default: from platformio*.ini for the ELF's env)")
    sp.add_argument("--offset", type=lambda s: int(s, 0))
    sp.add_argument("--size", type=lambda s: int(s, 0))
    sp.add_argument(
        "--out", default="coredump.bin", help="where to save the partition (report goes next to it as .txt)"
    )
    sp.add_argument("--core", help="decode this saved partition file instead of reading the device")
    sp.add_argument("--no-touch", action="store_true", help="the chip is already in the ROM flasher")
    sp.add_argument("--before", default="default_reset")
    sp.add_argument("--after", default="hard_reset", help="hard_reset (RTS), as the flash script uses; on a T5S3 watchdog_reset left the app USB port down until a replug")
    sp.add_argument("--full", action="store_true", help="print the whole report")
    sp.set_defaults(func=cmd_coredump)

    sp = sub.add_parser("bootwatch", help="log serial ports appearing/disappearing (boot loops)")
    sp.add_argument("--secs", type=float)
    sp.add_argument("--baud", type=int, default=sio.DEFAULT_BAUD)
    sp.add_argument("--no-read", action="store_true", help="do not open the ports, only watch them")
    sp.set_defaults(func=cmd_bootwatch)
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())

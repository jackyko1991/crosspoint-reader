"""Offline tests for the devkit (no device needed).

Run: python scripts/devkit/test_devkit.py
All fixtures are synthetic.
"""

from __future__ import annotations

import io
import sys
import tempfile
import time
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

# pylint: disable=wrong-import-position
import battery
import coredump
import cpdev
import framebuffer
import logparse
import serialio as sio

try:
    import PIL  # noqa: F401

    HAVE_PIL = True
except ImportError:
    HAVE_PIL = False


class FakeSerial:
    """Replays a scripted reply for each command written."""

    def __init__(self, replies: dict[str, bytes], chunk: int = 256):
        self.replies = replies
        self.pending = bytearray()
        self.chunk = chunk
        self.sent: list[str] = []

    @property
    def in_waiting(self) -> int:
        return min(len(self.pending), self.chunk)

    def write(self, data: bytes) -> None:
        cmd = data.decode().strip()[4:]
        self.sent.append(cmd)
        self.pending += self.replies.get(cmd, b"")

    def flush(self) -> None:
        pass

    def read(self, n: int = 1) -> bytes:
        out = bytes(self.pending[:n])
        del self.pending[:n]
        return out

    def reset_input_buffer(self) -> None:
        self.pending.clear()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False


def fake_framebuffer(n: int) -> bytes:
    return bytes((i * 7) & 0xFF for i in range(n))


def framed(data: bytes, declared: int | None = None) -> bytes:
    declared = len(data) if declared is None else declared
    return (
        b"[1200] [INF] [MEM] Free: 1000 bytes, Total: 2000 bytes, Min Free: 900 bytes, MaxAlloc: 800 bytes\n"
        b"[1210] [INF] [ACT] partial log li"
        + f"SCREENSHOT_START:{declared}\n".encode()
        + data
        + b"SCREENSHOT_END\n[1300] [INF] [GFX] after\n"
    )


class StepTests(unittest.TestCase):
    def test_parse_steps(self):
        steps = sio.parse_steps(["KEY NEXT@2", "CMD:HOME", "TAP 0.5 0.5@0.25", "WIFI:a@b:pw"])
        self.assertEqual(
            [(s.cmd, s.delay) for s in steps],
            [("KEY NEXT", 2.0), ("HOME", 1.0), ("TAP 0.5 0.5", 0.25), ("WIFI:a@b:pw", 1.0)],
        )

    def test_unsupported_command_reports_no_reply(self):
        ser = FakeSerial({})
        data, replied = sio.run_step(ser, sio.CmdStep("KEY NEXT", 0.05))
        self.assertEqual(data, b"")
        self.assertIs(replied, False)
        _, replied = sio.run_step(ser, sio.CmdStep("HOME", 0.01))
        self.assertIsNone(replied)  # no known reply: sent blind

    def test_key_reply(self):
        ser = FakeSerial({"KEY NEXT": b"KEY_OK\n"})
        _, replied = sio.run_step(ser, sio.CmdStep("KEY NEXT", 0.05))
        self.assertTrue(replied)


class ScreenshotTests(unittest.TestCase):
    def test_complete_capture_with_log_noise(self):
        fb = fake_framebuffer(64800)
        cap = framebuffer.parse_capture(framed(fb))
        self.assertTrue(cap.complete)
        self.assertEqual(cap.data, fb)
        self.assertEqual(cap.missing, 0)

    def test_missing_bytes_are_padded(self):
        fb = fake_framebuffer(48000)
        cap = framebuffer.parse_capture(framed(fb[:-3], declared=48000))
        self.assertTrue(cap.complete)
        self.assertEqual(cap.missing, 3)
        self.assertEqual(len(cap.data), 48000)
        self.assertEqual(cap.data[-3:], b"\xff\xff\xff")

    def test_incomplete_is_not_done(self):
        buf = framed(fake_framebuffer(1000))
        self.assertFalse(framebuffer.capture_done(buf[:500]))
        self.assertTrue(framebuffer.capture_done(buf))

    def test_sizes(self):
        self.assertEqual(framebuffer.size_for_bytes(64800), (960, 540))
        self.assertEqual(framebuffer.size_for_bytes(48000), (800, 480))
        self.assertEqual(framebuffer.default_rotation(960, 540), -90)
        with self.assertRaises(ValueError):
            framebuffer.size_for_bytes(12345)

    def test_take_screenshot_from_fake_port(self):
        fb = fake_framebuffer(64800)
        ser = FakeSerial({"SCREENSHOT": framed(fb)})
        cap = cpdev.take_screenshot(ser, timeout=5)
        self.assertEqual(cap.data, fb)

    def test_no_screenshot_reply(self):
        ser = FakeSerial({})
        with mock.patch.object(cpdev.time, "monotonic", side_effect=[0, 0] + [10] * 10):
            self.assertIsNone(cpdev.take_screenshot(ser, timeout=5))

    @unittest.skipUnless(HAVE_PIL, "Pillow not installed")
    def test_image_and_diff(self):
        from PIL import Image  # pylint: disable=import-outside-toplevel

        w, h = 960, 540
        white = bytes([0xFF]) * (w // 8 * h)
        black_corner = bytearray(white)
        black_corner[0] = 0x00  # 8 black pixels at native (0..7, 0)
        a = framebuffer.to_image(white, w, h, -90)
        b = framebuffer.to_image(bytes(black_corner), w, h, -90)
        self.assertEqual(a.size, (540, 960))
        # Native top-left ends up at the top-right after a clockwise turn.
        self.assertEqual(b.getpixel((539, 0)), 0)
        with tempfile.TemporaryDirectory() as d:
            pa, pb, po = (str(Path(d) / n) for n in ("a.png", "b.png", "d.png"))
            a.save(pa)
            b.save(pb)
            diff = framebuffer.diff_images(pa, pb, po)
            self.assertEqual(diff.count, 8)
            self.assertEqual(diff.bbox, (539, 0, 540, 8))
            self.assertEqual(Image.open(po).getpixel((539, 0)), (230, 0, 0))


class CatTests(unittest.TestCase):
    def test_cat_strips_log_lines(self):
        reply = (
            b"[5000] [INF] [MEM] Free: 1 bytes\n"
            + battery.HEADER.encode()
            + b"\n1,60,4000,-30,-31,1500,80,8\n[CAT] end\n"
        )
        ser = FakeSerial({"CAT /x.csv": reply})
        data = cpdev.fetch_cat(ser, "/x.csv", 1.0)
        self.assertEqual(data, battery.HEADER.encode() + b"\n1,60,4000,-30,-31,1500,80,8\n")

    def test_cat_old_marker_line(self):
        reply = b"noise\n[CAT] /x\nhello\n[CAT] end\n"
        data = cpdev.fetch_cat(FakeSerial({"CAT /x": reply}), "/x", 1.0)
        self.assertEqual(data, b"hello\n")

    def test_cat_begin_size_is_exact(self):
        # Content that would fool the line-based fallback: log-like lines,
        # an end marker, binary bytes and no final newline.
        content = b"[100] [INF] [X] kept\n[CAT] end\n\x00\xff\r\nlast"
        reply = b"[5] [INF] [MEM] before\n[CAT] begin " + str(len(content)).encode() + b"\n" + content
        reply += b"\n[CAT] end\n"
        ser = FakeSerial({"CAT /b.bin": reply}, chunk=7)
        self.assertEqual(cpdev.fetch_cat(ser, "/b.bin", 2.0), content)

    def test_cat_begin_waits_for_all_bytes(self):
        content = b"a[CAT] end b"
        head = b"[CAT] begin " + str(len(content)).encode() + b"\n"
        self.assertFalse(cpdev.cat_done(head + content[:6]))
        self.assertTrue(cpdev.cat_done(head + content + b"\n[CAT] end\n"))

    def test_cat_unsupported(self):
        t = time.monotonic()
        self.assertIsNone(cpdev.fetch_cat(FakeSerial({}), "/x", 0.05))
        self.assertLess(time.monotonic() - t, 1.0)

    def test_battery_via_cat_and_battlog(self):
        csv = (battery.HEADER + "\n1,60,4000,-30,-31,1500,80,8\n").encode()
        replies = {
            f"CAT {battery.CSV_PATH}": b"[CAT] begin " + str(len(csv)).encode() + b"\n" + csv + b"\n[CAT] end\n",
            "BATTLOG": b"[BATLOG] " + battery.HEADER.encode() + b"\n[BATLOG] 1,120,3990,-20,-21,1499,80,10\n",
        }
        out = io.StringIO()
        with mock.patch.object(cpdev, "connect", return_value=FakeSerial(replies)), redirect_stdout(out):
            self.assertEqual(cpdev.main(["battery", "--timeout", "1"]), 0)
        self.assertIn("80->80", out.getvalue())
        self.assertIn("lightsleep=on ", out.getvalue())


def gray_planes(w: int, h: int) -> tuple[bytes, list[int]]:
    """Three planes and the expected level index per pixel (native order).
    Row pattern per 4 pixels: black, white, frame black + MSB+LSB (dark),
    frame white + MSB only (light)."""
    n = w * h
    bw, lsb, msb = bytearray(n // 8), bytearray(n // 8), bytearray(n // 8)
    expect = []
    for i in range(n):
        kind = i % 4
        bit = 0x80 >> (i % 8)
        if kind in (1, 3):
            bw[i // 8] |= bit
        if kind in (2, 3):
            msb[i // 8] |= bit
        if kind == 2:
            lsb[i // 8] |= bit
        expect.append({0: 0, 1: 3, 2: 1, 3: 2}[kind])
    return bytes(bw + lsb + msb), expect


class GrayTests(unittest.TestCase):
    def test_categories_both_paths(self):
        data, expect = gray_planes(64, 4)
        size = len(data) // 3
        planes = (data[:size], data[size : 2 * size], data[2 * size :])
        self.assertEqual(list(framebuffer._gray_categories_python(*planes)), expect)
        try:
            self.assertEqual(list(framebuffer._gray_categories_numpy(*planes)), expect)
        except ImportError:
            pass
        hist = framebuffer.gray_histogram(framebuffer.gray_categories(data))
        self.assertEqual(hist, {"black": 64, "dark": 64, "light": 64, "white": 64})

    def test_gray_capture_with_noise_and_loss(self):
        data, _ = gray_planes(960, 540)
        buf = b"[1] [INF] [ACT] x\nGRAYSHOT_START:" + str(len(data)).encode() + b"\n" + data[:-5] + b"GRAYSHOT_END\n"
        cap = framebuffer.parse_capture(buf, pad=0, gray=True)
        self.assertTrue(cap.complete)
        self.assertEqual(cap.missing, 5)
        self.assertEqual(cap.data[:-5], data[:-5])
        self.assertEqual(cap.data[-5:], bytes(5))  # padding marks no gray
        self.assertTrue(framebuffer.capture_done(buf, gray=True))
        self.assertFalse(framebuffer.capture_done(buf, gray=False))

    def test_no_gray_planes(self):
        ser = FakeSerial({"SCREENSHOT GRAY": b"[9] [INF] [SHOT] no gray planes captured\n"})
        with self.assertRaises(cpdev.NoGrayPlanes):
            cpdev.take_screenshot(ser, 2.0, gray=True)

    def test_levels(self):
        self.assertEqual(framebuffer.parse_levels("0,64,192,255"), (0, 64, 192, 255))
        with self.assertRaises(ValueError):
            framebuffer.parse_levels("0,1,2")

    @unittest.skipUnless(HAVE_PIL, "Pillow not installed")
    def test_shot_gray_cli(self):
        from PIL import Image  # pylint: disable=import-outside-toplevel

        data, _ = gray_planes(960, 540)
        reply = b"GRAYSHOT_START:" + str(len(data)).encode() + b"\n" + data + b"GRAYSHOT_END\n"
        ser = FakeSerial({"SCREENSHOT GRAY": reply}, chunk=4096)
        with tempfile.TemporaryDirectory() as d:
            out_png = Path(d) / "g.png"
            out = io.StringIO()
            with mock.patch.object(cpdev, "connect", return_value=ser), redirect_stdout(out):
                rc = cpdev.main(["shot", "--gray", "--levels", "0,80,160,255", str(out_png)])
            self.assertEqual(rc, 0)
            self.assertEqual((Path(d) / "g.raw").read_bytes(), data)
            img = Image.open(out_png)
            self.assertEqual((img.mode, img.size), ("L", (540, 960)))
            # Native (x, 0) lands at rotated (539, x): pattern black, white, dark, light.
            self.assertEqual([img.getpixel((539, y)) for y in range(4)], [0, 255, 80, 160])
            bw = Image.open(Path(d) / "g-bw.png")
            self.assertEqual([bw.getpixel((539, y)) for y in range(4)], [0, 255, 0, 255])
            self.assertIn("dark", out.getvalue())
            self.assertIn("129600", out.getvalue())  # each level is a quarter of 518400


TURN_LOG = """\
2026-01-01 10:00:00.000 [100] [INF] [MAIN] boot
2026-01-01 10:00:01.000 [5000] [INF] [PT] TURN key_to_render=10 bw_shown=900 total=1500 images=0
2026-01-01 10:00:02.000 [6000] [DBG] [ERS] Page render (tiled): prewarm=40ms bw_render=100ms display=300ms total=600ms
2026-01-01 10:00:03.000 [7000] [INF] [PT] TURN key_to_render=5 bw_shown=300 total=500 images=0
2026-01-01 10:00:04.000 [8000] [INF] [PT] TURN key_to_render=6 bw_shown=400 total=700 images=2
[9000] [DBG] [ERS] Page render (tiled): prewarm=60ms bw_render=120ms display=310ms total=650ms
[200] [INF] [MAIN] boot again
[3000] [INF] [PT] TURN key_to_render=0 bw_shown=1000 total=2000 images=0
"""


class TurnTests(unittest.TestCase):
    def test_parse(self):
        log = logparse.parse_turns(TURN_LOG.splitlines())
        self.assertEqual([t.first for t in log.turns], [True, False, False, True])
        self.assertEqual([t.total for t in log.turns], [1500, 500, 700, 2000])
        self.assertEqual([r["prewarm"] for r in log.renders["tiled"]], [40, 60])
        text = logparse.format_turns(log)
        self.assertIn("first turn", text)
        self.assertIn("1500 / 1750 / 2000", text)  # first-turn totals
        self.assertIn("500 / 600 / 700", text)  # later-turn totals
        self.assertIn("prewarm        40 / 50 / 60", text)

    def test_cli(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "log.txt"
            p.write_text(TURN_LOG)
            out = io.StringIO()
            with redirect_stdout(out):
                self.assertEqual(cpdev.main(["turns", str(p)]), 0)
            self.assertIn("later turns", out.getvalue())


BATTERY_CSV = """\
boot,uptime_s,mV,mA,avg_mA,remain_mAh,pct,flags
111,60,4100,250,240,1500,90,1
111,120,4050,-40,-42,1499,90,10
111,180,4040,-20,-22,1498,89,42
111,240,4030,-60,-58,1497,88,8
some unrelated serial text 1,2
[BATLOG] 222,60,3900,-30,-30,1200,70,14
[BATLOG] 222,3660,3880,-30,-30,1170,68,14
[BATLOG] 222,3660,3880,-30,-30,1170,68,14
"""


class BatteryTests(unittest.TestCase):
    def test_parse_and_dedupe(self):
        rows = battery.parse_rows(BATTERY_CSV.splitlines())
        self.assertEqual(len(rows), 6)
        self.assertEqual(rows[1], battery.Row(111, 120, 4050, -40, -42, 1499, 90, 10))
        self.assertFalse(rows[0].on_battery)

    def test_summary(self):
        text = battery.summarize(battery.parse_rows(BATTERY_CSV.splitlines()))
        self.assertIn("90->88", text)
        self.assertIn("70->68", text)
        self.assertIn("2.00", text)  # boot 222: 2 % in one hour
        # flags 10 and 8 differ only by light sleep: separate groups.
        self.assertIn("lightsleep=on  light=off idle=on  touchsleep=off", text)
        self.assertIn("lightsleep=off light=off idle=on  touchsleep=off", text)
        self.assertIn("lightsleep=on  light=off idle=on  touchsleep=on ", text)

    def test_cli_local_csv(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "battery.csv"
            p.write_text(BATTERY_CSV)
            saved = Path(d) / "merged.csv"
            out = io.StringIO()
            with redirect_stdout(out):
                self.assertEqual(cpdev.main(["battery", "--csv", str(p), "--save", str(saved)]), 0)
            self.assertEqual(saved.read_text().splitlines()[0], battery.HEADER)
            self.assertEqual(len(saved.read_text().splitlines()), 7)


class CoredumpTests(unittest.TestCase):
    def test_partition_csv(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "parts.csv"
            p.write_text(
                "# Name, Type, SubType, Offset, Size\nnvs, data, nvs, 0x9000, 0x5000,\ncoredump, data, coredump,0xFF0000,0x10000,\n"
            )
            self.assertEqual(coredump.coredump_partition(p), (0xFF0000, 0x10000))

    def test_repo_env_lookup(self):
        repo = HERE.parents[1]
        if not (repo / "platformio.t5s3.ini").exists():
            self.skipTest("fork ini not present")
        self.assertEqual(coredump.env_from_elf(".pio/build/lilygo_t5s3/firmware.elf"), "lilygo_t5s3")
        self.assertEqual(coredump.partition_csv_for(repo, "lilygo_t5s3").name, "partitions.csv")
        self.assertEqual(coredump.partition_csv_for(repo, "picco").name, "partitions_picco.csv")

    def test_erased(self):
        self.assertTrue(coredump.is_erased(b"\xff" * 0x10000))
        self.assertFalse(coredump.is_erased(b"\x10\x00\x00\x00" + b"\xff" * 100))

    def test_cli_no_coredump(self):
        with tempfile.TemporaryDirectory() as d:
            core = Path(d) / "core.bin"
            core.write_bytes(b"\xff" * 4096)
            out = io.StringIO()
            with redirect_stdout(out):
                rc = cpdev.main(["coredump", "--elf", "x.elf", "--core", str(core), "--offset", "0", "--size", "4096"])
            self.assertEqual(rc, 0)
            self.assertIn("No core dump stored", out.getvalue())

    def test_esptool_spelling(self):
        with mock.patch.object(coredump, "esptool_major", return_value=5):
            cmd = coredump.read_flash_cmd(
                "py", "esp32s3", "/dev/x", 0xFF0000, 0x10000, "o.bin", "default_reset", "watchdog_reset"
            )
            self.assertIn("read-flash", cmd)
            self.assertIn("watchdog-reset", cmd)
        with mock.patch.object(coredump, "esptool_major", return_value=4):
            cmd = coredump.read_flash_cmd(
                "py", "esp32s3", "/dev/x", 0xFF0000, 0x10000, "o.bin", "default-reset", "watchdog-reset"
            )
            self.assertIn("read_flash", cmd)
            self.assertIn("watchdog_reset", cmd)

    def test_summary_keeps_frames(self):
        report = (
            "===== ESP32 CORE DUMP START =====\nCrashed task handle: 0x1, name: 'loopTask', backtrace: 0x4200\n"
            "exccause       0x1c (LoadProhibitedCause)\nexcvaddr       0x0\na0 0x1\n"
            "#0  0x42001234 in foo () at src/a.cpp:10\n"
        )
        s = coredump.summarize_report(report)
        self.assertIn("loopTask", s)
        self.assertIn("LoadProhibited", s)
        self.assertIn("#0", s)
        self.assertNotIn("a0 0x1", s)


if __name__ == "__main__":
    unittest.main()

"""Screenshot framing, panel sizes and image helpers.

The firmware answers CMD:SCREENSHOT with
    SCREENSHOT_START:<bytes>\\n<raw 1-bit framebuffer>SCREENSHOT_END\\n
The framebuffer is in panel-native orientation, MSB first, 1 = white.

CMD:SCREENSHOT GRAY (fork test hook) answers
    GRAYSHOT_START:<total>\n<frame><LSB plane><MSB plane>GRAYSHOT_END\n
with three equal 1-bit buffers of the same layout, or logs
"[SHOT] no gray planes captured".
"""

from __future__ import annotations

import sys
from dataclasses import dataclass

START = b"SCREENSHOT_START:"
END = b"SCREENSHOT_END"
GRAY_START = b"GRAYSHOT_START:"
GRAY_END = b"GRAYSHOT_END"
GRAY_MISSING = b"[SHOT] no gray planes captured"

# Gray level indexes, darkest first; LEVELS are their default 8-bit values.
LEVEL_NAMES = ("black", "dark", "light", "white")
LEVELS = (0, 85, 170, 255)

# Panel sizes (width x height, native) from the FreeInk SDK board profiles
# (freeink-sdk/libs/hardware/BoardConfig/include/BoardConfig.h).
# Buffer bytes = width / 8 * height.
PANELS: dict[int, tuple[int, int, str]] = {
    12480: (416, 240, "Murphy M3"),
    30000: (400, 600, "M5Stack Paper Color"),
    48000: (800, 480, "Xteink X4 and most 800x480 boards"),
    52272: (792, 528, "Xteink X3"),
    52992: (768, 552, "Eego A4"),
    64800: (960, 540, "LilyGo T5S3 / M5Paper"),
}


def parse_size(text: str) -> tuple[int, int]:
    w, _, h = text.lower().partition("x")
    return int(w), int(h)


def size_for_bytes(n: int) -> tuple[int, int]:
    if n in PANELS:
        return PANELS[n][:2]
    raise ValueError(f"unknown framebuffer size {n} bytes; pass --size WxH")


def default_rotation(width: int, height: int) -> int:
    """Landscape-native panels are shown in portrait, like debugging_monitor.py
    (ROTATE_270, i.e. 90 degrees clockwise)."""
    return -90 if width > height else 0


@dataclass
class Capture:
    data: bytes  # exactly `expected` bytes (padded or cut)
    expected: int
    received: int  # bytes actually found between START and END
    complete: bool  # END marker found

    @property
    def missing(self) -> int:
        return max(0, self.expected - self.received)


def find_start(buf: bytes, start: bytes = START) -> tuple[int, int] | None:
    """Return (data_offset, expected_bytes) once the START line is complete."""
    i = buf.find(start)
    if i < 0:
        return None
    nl = buf.find(b"\n", i)
    if nl < 0:
        return None
    try:
        expected = int(buf[i + len(start) : nl].strip())
    except ValueError:
        return None
    return nl + 1, expected


def find_end(buf: bytes, offset: int, expected: int, end: bytes = END) -> int:
    """Position of the END marker after the data, or -1. Search starts a bit
    before the expected end so lost bytes are tolerated, and the marker is
    unlikely to be matched inside the image data."""
    slack = min(expected, 8192)
    return buf.find(end, offset + max(0, expected - slack))


def parse_capture(buf: bytes, pad: int = 0xFF, gray: bool = False) -> Capture | None:
    """Extract a screenshot from raw serial bytes. Log text before START is
    ignored. Missing bytes are padded with `pad`, extra bytes cut. For gray
    captures pass pad=0 so padding in the MSB plane marks no gray."""
    start_marker, end_marker = (GRAY_START, GRAY_END) if gray else (START, END)
    start = find_start(buf, start_marker)
    if not start:
        return None
    offset, expected = start
    pos = find_end(buf, offset, expected, end_marker)
    complete = pos >= 0
    body = buf[offset:pos] if complete else buf[offset : offset + expected]
    received = len(body)
    data = body[:expected] + bytes([pad]) * max(0, expected - len(body))
    return Capture(data, expected, received, complete)


def capture_done(buf: bytes, gray: bool = False) -> bool:
    start_marker, end_marker = (GRAY_START, GRAY_END) if gray else (START, END)
    start = find_start(buf, start_marker)
    return bool(start) and find_end(buf, *start, end_marker) >= 0


def require_pillow():
    try:
        from PIL import Image  # pylint: disable=import-outside-toplevel

        return Image
    except ImportError:
        sys.exit(
            "Pillow is needed for image commands. Run: pip install pillow\n"
            "  or: pixi exec --spec pyserial --spec pillow python scripts/devkit/cpdev.py ..."
        )


def to_image(data: bytes, width: int, height: int, rotate: int):
    Image = require_pillow()
    return rotate_image(Image.frombytes("1", (width, height), data), rotate)


def rotate_image(img, rotate: int):
    Image = require_pillow()
    turns = {0: None, 90: Image.ROTATE_90, 180: Image.ROTATE_180, 270: Image.ROTATE_270, -90: Image.ROTATE_270}
    if rotate not in turns:
        raise ValueError("rotate must be 0, 90, 180, 270 or -90")
    return img.transpose(turns[rotate]) if turns[rotate] is not None else img


@dataclass
class Diff:
    count: int
    bbox: tuple[int, int, int, int] | None  # left, top, right (excl), bottom (excl)
    total: int


def diff_images(a_path: str, b_path: str, out_path: str | None) -> Diff:
    """Compare two images pixel by pixel. The output shows image B faded,
    with differing pixels in red."""
    Image = require_pillow()
    from PIL import ImageChops  # pylint: disable=import-outside-toplevel

    a = Image.open(a_path).convert("L")
    b = Image.open(b_path).convert("L")
    if a.size != b.size:
        raise ValueError(f"size differs: {a.size} vs {b.size}")
    mask = ImageChops.difference(a, b).point(lambda v: 255 if v else 0)
    count = mask.histogram()[255]
    bbox = mask.getbbox()
    if out_path:
        faded = b.point(lambda v: 160 + v * 95 // 255).convert("RGB")
        red = Image.new("RGB", a.size, (230, 0, 0))
        Image.composite(red, faded, mask).save(out_path)
    return Diff(count, bbox, a.size[0] * a.size[1])


def _gray_categories_numpy(bw: bytes, lsb: bytes, msb: bytes):
    import numpy as np  # pylint: disable=import-outside-toplevel

    b, lo, hi = (np.unpackbits(np.frombuffer(p, dtype=np.uint8)) for p in (bw, lsb, msb))
    cat = np.where(hi == 1, np.where(lo == 1, 1, 2), np.where(b == 1, 3, 0)).astype(np.uint8)
    return cat.tobytes()


def _gray_categories_python(bw: bytes, lsb: bytes, msb: bytes) -> bytes:
    # Fast path for bytes with no gray: a table from frame byte to 8 levels.
    bw_table = [bytes(3 if (v >> (7 - k)) & 1 else 0 for k in range(8)) for v in range(256)]
    out = bytearray()
    for b, lo, hi in zip(bw, lsb, msb):
        if not hi:
            out += bw_table[b]
            continue
        for k in range(7, -1, -1):
            if (hi >> k) & 1:
                out.append(1 if (lo >> k) & 1 else 2)
            else:
                out.append(3 if (b >> k) & 1 else 0)
    return bytes(out)


def gray_categories(data: bytes) -> bytes:
    """One byte per pixel, 0 black, 1 dark, 2 light, 3 white, from the three
    planes. A marked MSB bit overrides the frame: with LSB = dark, else light."""
    size = len(data) // 3
    planes = (data[:size], data[size : 2 * size], data[2 * size : 3 * size])
    try:
        return _gray_categories_numpy(*planes)
    except ImportError:
        return _gray_categories_python(*planes)


def gray_histogram(categories: bytes) -> dict[str, int]:
    return {name: categories.count(i) for i, name in enumerate(LEVEL_NAMES)}


def gray_image(categories: bytes, width: int, height: int, rotate: int, levels=LEVELS):
    Image = require_pillow()
    table = bytes(levels) + bytes(256 - len(levels))
    return rotate_image(Image.frombytes("L", (width, height), categories.translate(table)), rotate)


def parse_levels(text: str) -> tuple[int, int, int, int]:
    values = tuple(int(v) for v in text.split(","))
    if len(values) != 4 or not all(0 <= v <= 255 for v in values):
        raise ValueError("levels must be four values 0..255: black,dark,light,white")
    return values  # type: ignore[return-value]

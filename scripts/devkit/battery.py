"""Summarize the battery history CSV written by src/util/BatteryLog.cpp.

Columns: boot,uptime_s,mV,mA,avg_mA,remain_mAh,pct,flags (one row a minute,
mA negative = discharging). Flag bits are from src/util/BatteryLog.h.
"""

from __future__ import annotations

import re
import statistics
from collections.abc import Iterable
from dataclasses import dataclass

CSV_PATH = "/.crosspoint/battery.csv"
HEADER = "boot,uptime_s,mV,mA,avg_mA,remain_mAh,pct,flags"

FLAG_USB = 1
FLAG_LIGHT_SLEEP = 2
FLAG_FRONTLIGHT = 4
FLAG_IDLE = 8
FLAG_SLOW_TICK = 16
FLAG_TOUCH_SLEEP = 32

# Rows may follow a "[BATLOG] " prefix (CMD:BATTLOG) or other text on the line.
ROW_RE = re.compile(r"(?<![\d-])(\d+),(\d+),(\d+),(-?\d+),(-?\d+),(\d+),(\d+),(\d+)\s*$")


@dataclass(frozen=True)
class Row:
    boot: int
    uptime_s: int
    mv: int
    ma: int
    avg_ma: int
    remain_mah: int
    pct: int
    flags: int

    @property
    def on_battery(self) -> bool:
        return not self.flags & FLAG_USB


def parse_rows(lines: Iterable[str]) -> list[Row]:
    """Rows in input order; duplicates (same boot and uptime) are dropped, so
    the SD file and the RAM dump can be concatenated."""
    rows, seen = [], set()
    for line in lines:
        m = ROW_RE.search(line.rstrip("\r\n"))
        if not m:
            continue
        row = Row(*(int(x) for x in m.groups()))
        if (row.boot, row.uptime_s) not in seen:
            seen.add((row.boot, row.uptime_s))
            rows.append(row)
    return rows


def _mode(flags: int) -> str:
    def on(bit: int) -> str:
        return "on " if flags & bit else "off"

    return (
        f"lightsleep={on(FLAG_LIGHT_SLEEP)} light={on(FLAG_FRONTLIGHT)} "
        f"idle={on(FLAG_IDLE)} touchsleep={on(FLAG_TOUCH_SLEEP)}"
    )


def summarize(rows: list[Row]) -> str:
    if not rows:
        return "(no battery rows found)"
    out = [f"{'boot':>10} {'rows':>5} {'on batt':>7} {'pct':>9} {'pct/h':>6} {'mAh/h':>6}  last row"]
    boots: dict[int, list[Row]] = {}
    for r in rows:
        boots.setdefault(r.boot, []).append(r)
    for boot, rs in boots.items():
        rs.sort(key=lambda r: r.uptime_s)
        batt = [r for r in rs if r.on_battery]
        # Drain rates over the on-battery span of this boot.
        rate = mah_rate = "-"
        if len(batt) > 1 and batt[-1].uptime_s > batt[0].uptime_s:
            hours = (batt[-1].uptime_s - batt[0].uptime_s) / 3600
            rate = f"{(batt[0].pct - batt[-1].pct) / hours:.2f}"
            mah_rate = f"{(batt[0].remain_mah - batt[-1].remain_mah) / hours:.1f}"
        last = rs[-1]
        out.append(
            f"{boot:>10} {len(rs):>5} {len(batt):>7} {rs[0].pct:>3}->{rs[-1].pct:<3}% {rate:>6} {mah_rate:>6}  "
            f"up={last.uptime_s}s {last.mv}mV {last.ma}mA avg={last.avg_ma}mA "
            f"{last.remain_mah}mAh flags={last.flags}"
        )

    out.append("")
    out.append("On battery, by mode (mA, negative = discharging):")
    out.append(f"  {'mode':<58} {'rows':>5} {'mean':>7} {'median':>7} {'avg_mA mean':>11}")
    groups: dict[int, list[Row]] = {}
    mask = FLAG_LIGHT_SLEEP | FLAG_FRONTLIGHT | FLAG_IDLE | FLAG_TOUCH_SLEEP
    for r in rows:
        if r.on_battery:
            groups.setdefault(r.flags & mask, []).append(r)
    for flags in sorted(groups):
        rs = groups[flags]
        ma = [r.ma for r in rs]
        out.append(
            f"  {_mode(flags):<58} {len(rs):>5} {statistics.mean(ma):>7.1f} {statistics.median(ma):>7g} "
            f"{statistics.mean(r.avg_ma for r in rs):>11.1f}"
        )
    if not groups:
        out.append("  (no on-battery rows)")
    return "\n".join(out)

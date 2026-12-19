"""Parse firmware log lines: "[<ms>] [LVL] [TAG] message".

Lines may carry a host timestamp prefix (as written by `cpdev.py log`), so
patterns are searched, not anchored.
"""

from __future__ import annotations

import re
import statistics
from collections.abc import Iterable
from dataclasses import dataclass, field

LOG_RE = re.compile(r"\[(\d+)\] \[(ERR|WRN|INF|DBG)\] \[([^\]]+)\] (.*)")
TURN_RE = re.compile(r"\[PT\] TURN key_to_render=(\d+) bw_shown=(\d+) total=(\d+) images=(-?\d+)")
RENDER_RE = re.compile(r"\[ERS\] Page render \(([^)]*)\): (.*)")
FIELD_RE = re.compile(r"(\w+)=(\d+)ms")


@dataclass
class Turn:
    key_to_render: int
    bw_shown: int
    total: int
    images: int
    first: bool  # first turn after a boot or at the start of a file


@dataclass
class TurnLog:
    turns: list[Turn] = field(default_factory=list)
    renders: dict[str, list[dict[str, int]]] = field(default_factory=dict)  # kind -> fields


def parse_turns(lines: Iterable[str], log: TurnLog | None = None) -> TurnLog:
    """Collect TURN and Page render lines. A drop in the device clock means
    the device rebooted, so the next turn counts as a first turn again."""
    log = log or TurnLog()
    last_ms = -1
    first_pending = True
    for line in lines:
        m = LOG_RE.search(line)
        if m:
            ms = int(m.group(1))
            if ms < last_ms:
                first_pending = True
            last_ms = ms
        t = TURN_RE.search(line)
        if t:
            k, bw, total, images = (int(x) for x in t.groups())
            log.turns.append(Turn(k, bw, total, images, first_pending))
            first_pending = False
            continue
        r = RENDER_RE.search(line)
        if r:
            fields = {name: int(v) for name, v in FIELD_RE.findall(r.group(2))}
            log.renders.setdefault(r.group(1), []).append(fields)
    return log


def stats(values: list[int]) -> str:
    if not values:
        return "-"
    return f"{min(values)} / {statistics.median(values):g} / {max(values)}"


def format_turns(log: TurnLog) -> str:
    out = []
    groups = [("first turn", [t for t in log.turns if t.first]), ("later turns", [t for t in log.turns if not t.first])]
    with_images = [t for t in log.turns if not t.first and t.images > 0]
    if with_images:
        groups.append(("later, with images", with_images))
    out.append(
        f"{'group':<20} {'n':>4}  {'total ms min/med/max':<24} {'bw_shown ms min/med/max':<24} key_to_render med"
    )
    for name, turns in groups:
        keys = [t.key_to_render for t in turns if t.key_to_render]
        out.append(
            f"{name:<20} {len(turns):>4}  {stats([t.total for t in turns]):<24} "
            f"{stats([t.bw_shown for t in turns]):<24} {statistics.median(keys) if keys else '-'}"
        )
    for kind, rows in log.renders.items():
        out.append("")
        out.append(f"Page render ({kind}): {len(rows)} lines, ms min/med/max")
        names: list[str] = []
        for row in rows:
            names += [n for n in row if n not in names]
        for n in names:
            out.append(f"  {n:<14} {stats([row[n] for row in rows if n in row])}")
    if not log.turns and not log.renders:
        out.append(
            "(no TURN or Page render lines found; TURN needs CROSSPOINT_SERIAL_TEST_HOOKS, render lines need debug log level)"
        )
    return "\n".join(out)

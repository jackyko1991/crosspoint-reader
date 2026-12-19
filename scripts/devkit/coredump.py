"""Read and decode the ESP-IDF core dump partition.

Flow: 1200-baud touch -> ROM flasher port -> esptool read-flash (then a
RTS hard reset back to the app) -> esp_coredump info_corefile.
"""

from __future__ import annotations

import configparser
import csv
import os
import re
import subprocess
import sys
from pathlib import Path

PIO_HOME = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))


def find_python() -> str:
    """PlatformIO's Python has esptool and esp_coredump; fall back to ours."""
    for p in (PIO_HOME / "penv" / "bin" / "python", PIO_HOME / "penv" / "Scripts" / "python.exe"):
        if p.exists():
            return str(p)
    return sys.executable


def find_gdb(chip: str) -> str:
    if chip.startswith(("esp32c", "esp32h", "esp32p")):
        name, pkg = "riscv32-esp-elf-gdb", "tool-riscv32-esp-elf-gdb"
    else:
        name, pkg = f"xtensa-{chip}-elf-gdb", "tool-xtensa-esp-elf-gdb"
    path = PIO_HOME / "packages" / pkg / "bin" / name
    return str(path) if path.exists() else name


def read_ini_value(ini_files: list[Path], env: str, key: str) -> str | None:
    """Look up `key` for [env:<env>], following PlatformIO `extends`."""
    cp = configparser.ConfigParser(interpolation=None, strict=False)
    cp.read([str(p) for p in ini_files if p.exists()])
    seen = set()
    todo = [f"env:{env}", "env"]
    while todo:
        section = todo.pop(0)
        if section in seen or not cp.has_section(section):
            continue
        seen.add(section)
        if cp.has_option(section, key):
            return cp.get(section, key).strip()
        if cp.has_option(section, "extends"):
            todo = [s.strip() for s in cp.get(section, "extends").split(",")] + todo
    return None


def env_from_elf(elf: str) -> str | None:
    parts = Path(elf).parts
    if ".pio" in parts:
        i = parts.index(".pio")
        if len(parts) > i + 2 and parts[i + 1] == "build":
            return parts[i + 2]
    return None


def partition_csv_for(repo: Path, env: str | None) -> Path:
    ini = [repo / "platformio.ini"]
    cp = configparser.ConfigParser(interpolation=None, strict=False)
    cp.read(str(ini[0]))
    if cp.has_option("platformio", "extra_configs"):
        ini += [repo / p.strip() for p in cp.get("platformio", "extra_configs").split(",")]
    name = read_ini_value(ini, env, "board_build.partitions") if env else None
    return repo / (name or "partitions.csv")


def coredump_partition(csv_path: Path) -> tuple[int, int]:
    """(offset, size) of the coredump partition in a partition CSV."""
    with open(csv_path, newline="") as f:
        for row in csv.reader(line for line in f if not line.lstrip().startswith("#")):
            cells = [c.strip() for c in row]
            if len(cells) >= 5 and cells[1] == "data" and cells[2] == "coredump":
                return int(cells[3], 0), int(cells[4], 0)
    raise ValueError(f"no coredump partition in {csv_path}")


def is_erased(data: bytes) -> bool:
    """An erased or never-written partition: no core dump stored."""
    head = data[:64]
    return not head or head == b"\xff" * len(head) or head == b"\x00" * len(head)


def esptool_major(python: str) -> int:
    try:
        out = subprocess.run(
            [python, "-m", "esptool", "version"], capture_output=True, text=True, timeout=30, check=False
        ).stdout
    except (OSError, subprocess.TimeoutExpired):
        return 4
    m = re.search(r"v?(\d+)\.\d+", out)
    return int(m.group(1)) if m else 4


def read_flash_cmd(
    python: str, chip: str, port: str, offset: int, size: int, out: str, before: str, after: str
) -> list[str]:
    """esptool 5 spells commands and reset modes with '-', older ones with '_'."""
    v5 = esptool_major(python) >= 5

    def spell(s: str) -> str:
        return s.replace("_", "-") if v5 else s.replace("-", "_")

    return [
        python, "-m", "esptool", "--chip", chip, "--port", port, "--baud", "460800",
        "--before", spell(before), "--after", spell(after),
        spell("read_flash"), hex(offset), hex(size), out,
    ]  # fmt: skip


def decode_cmd(python: str, gdb: str, core: str, elf: str) -> list[str]:
    return [python, "-m", "esp_coredump", "info_corefile", "--core-format", "raw", "--gdb", gdb, "--core", core, elf]


def summarize_report(text: str) -> str:
    """Keep the crashed task, exception registers and all backtrace frames."""
    keep = []
    for line in text.splitlines():
        s = line.strip()
        if (
            s.startswith(("Crashed task", "#", "Panic reason"))
            or re.match(r"(exccause|excvaddr|mcause|mtval|pc)\s", s)
            or re.match(r"=+ .* =+$", s)
        ):
            keep.append(line)
    return "\n".join(keep) if keep else text

"""T5S3 USB Transfer builds: run the USB port on TinyUSB (OTG), not serial/JTAG.

[base] sets ARDUINO_USB_MODE=1. When pioarduino rebuilds the IDF libs for
custom_sdkconfig, that pass has no TinyUSB component and ignores build_unflags.
So the switch is made here, only in the Arduino pass, which links the prebuilt
TinyUSB library. Must run after patch_pioarduino_cache.py.
"""

from pathlib import Path

Import("env")  # noqa: F821 -- provided by PlatformIO

if "CROSSPOINT_CORE_REBUILD" not in env:
    raise RuntimeError("t5s3_tinyusb.py must run after patch_pioarduino_cache.py")

if not env["CROSSPOINT_CORE_REBUILD"]:
    flags = list(env.get("BUILD_FLAGS", []))
    if "-DARDUINO_USB_MODE=1" not in flags:
        raise RuntimeError("Expected -DARDUINO_USB_MODE=1 from [base] build_flags")
    flags.remove("-DARDUINO_USB_MODE=1")
    header = Path(env.subst("$PROJECT_DIR")) / "include" / "t5s3_tinyusb_config.h"
    env.Replace(BUILD_FLAGS=flags + ["-DARDUINO_USB_MODE=0", f'-include "{header}"'])

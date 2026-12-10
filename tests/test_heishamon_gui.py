#!/usr/bin/env python3
"""Exercise the shared GUI and data model using the already built desktop LVGL."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
desktop = root / "build/desktop"
sdl_flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "sdl2"], text=True))
with tempfile.TemporaryDirectory(prefix="aquarea-live-gui-") as temporary:
    binary = Path(temporary) / "test_gui"
    subprocess.run([
        *shlex.split(os.environ.get("HOST_CC", "cc")),
        "-std=c99", "-Wall", "-Wextra", "-Werror", "-pthread",
        f'-DLV_CONF_PATH="{root / "targets/desktop/lv_conf.h"}"', "-DLV_KCONFIG_IGNORE",
        "-I", str(root / "main"), "-I", str(desktop / "_deps/lvgl-src"),
        str(root / "tests/test_heishamon_gui.c"), str(root / "main/panel_gui.c"),
        str(root / "main/panel_heishamon.c"),
        str(desktop / "_deps/lvgl-build/lib/liblvgl.a"), *sdl_flags, "-lm", "-o", str(binary),
    ], check=True)
    for size in (720, 480):
        arguments = [str(binary), str(size)]
        if os.environ.get("AQUAREA_TEST_SCREENSHOTS"):
            arguments.append(str(Path(os.environ["AQUAREA_TEST_SCREENSHOTS"]) / f"details-{size}.bmp"))
        subprocess.run(arguments, check=True, timeout=12,
                       env=dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software"))

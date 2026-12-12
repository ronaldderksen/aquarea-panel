#!/usr/bin/env python3
"""Exercise the shared GUI and data model using the already built desktop LVGL."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import http.server
import threading

requests = []
class InstallerHandler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        requests.append(self.path)
        body = b'{"Topic":"TOP111","Name":"Z1_Sensor_Settings","Value":0,"Description":"Water Temperature"}'
        if self.path == "/json": body = b'{"heatpump":[]}'
        self.send_response(200 if self.path in ("/json", "/json?topic=TOP111") else 404)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def log_message(self, *args): pass

root = Path(__file__).resolve().parents[1]
desktop = root / "build/desktop"
sdl_command = (["pkg-config", "--cflags", "--libs", "sdl2"] if shutil.which("pkg-config")
               else ["sdl2-config", "--cflags", "--libs"])
sdl_flags = shlex.split(subprocess.check_output(sdl_command, text=True))
curl_flags = shlex.split(subprocess.check_output(["curl-config", "--libs"], text=True))
with tempfile.TemporaryDirectory(prefix="aquarea-live-gui-") as temporary:
    binary = Path(temporary) / "test_gui"
    subprocess.run([
        *shlex.split(os.environ.get("HOST_CC", "cc")),
        "-std=c99", "-Wall", "-Wextra", "-Werror", "-pthread",
        f'-DLV_CONF_PATH="{root / "targets/desktop/lv_conf.h"}"', "-DLV_KCONFIG_IGNORE",
        "-I", str(root / "main"), "-I", str(desktop / "_deps/lvgl-src"),
        str(root / "tests/test_heishamon_gui.c"), str(root / "main/panel_gui.c"),
        str(root / "main/panel_heishamon.c"), str(root / "main/panel_control.c"),
        str(root / "tests/panel_master_stub.c"),
        str(desktop / "libaquarea_settings.a"), str(desktop / "libaquarea_cjson.a"),
        str(desktop / "_deps/lvgl-build/lib/liblvgl.a"), *sdl_flags, "-lm", "-o", str(binary),
        *curl_flags,
    ], check=True)
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), InstallerHandler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            for size in (720, 480):
                arguments = [str(binary), str(size)]
                settings_screenshot = ""
                if os.environ.get("AQUAREA_TEST_SCREENSHOTS"):
                    arguments.append(str(Path(os.environ["AQUAREA_TEST_SCREENSHOTS"]) / f"details-{size}.bmp"))
                    settings_screenshot = str(Path(os.environ["AQUAREA_TEST_SCREENSHOTS"]) / f"settings-{size}.bmp")
                subprocess.run(arguments, check=True, timeout=35,
                               env=dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software",
                                        AQUAREA_TEST_HEISHAMON_HOST=f"127.0.0.1:{server.server_port}",
                                        AQUAREA_SETTINGS_SCREENSHOT=settings_screenshot,
                                        AQUAREA_SETTINGS_FILE=str(Path(temporary) / f"settings-{size}.conf")))
            assert requests.count("/json") == 2, requests
            assert requests.count("/json?topic=TOP111") == 2, requests
        finally:
            server.shutdown()

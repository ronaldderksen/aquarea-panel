#!/usr/bin/env python3
"""Compile and execute the real upload flow with simulated HTTP/flash callbacks."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="aquarea-ota-test-") as temporary:
    binary = Path(temporary) / "test_ota_upload"
    subprocess.run([
        *shlex.split(os.environ.get("HOST_CC", "cc")),
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
        "-I", str(root / "main"), str(root / "main/ota_upload.c"),
        str(root / "tests/test_ota_upload.c"), "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True)

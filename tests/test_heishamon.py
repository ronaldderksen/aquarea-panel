#!/usr/bin/env python3
"""Compile and test the actual shared HeishaMon model, without firmware or a broker."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="aquarea-heishamon-") as temporary:
    binary = Path(temporary) / "test_heishamon"
    subprocess.run([
        *shlex.split(os.environ.get("HOST_CC", "cc")),
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
        "-I", str(root / "main"), str(root / "main/panel_heishamon.c"),
        str(root / "tests/test_heishamon.c"), "-lm", "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True, timeout=10)

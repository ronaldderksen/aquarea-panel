#!/usr/bin/env python3
"""Test simulator recovery against the real Mosquitto library on a temporary port.

Requires a built desktop target and paho-mqtt==2.1.0. Only a tiny native test
broker is compiled; no firmware is built and existing brokers are untouched.
"""

import os
from pathlib import Path
import shlex
import socket
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
DESKTOP = ROOT / "build/desktop"

BROKER_SOURCE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mosq_broker.h"
static int remaining_rejections;
static int accept_client(const char *id, const char *username, const char *password, int length) {
    (void)username; (void)password; (void)length;
    if(strncmp(id, "heishamon-simulator-", 19) == 0 && remaining_rejections > 0) {
        --remaining_rejections;
        puts("Rejected simulator client");
        return 1;
    }
    return 0;
}
int main(int argc, char **argv) {
    if(argc != 3) return 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    remaining_rejections = atoi(argv[2]);
    struct mosq_broker_config config = {
        .host = "127.0.0.1", .port = atoi(argv[1]),
        .handle_connect_cb = accept_client,
    };
    return mosq_broker_run(&config);
}
'''


class SimulatorReconnectTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="aquarea-reconnect-")
        directory = Path(cls.temporary.name)
        source = directory / "broker.c"
        source.write_text(BROKER_SOURCE)
        cls.broker = directory / "broker"
        component = DESKTOP / "_deps/desktop_mosquitto-src"
        linker = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
        subprocess.run([
            *shlex.split(os.environ.get("HOST_CC", "cc")),
            "-std=c99", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT / "targets/desktop/mosquitto/compat"),
            "-I", str(component / "port/include"),
            "-I", str(component / "mosquitto/include"),
            str(source), str(DESKTOP / "mosquitto/libaquarea_mosquitto.a"),
            "-pthread", linker, "-o", str(cls.broker),
        ], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def setUp(self):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        self.server = None
        self.simulator = None
        self.log = tempfile.TemporaryFile(mode="a+")
        self.addCleanup(self.log.close)
        self.addCleanup(self.cleanup)

    def cleanup(self):
        for process in (self.simulator, self.server):
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                    raise AssertionError("Process did not stop within five seconds")

    def start_server(self, rejections=0):
        self.server = subprocess.Popen([str(self.broker), str(self.port), str(rejections)],
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            self.assertIsNone(self.server.poll())
            try:
                with socket.create_connection(("127.0.0.1", self.port), timeout=0.1):
                    return
            except OSError:
                time.sleep(0.02)
        self.fail("Test broker did not start")

    def start_simulator(self, *options):
        self.simulator = subprocess.Popen([
            sys.executable, str(ROOT / "scripts/heishamon_simulator.py"),
            "127.0.0.1", "--port", str(self.port), "--prefix", "reconnect_test",
            "--interval", "0.1", *options,
        ], stdout=self.log, stderr=subprocess.STDOUT)

    def output(self):
        self.log.seek(0)
        return self.log.read()

    def wait_for_text(self, text, timeout=5):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if text in self.output():
                return
            self.assertIsNone(self.simulator.poll(), self.output())
            time.sleep(0.02)
        self.fail(f"Missing {text!r}: {self.output()}")

    def test_rejected_then_accepted(self):
        self.start_server(rejections=2)
        self.start_simulator("--count", "2")
        self.assertEqual(self.simulator.wait(timeout=12), 0, self.output())
        self.assertEqual(self.output().count("MQTT connection rejected:"), 2)
        self.assertIn("Update 2:", self.output())
        self.assertNotIn("Simulator failed", self.output())

    def test_unavailable_longer_than_old_timeout(self):
        self.start_simulator("--once")
        time.sleep(11)  # The old implementation exits after ten seconds.
        self.assertIsNone(self.simulator.poll(), self.output())
        self.start_server()
        self.assertEqual(self.simulator.wait(timeout=12), 0, self.output())
        self.assertIn("Update 1:", self.output())
        self.assertIn("retrying automatically", self.output())

    def test_broker_restart_and_stop_while_disconnected(self):
        self.start_server()
        self.start_simulator()
        self.wait_for_text("Update 1:")
        self.server.terminate()
        self.server.wait(timeout=3)
        self.wait_for_text("MQTT connection lost")
        self.assertIsNone(self.simulator.poll())
        first_connections = self.output().count("MQTT connected;")
        self.start_server()
        deadline = time.monotonic() + 6
        while self.output().count("MQTT connected;") <= first_connections:
            self.assertLess(time.monotonic(), deadline, self.output())
            self.assertIsNone(self.simulator.poll())
            time.sleep(0.02)
        self.wait_for_text("Update 2:")
        self.server.terminate()
        self.server.wait(timeout=3)
        self.simulator.terminate()
        self.assertEqual(self.simulator.wait(timeout=5), 0, self.output())


if __name__ == "__main__":
    unittest.main()

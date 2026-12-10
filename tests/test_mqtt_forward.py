#!/usr/bin/env python3
"""Native desktop forwarding tests; requires a desktop build and paho-mqtt.

Build an isolated desktop test executable with an ephemeral local broker port.
Both brokers use ephemeral ports, never an existing listener or real heat pump.
"""
import os
from pathlib import Path
import queue
import shlex
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

import paho.mqtt.client as mqtt

ROOT = Path(__file__).resolve().parents[1]
DESKTOP = ROOT / "build/desktop"
ENV = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software")
BROKER = r'''
#include <stdio.h>
#include <stdlib.h>
#include "mosq_broker.h"
static int rejections;
static int accept_client(const char *id, const char *user, const char *password, int length) {
    (void)id; (void)user; (void)password; (void)length;
    if (rejections > 0) { --rejections; return 1; }
    return 0;
}
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    rejections = atoi(argv[2]);
    struct mosq_broker_config config = {
        .host = "127.0.0.1", .port = atoi(argv[1]), .handle_connect_cb = accept_client,
    };
    return mosq_broker_run(&config);
}
'''


class ForwardTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="aquarea-forward-test-")
        directory = Path(cls.temporary.name)
        source = directory / "broker.c"
        source.write_text(BROKER)
        cls.broker = directory / "broker"
        component = DESKTOP / "_deps/desktop_mosquitto-src"
        subprocess.run([
            *shlex.split(os.environ.get("HOST_CC", "cc")), "-std=c99",
            "-I", str(ROOT / "targets/desktop/mosquitto/compat"),
            "-I", str(component / "port/include"),
            "-I", str(component / "mosquitto/include"), str(source),
            str(DESKTOP / "mosquitto/libaquarea_mosquitto.a"), "-pthread",
            "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections",
            "-o", str(cls.broker),
        ], check=True)
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            cls.local_port = probe.getsockname()[1]
        cls.binary = directory / "desktop"
        sdl_command = (["pkg-config", "--cflags", "--libs", "sdl2"] if shutil.which("pkg-config")
                       else ["sdl2-config", "--cflags", "--libs"])
        sdl_flags = shlex.split(subprocess.check_output(sdl_command, text=True))
        forward = DESKTOP / "forward"
        curl_flags = shlex.split(subprocess.check_output(["curl-config", "--libs"], text=True))
        subprocess.run([
            *shlex.split(os.environ.get("HOST_CC", "cc")), "-std=c99", "-pthread",
            "-Wall", "-Wextra", "-Werror", "-DPANEL_DESKTOP_FORWARD",
            f"-DPANEL_MQTT_PORT={cls.local_port}",
            f'-DLV_CONF_PATH="{ROOT / "targets/desktop/lv_conf.h"}"', "-DLV_KCONFIG_IGNORE",
            "-I", str(ROOT / "main"), "-I", str(ROOT / "targets/desktop/forward"),
            "-I", str(DESKTOP / "_deps/lvgl-src"),
            "-I", str(ROOT / "targets/desktop/mosquitto/compat"),
            "-I", str(component / "port/include"), "-I", str(component / "mosquitto/include"),
            *[str(ROOT / path) for path in (
                "targets/desktop/main.c", "targets/desktop/panel_mqtt_desktop.c",
                "main/panel_gui.c", "main/panel_heishamon.c", "main/panel_mqtt_broker.c")],
            str(DESKTOP / "_deps/lvgl-build/lib/liblvgl.a"),
            str(DESKTOP / "mosquitto/libaquarea_mosquitto.a"),
            str(DESKTOP / "libaquarea_settings.a"), str(DESKTOP / "libaquarea_cjson.a"),
            "-L", str(forward), "-laquarea_forward", f"-Wl,-rpath,{forward}",
            "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections",
            *sdl_flags, *curl_flags, "-lm", "-o", str(cls.binary),
        ], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def setUp(self):
        with socket.socket() as probe:
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            probe.bind(("127.0.0.1", self.local_port))
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        self.processes, self.clients = [], []
        self.log = tempfile.TemporaryFile(mode="a+")
        self.addCleanup(self.log.close)
        self.addCleanup(self.cleanup)

    def cleanup(self):
        for client in self.clients:
            client.disconnect()
            client.loop_stop()
        blocked = False
        for process in reversed(self.processes):
            if process.poll() is None:
                process.send_signal(signal.SIGCONT)
                process.terminate()
                try:
                    process.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                    blocked = True
        self.assertFalse(blocked, "Shutdown blocked: " + self.logs())

    def logs(self):
        self.log.seek(0)
        return self.log.read()

    def wait_for(self, condition, timeout=12):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if condition():
                return
            time.sleep(0.02)
        self.fail("Timed out: " + self.logs())

    def start_server(self, rejections=0):
        server = subprocess.Popen([str(self.broker), str(self.port), str(rejections)],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.processes.append(server)
        def listening():
            self.assertIsNone(server.poll())
            try:
                with socket.create_connection(("127.0.0.1", self.port), timeout=0.1):
                    return True
            except OSError:
                return False
        self.wait_for(listening)
        return server

    def start_app(self, *options):
        app = subprocess.Popen([str(self.binary), *options],
                               env=dict(ENV, AQUAREA_SETTINGS_FILE=str(Path(self.temporary.name) / "settings.conf")),
                               stdout=self.log, stderr=self.log)
        self.processes.append(app)
        self.wait_for(lambda: "mosquitto version v2.0.20~9 running" in self.logs())
        self.assertIsNone(app.poll(), self.logs())
        return app

    def start_forward(self, *options):
        return self.start_app(*options, "--forward", "127.0.0.1", "--forward-port", str(self.port))

    def client(self, port, subscribe=False):
        ready, subscribed = threading.Event(), threading.Event()
        messages = queue.Queue()
        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        client.on_connect = lambda c, u, f, r, p: ready.set() if not r.is_failure else None
        client.on_subscribe = lambda *args: subscribed.set()
        client.on_message = lambda c, u, m: messages.put(m)
        self.clients.append(client)
        client.connect("127.0.0.1", port, keepalive=10)
        client.loop_start()
        self.assertTrue(ready.wait(3))
        if subscribe:
            client.subscribe("#", qos=2)
            self.assertTrue(subscribed.wait(3))
        return client, messages

    def publish(self, client, topic, payload, qos=1, retain=False):
        info = client.publish(topic, payload, qos=qos, retain=retain)
        info.wait_for_publish(timeout=3)
        self.assertTrue(info.is_published())

    def test_default_disabled(self):
        self.start_server()
        _, messages = self.client(self.port, True)
        self.start_app("--s3")
        publisher, _ = self.client(self.local_port)
        self.publish(publisher, "unrelated/topic", "local-only")
        with self.assertRaises(queue.Empty):
            messages.get(timeout=0.5)
        self.assertNotIn("MQTT forward", self.logs())

    def test_binary_qos_retained_and_one_way(self):
        self.start_server()
        self.start_forward()
        self.wait_for(lambda: "MQTT forward connected" in self.logs())
        remote, received = self.client(self.port, True)
        local, incoming = self.client(self.local_port, True)
        for qos in (0, 1, 2):
            payload = bytes([qos, 0, 255, 10])
            self.publish(local, f"outside_prefix/{qos}", payload, qos, True)
            message = received.get(timeout=4)
            self.assertEqual((message.topic, message.payload, message.qos),
                             (f"outside_prefix/{qos}", payload, qos))
            self.assertEqual(incoming.get(timeout=3).payload, payload)
        _, retained = self.client(self.port, True)
        retained_messages = [retained.get(timeout=3) for _ in range(3)]
        self.assertTrue(all(message.retain for message in retained_messages))
        self.publish(local, "outside_prefix/0", b"", 1, True)
        self.assertEqual(received.get(timeout=3).payload, b"")
        self.assertEqual(incoming.get(timeout=3).payload, b"")
        self.publish(remote, "remote-only", "must-not-return")
        with self.assertRaises(queue.Empty):
            incoming.get(timeout=0.5)

    def test_repeated_outages_without_replay(self):
        app = self.start_forward()
        self.wait_for(lambda: "MQTT forward unavailable" in self.logs())
        local, _ = self.client(self.local_port)
        self.publish(local, "offline/initial", "skip", retain=True)
        for cycle in range(3):
            server = self.start_server()
            self.wait_for(lambda: self.logs().count("MQTT forward connected") == cycle + 1)
            observer, messages = self.client(self.port, True)
            self.publish(local, "live", str(cycle))
            self.assertEqual(messages.get(timeout=4).payload, str(cycle).encode())
            with self.assertRaises(queue.Empty):
                messages.get(timeout=0.3)
            observer.disconnect()
            observer.loop_stop()
            failures = self.logs().count("MQTT forward unavailable")
            server.terminate()
            server.wait(timeout=3)
            self.wait_for(lambda: self.logs().count("MQTT forward unavailable") > failures)
            self.publish(local, f"offline/{cycle}", "skip", retain=True)
            self.assertIsNone(app.poll())
        app.terminate()
        self.assertEqual(app.wait(timeout=3), 0)

    def test_heishamon_values_not_replayed_after_connect(self):
        app = self.start_forward("--s3", "--prefix", "test_pump")
        self.wait_for(lambda: "MQTT forward unavailable" in self.logs())
        local, _ = self.client(self.local_port)
        for cycle in range(3):
            self.publish(local, "test_pump/LWT", "Online", retain=True)
            for value in ("20", "25", str(30 + cycle)):
                self.publish(local, "test_pump/main/Main_Outlet_Temp", value, retain=True)
            self.publish(local, "test_pump/extra/DHW_Power_Consumption_Extra", b"12\x003", qos=2)
            self.publish(local, "test_pump/commands/SetHeatpump", "1", retain=True)
            self.publish(local, "test_pump/stats", "old-stats", retain=True)
            # Pause only this test app so the observer is subscribed before the
            # destination reconnects. Old retained and non-retained publications
            # must both be absent on the new destination connection.
            app.send_signal(signal.SIGSTOP)
            server = self.start_server()
            observer, messages = self.client(self.port, True)
            app.send_signal(signal.SIGCONT)
            self.wait_for(lambda: self.logs().count("MQTT forward connected") == cycle + 1)
            with self.assertRaises(queue.Empty):
                messages.get(timeout=0.4)
            self.publish(local, "test_pump/main/Main_Outlet_Temp", "40", retain=True)
            message = messages.get(timeout=3)
            self.assertEqual((message.topic, message.payload, message.qos),
                             ("test_pump/main/Main_Outlet_Temp", b"40", 1))
            # This live value is retained at the destination, but must not be
            # resent by the app when that broker is restarted in the next cycle.
            observer.disconnect()
            observer.loop_stop()
            failures = self.logs().count("MQTT forward unavailable")
            server.terminate()
            server.wait(timeout=3)
            self.wait_for(lambda: self.logs().count("MQTT forward unavailable") > failures)
        self.assertNotIn("replaying", self.logs())

    def test_rejected_then_accepted(self):
        self.start_server(rejections=2)
        self.start_forward("--s3")
        self.wait_for(lambda: "MQTT forward connected" in self.logs())
        self.assertEqual(self.logs().count("MQTT forward connection rejected"), 2)
        local, _ = self.client(self.local_port)
        _, received = self.client(self.port, True)
        self.publish(local, "after-rejection", "ok")
        self.assertEqual(received.get(timeout=3).payload, b"ok")

    def test_unresponsive_destination_shutdown(self):
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", self.port))
            listener.listen()
            app = self.start_forward()
            listener.settimeout(3)
            connection, _ = listener.accept()
            with connection:
                self.wait_for(lambda: "MQTT forward unavailable" in self.logs(), timeout=13)
                app.send_signal(signal.SIGINT)
                self.assertEqual(app.wait(timeout=3), 0)

    def test_invalid_options_and_self_forward(self):
        for options in (("--forward",), ("--forward-port", "0"),
                        ("--forward-port", "1884"), ("--forward", "127.0.0.1"),
                        ("--forward", "::1"), ("--forward", "not-an-ip")):
            result = subprocess.run([str(self.binary), *options],
                                    env=dict(ENV, AQUAREA_SETTINGS_FILE=str(Path(self.temporary.name) / "settings.conf")),
                                    capture_output=True, timeout=3)
            self.assertNotEqual(result.returncode, 0, options)


if __name__ == "__main__":
    unittest.main()

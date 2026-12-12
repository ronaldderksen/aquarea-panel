#!/usr/bin/env python3
"""Exercise commands through the real local broker on an isolated port.

No HTTP adapter or proxy is linked into this probe. No real heat pump is used.
Requires the built desktop broker and paho-mqtt==2.1.0.
"""
import json
import os
from pathlib import Path
import queue
import shlex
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
HARNESS = r'''
#define _POSIX_C_SOURCE 200809L
#include "panel_control.h"
#include "panel_heishamon.h"
#include "panel_mqtt_broker.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
extern bool panel_master_test_allowed;
static void *run(void *arg) { (void)arg; panel_mqtt_broker_run(); return NULL; }
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    panel_heishamon_configure("panel_test", 360000);
    pthread_t broker;
    if (pthread_create(&broker, NULL, run, NULL)) return 2;
    char line[128];
    while (fgets(line, sizeof(line), stdin)) {
        if (!strncmp(line, "quit", 4)) break;
        int action, value;
        bool ok = true;
        if (sscanf(line, "request %d %d", &action, &value) == 2)
            ok = panel_control_request((panel_cv_action_t)action, value);
        if (sscanf(line, "workaround %d", &value) == 1) panel_control_set_tank_control(value != 0);
        if (sscanf(line, "goal %d", &value) == 1) ok = panel_tank_goal_set(value);
        if (sscanf(line, "tank %d", &value) == 1) ok = panel_control_adjust_tank(value);
        if (sscanf(line, "master %d", &value) == 1) panel_master_test_allowed = value != 0;
        if (sscanf(line, "curve %d", &value) == 1) ok = panel_control_adjust_curve(value);
        char topic[128];
        if (sscanf(line, "room %127s", topic) == 1) ok = panel_room_select(topic);
        if (sscanf(line, "listen %127s", topic) == 1) ok = panel_target_select(topic);
        if (sscanf(line, "target %d", &value) == 1) panel_target_local(value);
        if (sscanf(line, "restore %d", &value) == 1) panel_target_restore_local(value, true);
        if (!strncmp(line, "unknown_target", 14)) panel_target_restore_local(0, false);
        if (!strncmp(line, "clear_http", 10)) panel_heishamon_clear_http();
        if (!strncmp(line, "stop", 4)) {
            panel_mqtt_broker_stop(); pthread_join(broker, NULL); broker = 0;
        }
        panel_cv_command_snapshot_t view;
        panel_control_snapshot(&view);
        printf("CONTROL {\"ok\":%s,\"available\":%s,\"busy\":%s,\"automatic\":%s,\"curve_pending\":%s,\"curve_target\":%d,\"message\":\"%s\"}\n",
            ok ? "true" : "false", view.available ? "true" : "false",
            view.busy ? "true" : "false", view.room_control ? "true" : "false",
            view.curve_pending ? "true" : "false", view.curve_target, view.message);
    }
    if (broker) { panel_mqtt_broker_stop(); pthread_join(broker, NULL); }
    return 0;
}
'''

def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]

class ControlTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix="aquarea-control-")
        cls.port = free_port()
        source = Path(cls.directory.name) / "probe.c"
        source.write_text(HARNESS)
        cls.binary = Path(cls.directory.name) / "probe"
        component = DESKTOP / "_deps/desktop_mosquitto-src"
        subprocess.run([
            *shlex.split(os.environ.get("HOST_CC", "cc")), "-std=c99", "-pthread",
            "-Wall", "-Wextra", "-Werror", f"-DPANEL_MQTT_PORT={cls.port}",
            "-I", str(ROOT / "main"), "-I", str(component / "port/include"),
            "-I", str(component / "mosquitto/include"),
            "-I", str(ROOT / "targets/desktop/mosquitto/compat"), str(source),
            *(str(ROOT / "main" / name) for name in ("panel_control.c", "panel_heishamon.c", "panel_mqtt_broker.c")),
            str(DESKTOP / "mosquitto/libaquarea_mosquitto.a"), "-lm",
            str(ROOT / "tests/panel_master_stub.c"), "-DPANEL_MASTER_STUB_PUBLISH",
            "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections",
            "-o", str(cls.binary),
        ], check=True)

    @classmethod
    def tearDownClass(cls): cls.directory.cleanup()

    def setUp(self):
        self.log = tempfile.TemporaryFile(mode="a+")
        self.process = subprocess.Popen([str(self.binary)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=self.log, text=True, bufsize=1)
        self.clients = []
        self.addCleanup(self.cleanup)
        self.wait(lambda state: state["available"])
        self.client, self.messages = self.connect()
        self.feedback("Heatpump_State", "1")
        self.feedback("Heating_Control", "0")
        self.feedback("Quiet_Mode_Level", "0")
        self.feedback("Powerful_Mode_Time", "0")
        self.feedback("Operating_Mode_State", "4")
        self.feedback("Z1_Sensor_Settings", "0")
        self.feedback("Heating_Mode", "0")
        self.feedback("Z1_Heat_Request_Temp", "-4")

    def cleanup(self):
        for client in self.clients: client.disconnect(); client.loop_stop()
        if self.process.poll() is None:
            self.process.stdin.write("quit\n"); self.process.stdin.flush()
            self.assertEqual(self.process.wait(timeout=5), 0)
        self.process.stdin.close(); self.process.stdout.close(); self.log.close()

    def command(self, value="status"):
        self.process.stdin.write(value + "\n"); self.process.stdin.flush()
        while line := self.process.stdout.readline():
            if line.startswith("CONTROL "): return json.loads(line[8:])
        self.fail("Broker probe exited")

    def wait(self, predicate, timeout=5):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            state = self.command()
            if predicate(state): return state
            time.sleep(.025)
        self.fail(f"Timed out: {state}")

    def connect(self, no_local=False, topic="panel_test/commands/#"):
        connected, subscribed = threading.Event(), threading.Event()
        received = queue.Queue()
        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv5)
        client.on_connect = lambda c, u, f, r, p: connected.set() if not r.is_failure else None
        client.on_subscribe = lambda *args: subscribed.set()
        client.on_message = lambda c, u, message: received.put(message)
        client.connect("127.0.0.1", self.port)
        client.loop_start(); self.clients.append(client)
        self.assertTrue(connected.wait(3))
        client.subscribe(topic, options=mqtt.SubscribeOptions(qos=0, noLocal=no_local))
        self.assertTrue(subscribed.wait(3))
        return client, received

    def feedback(self, topic, value):
        self.client.publish("panel_test/main/" + topic, value, qos=1).wait_for_publish(3)

    def request(self, action, value, name):
        self.assertTrue(self.command(f"request {action} {value}")["ok"])
        message = self.messages.get(timeout=3)
        self.assertEqual((message.topic, message.payload, message.qos, message.retain),
                         ("panel_test/commands/" + name, str(value).encode(), 0, False))
        self.wait(lambda state: state["busy"] and "Waiting" in state["message"])
        return message

    def test_tank_target_rapid_edits_on_follower_and_fresh_confirmation(self):
        self.feedback("DHW_Target_Temp", "55")
        self.command("master 0")
        time.sleep(.1)
        self.assertTrue(self.command("tank 1")["ok"])
        first = self.messages.get(timeout=3)
        self.assertEqual((first.topic, first.payload, first.retain),
                         ("panel_test/commands/SetDHWTemp", b"56", False))
        self.assertTrue(self.command("tank 1")["ok"])
        self.assertTrue(self.command("tank 1")["ok"])
        self.assertTrue(self.command("tank -1")["ok"])
        self.feedback("DHW_Target_Temp", "56")
        final = self.messages.get(timeout=3)
        self.assertEqual(final.payload, b"57")
        self.assertTrue(self.command()["busy"])
        self.feedback("DHW_Target_Temp", "57")
        self.wait(lambda state: not state["busy"] and "Confirmed" in state["message"])
        self.assert_no_commands()

    def test_tank_target_bounds_and_missing_feedback(self):
        self.assertFalse(self.command("tank 1")["ok"])
        for value, step in (("40", -1), ("75", 1), ("54.5", 1)):
            self.feedback("DHW_Target_Temp", value)
            time.sleep(.05)
            self.assertFalse(self.command(f"tank {step}")["ok"])
        self.assertFalse(self.command("request 6 39")["ok"])
        self.assertFalse(self.command("request 6 76")["ok"])
        self.assert_no_commands()

    def test_independent_tank_goal_and_cv_switch(self):
        for name, value in (("Operating_Mode_State", "3"), ("DHW_Temp", "54"),
                            ("DHW_Target_Temp", "55"), ("DHW_Heat_Delta", "-8"),
                            ("ThreeWay_Valve_State", "0"), ("Compressor_Freq", "0"),
                            ("Heatpump_State", "1"), ("Defrosting_State", "0")):
            self.feedback(name, value)
        self.command("goal 55")
        self.command("workaround 1")
        message = self.messages.get(timeout=3)
        self.assertEqual((message.topic, message.payload, message.retain),
                         ("panel_test/commands/SetDHWTemp", b"47", False))
        self.feedback("DHW_Target_Temp", "47")
        self.wait(lambda state: not state["busy"])
        self.request(5, 4, "SetOperationMode")
        self.feedback("Operating_Mode_State", "4")
        self.wait(lambda state: not state["busy"])
        self.assert_no_commands()

    def test_commands_local_nonretained_and_fresh_confirmation(self):
        for action, value, command, topic in (
            (1, 1, "SetHeatingControl", "Heating_Control"),
            (0, 0, "SetHeatingControl", "Heating_Control"),
            (2, 2, "SetQuietMode", "Quiet_Mode_Level"),
            (3, 3, "SetPowerfulMode", "Powerful_Mode_Time"),
            (4, -3, "SetZ1HeatRequestTemperature", "Z1_Heat_Request_Temp"),
            (5, 3, "SetOperationMode", "Operating_Mode_State"),
        ):
            self.request(action, value, command)
            self.assertFalse(self.command("request 2 0")["ok"])
            self.assertNotIn("Confirmed", self.command()["message"])
            self.feedback(topic, str(value))
            self.wait(lambda state: not state["busy"] and "Confirmed" in state["message"])
            self.assertTrue(self.messages.empty())
        _, replay = self.connect()
        time.sleep(.2)
        self.assertTrue(replay.empty(), "Commands must not be retained")
        # The proxy relies on MQTT 5 No Local on this exact embedded broker.
        bridge, no_echo = self.connect(no_local=True)
        bridge.publish("panel_test/commands/TestNoLocal", "0", qos=0).wait_for_publish(3)
        self.assertEqual(self.messages.get(timeout=3).payload, b"0")
        time.sleep(.2)
        self.assertTrue(no_echo.empty(), "MQTT 5 No Local must suppress bridge echoes")
        self.command("stop")
        self.assertFalse(self.command("request 2 0")["ok"])

    def room_temperature(self, value):
        self.client.publish("sensors/test_room/temperature", value, qos=1).wait_for_publish(3)

    def enable_room_control(self):
        self.feedback("Heatpump_State", "1")
        self.feedback("Defrosting_State", "0")
        self.feedback("Error", "No error")
        self.command("restore 200")
        self.command("room sensors/test_room/temperature")
        self.room_temperature("20")
        self.wait(lambda state: state["automatic"])

    def automatic_mode(self, mode):
        message = self.messages.get(timeout=3)
        self.assertEqual((message.topic, message.payload, message.qos, message.retain),
                         ("panel_test/commands/SetOperationMode", str(mode).encode(), 0, False))
        self.feedback("Operating_Mode_State", str(mode))
        self.wait(lambda state: not state["busy"] and "Confirmed" in state["message"])

    def assert_no_commands(self):
        time.sleep(.15)
        self.assertTrue(self.messages.empty())

    def test_thermostat_guards_and_reversal_before_confirmation(self):
        self.feedback("Z1_Sensor_Settings", "2")
        self.feedback("Defrosting_State", "0")
        self.command("restore 205")
        self.command("room sensors/test_room/temperature")
        self.room_temperature("20.4")
        self.assert_no_commands()  # TOP27 still contains a curve shift.
        for sensor in ("1", "3", "bad"):
            self.feedback("Z1_Sensor_Settings", sensor)
            self.feedback("Z1_Heat_Request_Temp", "19")
            self.assert_no_commands()
        self.command("master 0")
        self.feedback("Z1_Sensor_Settings", "2")
        self.assert_no_commands()
        self.feedback("Operating_Mode_State", "3")
        self.command("master 1")
        self.assert_no_commands()
        self.feedback("Heatpump_State", "0")
        self.feedback("Operating_Mode_State", "0")
        self.assert_no_commands()
        self.feedback("Defrosting_State", "1")
        self.feedback("Heatpump_State", "1")
        self.assert_no_commands()
        self.feedback("Error", "H72")
        self.feedback("Defrosting_State", "0")
        self.assert_no_commands()
        self.feedback("Error", "No error")
        topic = "panel_test/commands/SetZ1HeatRequestTemperature"
        first = self.messages.get(timeout=3)
        self.assertEqual((first.topic, first.payload), (topic, b"23"))
        self.room_temperature("20.5")
        second = self.messages.get(timeout=3)
        self.assertEqual((second.topic, second.payload), (topic, b"19"))
        self.feedback("Z1_Heat_Request_Temp", "23")
        self.assertTrue(self.command()["busy"])
        self.feedback("Z1_Heat_Request_Temp", "19")
        self.wait(lambda state: "Confirmed" in state["message"] and not state["busy"])
        self.assertFalse(self.command("curve 1")["ok"])
        self.assertFalse(self.command("request 8 25")["ok"])
        self.command("target 210")
        self.assertEqual(self.messages.get(timeout=3).payload, b"23")
        self.feedback("Z1_Heat_Request_Temp", "23")
        self.wait(lambda state: not state["busy"])
        self.command("target 285")
        self.assert_no_commands()  # 31 exceeds the upper bound.
        self.command("target 110")
        self.assert_no_commands()  # 9 is below the lower bound.
        self.command("target 120")
        self.assertEqual(self.messages.get(timeout=3).payload, b"10")
        self.feedback("Z1_Heat_Request_Temp", "10")
        self.wait(lambda state: not state["busy"])
        self.command("target 280")
        self.assertEqual(self.messages.get(timeout=3).payload, b"30")
        self.feedback("Z1_Heat_Request_Temp", "30")
        self.wait(lambda state: not state["busy"])
        self.assert_no_commands()

    def test_automatic_room_comparison_and_target_edits(self):
        self.enable_room_control()
        self.assert_no_commands()  # Equality keeps Heat + Tank.
        self.room_temperature("20.1")
        self.automatic_mode(3)
        for temperature in ("20.1", "21", "20"):
            self.room_temperature(temperature)
            self.assert_no_commands()  # Same demand/equality cannot resend.
        self.room_temperature("19.9")
        self.automatic_mode(4)
        self.command("target 195")
        self.automatic_mode(3)
        self.command("target 205")
        self.automatic_mode(4)
        self.assert_no_commands()

    def test_automatic_mqtt_target_and_invalid_inputs(self):
        self.enable_room_control()
        self.command("listen thermostat/test_room/target_temperature")
        self.assertFalse(self.command()["automatic"])
        self.room_temperature("21")
        self.assert_no_commands()  # No fallback to the saved target with a listen topic selected.
        self.client.publish("thermostat/test_room/target_temperature", "20", qos=1).wait_for_publish(3)
        self.automatic_mode(3)
        self.client.publish("thermostat/test_room/target_temperature", "22", qos=1).wait_for_publish(3)
        self.automatic_mode(4)
        self.client.publish("thermostat/test_room/target_temperature", "bad", qos=1).wait_for_publish(3)
        self.room_temperature("30")
        self.assertFalse(self.command()["automatic"])
        self.assert_no_commands()
        self.room_temperature("bad")
        self.client.publish("thermostat/test_room/target_temperature", "20", qos=1).wait_for_publish(3)
        self.wait(lambda state: not state["automatic"])
        self.assert_no_commands()

    def test_room_change_waits_for_the_previous_command(self):
        self.enable_room_control()
        self.room_temperature("21")
        message = self.messages.get(timeout=3)
        self.assertEqual(message.payload, b"3")
        self.room_temperature("19")
        self.assert_no_commands()  # Do not send an opposite request while one is unconfirmed.
        self.feedback("Operating_Mode_State", "3")
        self.automatic_mode(4)
        self.assert_no_commands()

    def test_automatic_guards_and_no_retry_on_timeout(self):
        self.enable_room_control()
        for topic, value, restored in (("Heatpump_State", "0", "1"),
                                      ("Defrosting_State", "1", "0"),
                                      ("Error", "H72", "No error"),
                                      ("Operating_Mode_State", "1", "4")):
            self.feedback(topic, value)
            self.room_temperature("21")
            self.assertFalse(self.command()["automatic"])
            self.assert_no_commands()
            self.room_temperature("20")
            self.feedback(topic, restored)
        self.room_temperature("21")
        message = self.messages.get(timeout=3)
        self.assertEqual(message.payload, b"3")
        self.wait(lambda state: not state["busy"] and "No fresh confirmation" in state["message"], timeout=17)
        for temperature in ("21", "22", "23"):
            self.room_temperature(temperature)
            self.assert_no_commands()
        self.room_temperature("19")  # Cross below (already Heat + Tank), then above again.
        self.wait(lambda state: state["automatic"])
        time.sleep(.15)
        self.room_temperature("21")
        self.automatic_mode(3)

    def test_curve_burst_accumulates_and_sends_only_final_followup(self):
        self.assertTrue(self.command("curve 1")["ok"])
        first = self.messages.get(timeout=3)
        self.assertEqual(first.payload, b"-3")
        for expected in (-2, -1, 0):
            state = self.command("curve 1")
            self.assertTrue(state["ok"])
            self.assertEqual(state["curve_target"], expected)
            self.assertTrue(state["curve_pending"])
        self.feedback("Z1_Heat_Request_Temp", "-3")
        self.assertEqual(self.command()["curve_target"], 0)  # Earlier feedback cannot replace the edit.
        final = self.messages.get(timeout=3)
        self.assertEqual((final.topic, final.payload, final.qos, final.retain),
                         ("panel_test/commands/SetZ1HeatRequestTemperature", b"0", 0, False))
        self.assert_no_commands()
        self.feedback("Z1_Heat_Request_Temp", "-2")
        self.assertTrue(self.command()["busy"])  # Intermediate feedback cannot confirm the final request.
        self.feedback("Z1_Heat_Request_Temp", "0")
        self.wait(lambda state: not state["busy"] and "Confirmed" in state["message"])
        self.assertFalse(self.command()["curve_pending"])
        self.assert_no_commands()

    def test_curve_final_supersedes_unconfirmed_and_can_return_to_received_value(self):
        self.assertTrue(self.command("curve 1")["ok"])
        self.assertEqual(self.messages.get(timeout=3).payload, b"-3")
        self.assertTrue(self.command("curve -1")["ok"])
        # Received feedback is still -4, but an earlier -3 write may already be in flight.
        self.assertEqual(self.messages.get(timeout=3).payload, b"-4")
        self.feedback("Z1_Heat_Request_Temp", "-3")
        self.assertTrue(self.command()["busy"])
        self.feedback("Z1_Heat_Request_Temp", "-4")
        self.wait(lambda state: not state["busy"] and "Confirmed" in state["message"])
        self.assert_no_commands()

    def test_curve_edits_wait_behind_other_command_and_keep_bounds(self):
        self.request(2, 1, "SetQuietMode")
        for expected in range(-3, 6):
            state = self.command("curve 1")
            self.assertTrue(state["ok"])
            self.assertEqual(state["curve_target"], expected)
        self.assertFalse(self.command("curve 1")["ok"])
        self.assert_no_commands()  # The quiet request remains in flight.
        self.feedback("Quiet_Mode_Level", "1")
        self.assertEqual(self.messages.get(timeout=3).payload, b"5")
        self.feedback("Z1_Heat_Request_Temp", "5")
        self.wait(lambda state: not state["busy"] and "Confirmed" in state["message"])
        self.assertFalse(self.command("curve 1")["ok"])
        self.assertTrue(self.command("curve -1")["ok"])
        self.assertEqual(self.messages.get(timeout=3).payload, b"4")
        self.feedback("Z1_Heat_Request_Temp", "4")
        self.wait(lambda state: not state["busy"])

    def test_curve_pending_does_not_replay_after_offline(self):
        self.assertTrue(self.command("curve 1")["ok"])
        self.assertEqual(self.messages.get(timeout=3).payload, b"-3")
        self.assertTrue(self.command("curve 1")["ok"])
        self.client.publish("panel_test/LWT", "Offline", qos=1).wait_for_publish(3)
        self.wait(lambda state: not state["busy"])
        self.client.publish("panel_test/LWT", "Online", qos=1).wait_for_publish(3)
        for topic, value in (("Z1_Sensor_Settings", "0"), ("Heating_Mode", "0"), ("Z1_Heat_Request_Temp", "-3")):
            self.feedback(topic, value)
        self.assertFalse(self.command()["curve_pending"])
        time.sleep(.5)
        self.assert_no_commands()

    def test_room_target_topic_is_published_locally_and_never_echoes_received_values(self):
        topic = "thermostat/test_room/target_temperature"
        _, updates = self.connect(topic=topic)
        self.command("listen " + topic)
        self.client.publish(topic, "21.6", qos=1, retain=True).wait_for_publish(3)
        self.assertEqual(updates.get(timeout=3).payload, b"21.6")
        time.sleep(.2)
        self.assertTrue(updates.empty(), "Incoming room targets must never be republished")
        self.command("target 221")
        message = updates.get(timeout=3)
        self.assertEqual((message.topic, message.payload, message.qos), (topic, b"22.1", 0))
        time.sleep(.2)
        self.assertTrue(updates.empty())
        _, retained = self.connect(topic=topic)
        message = retained.get(timeout=3)
        self.assertEqual(message.payload, b"22.1")
        self.assertTrue(message.retain)
        self.client.publish(topic, "23", qos=1, retain=True).wait_for_publish(3)
        self.assertEqual(updates.get(timeout=3).payload, b"23")
        time.sleep(.2)
        self.assertTrue(updates.empty())
        self.assertTrue(self.messages.empty(), "Without a selected room sensor, state edits must not command the pump")

    def test_active_settings_do_not_republish_commands(self):
        for action, value in ((0, 0), (2, 0), (3, 0), (4, -4), (5, 4)):
            state = self.command(f"request {action} {value}")
            self.assertTrue(state["ok"])
            self.assertFalse(state["busy"])
            self.assertIn("Already set", state["message"])
        time.sleep(.2)
        self.assertTrue(self.messages.empty())

    def test_online_republication_and_http_reset_do_not_cancel_mqtt_request(self):
        for value, event in ((1, "online"), (2, "http_reset")):
            with self.subTest(event=event):
                self.request(2, value, "SetQuietMode")
                if event == "online":
                    self.client.publish("panel_test/LWT", "Online", qos=1).wait_for_publish(3)
                else:
                    self.command("clear_http")
                self.feedback("Quiet_Mode_Level", str(value))
                self.wait(lambda state: not state["busy"])
                self.assertIn("Confirmed", self.command()["message"])

    def test_validation_disconnect_and_no_retry(self):
        for action, value in ((2, 4), (3, -1), (4, -6), (5, 0), (1, 0), (99, 0)):
            self.assertFalse(self.command(f"request {action} {value}")["ok"])
        self.feedback("Heating_Mode", "1")
        self.assertFalse(self.command("request 4 -3")["ok"])
        self.feedback("Heating_Mode", "0")
        self.request(2, 1, "SetQuietMode")
        self.client.publish("panel_test/LWT", "Offline", qos=1).wait_for_publish(3)
        self.client.publish("panel_test/LWT", "Online", qos=1).wait_for_publish(3)
        self.feedback("Quiet_Mode_Level", "1")
        self.wait(lambda state: not state["busy"] and "cancelled" in state["message"])
        self.assertTrue(self.messages.empty())
        self.request(2, 2, "SetQuietMode")
        self.feedback("Quiet_Mode_Level", "1")
        self.wait(lambda state: not state["busy"] and "No fresh confirmation" in state["message"], timeout=17)
        self.assertTrue(self.messages.empty(), "Unconfirmed commands must not be retried")

if __name__ == "__main__": unittest.main()

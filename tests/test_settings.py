#!/usr/bin/env python3
"""Test saved configuration and real asynchronous HTTP reads against local stubs.

Build desktop first. Uses isolated files and ephemeral HTTP ports; no MQTT or
real HeishaMon is contacted. Bulk HTTP and individual missing-value queries update the same model as MQTT.
"""
import http.server
import json
import os
from pathlib import Path
import shlex
import sys
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
DESKTOP = ROOT / "build/desktop"
HARNESS = r'''
#define _POSIX_C_SOURCE 200809L
#include "panel_settings.h"
#undef panel_settings_tank_save
#include "panel_settings_platform.h"
#include <stdatomic.h>
#include <time.h>
#include "panel_control.h"
#include "panel_heishamon.h"
#include "panel_time.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static bool applied_dhw;
static atomic_bool slow_write;
bool delayed_tank_save(const char *text) {
    if (!strcmp(text, "58")) {
        atomic_store(&slow_write, true);
        nanosleep(&(struct timespec){.tv_nsec = 300000000}, NULL);
    }
    return panel_settings_tank_save(text);
}
void panel_control_set_tank_control(bool enabled) { applied_dhw = enabled; }
void panel_control_snapshot(panel_cv_command_snapshot_t *state) {
    memset(state, 0, sizeof(*state));
    panel_tank_goal_t goal; panel_tank_goal_snapshot(&goal);
    state->tank_target_known = goal.known; state->tank_target = goal.value;
}
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const char *expiry = getenv("AQUAREA_TEST_STALE_MS");
    panel_heishamon_configure("panasonic_heat_pump", expiry ? strtoull(expiry, NULL, 10) : 360000);
    panel_settings_init();
    char command[512];
    while (fgets(command, sizeof(command), stdin)) {
        command[strcspn(command, "\n")] = 0;
        bool ok = true;
        if (!strcmp(command, "start")) ok = panel_settings_start();
        else if (!strncmp(command, "goal_mqtt ", 10)) {
            char topic[160]; panel_tank_goal_topic(topic, sizeof(topic));
            ok = panel_heishamon_receive(topic, command + 10, strlen(command + 10), panel_now_ms());
        }
        else if (!strncmp(command, "tank ", 5)) ok = panel_settings_save_tank_target(atoi(command + 5));
        else if (!strncmp(command, "dhw ", 4)) ok = panel_settings_save_independent_tank_control(atoi(command + 4) != 0);
        else if (!strncmp(command, "external ", 9)) ok = panel_settings_save_mqtt(true, command + 9);
        else if (!strcmp(command, "internal")) ok = panel_settings_save_mqtt(false, "");
        else if (!strncmp(command, "listen ", 7)) ok = panel_settings_save_target_topic(command + 7);
        else if (!strncmp(command, "target ", 7)) ok = panel_settings_save_room_target(atoi(command + 7));
        else if (!strncmp(command, "room ", 5)) ok = panel_settings_save_room_sensor(command + 5);
        else if (!strncmp(command, "save ", 5)) ok = panel_settings_save_host(command + 5);
        else if (!strncmp(command, "mqtt ", 5)) {
            char *payload = strchr(command + 5, ' ');
            if (!payload) ok = false;
            else {
                *payload++ = 0;
                char topic[180]; snprintf(topic, sizeof(topic), "panasonic_heat_pump/%s", command + 5);
                ok = panel_heishamon_receive(topic, payload, strlen(payload), panel_now_ms());
            }
        }
        else if (!strncmp(command, "normalize ", 10)) {
            char host[PANEL_SETTINGS_HOST_MAX + 1];
            ok = panel_settings_normalize_host(command + 10, host, sizeof(host));
        }
        else if (!strcmp(command, "reload")) panel_settings_reload();
        else if (!strcmp(command, "stop")) panel_settings_stop();
        else if (!strcmp(command, "quit")) break;
        panel_settings_snapshot_t state;
        panel_settings_snapshot(&state);
        cJSON *root = cJSON_CreateObject();
        cJSON_AddBoolToObject(root, "ok", ok);
        cJSON_AddBoolToObject(root, "dhw", applied_dhw);
        cJSON_AddBoolToObject(root, "slow_write", atomic_load(&slow_write));
        panel_tank_goal_t tank_goal; panel_tank_goal_snapshot(&tank_goal);
        cJSON_AddBoolToObject(root, "tank_known", tank_goal.known);
        cJSON_AddNumberToObject(root, "tank_goal", tank_goal.value);
        panel_room_snapshot_t room;
        panel_room_snapshot(panel_now_ms(), &room);
        cJSON_AddStringToObject(root, "room_topic", room.selected);
        panel_target_snapshot(&room);
        cJSON_AddStringToObject(root, "listen_topic", room.selected);
        cJSON_AddBoolToObject(root, "room_known", room.temperature.known);
        cJSON_AddStringToObject(root, "host", state.host);
        cJSON_AddBoolToObject(root, "mqtt_external", state.mqtt_external);
        cJSON_AddStringToObject(root, "mqtt_address", state.mqtt_address);
        cJSON_AddNumberToObject(root, "mqtt_revision", state.mqtt_revision);
        panel_room_control_input_t input;
        panel_room_control_input(&input);
        cJSON_AddBoolToObject(root, "target_set", input.target.known);
        cJSON_AddNumberToObject(root, "target", (int)(input.target.value * 10 + 0.5f));
        cJSON_AddStringToObject(root, "status", state.status);
        panel_hm_snapshot_t model;
        panel_heishamon_snapshot(panel_now_ms(), &model);
        cJSON_AddBoolToObject(root, "known", model.fields[PANEL_HM_ZONE_SENSOR].known);
        cJSON_AddNumberToObject(root, "value", model.fields[PANEL_HM_ZONE_SENSOR].value);
        cJSON_AddBoolToObject(root, "flow_known", model.fields[PANEL_HM_FLOW_TEMP].known);
        cJSON_AddNumberToObject(root, "flow", model.fields[PANEL_HM_FLOW_TEMP].value);
        cJSON_AddNumberToObject(root, "flow_ms", (double)model.fields[PANEL_HM_FLOW_TEMP].updated_ms);
        cJSON_AddNumberToObject(root, "hours", model.counters[PANEL_HM_OPERATING_HOURS].value);
        cJSON_AddBoolToObject(root, "hours_known", model.counters[PANEL_HM_OPERATING_HOURS].known);
        cJSON_AddBoolToObject(root, "http_connected", model.http_status == PANEL_HM_LIVE);
        cJSON_AddBoolToObject(root, "http_failed", model.http_status == PANEL_HM_UNAVAILABLE);
        cJSON_AddBoolToObject(root, "cop_known", model.cop_known);
        cJSON_AddNumberToObject(root, "cop", model.cop);
        cJSON_AddBoolToObject(root, "error_known", model.error_known);
        cJSON_AddStringToObject(root, "error", model.error);
        cJSON_AddNumberToObject(root, "power_source", model.power_source);
        char *text = cJSON_PrintUnformatted(root);
        puts(text); free(text); cJSON_Delete(root);
    }
    panel_settings_stop();
    return 0;
}
'''


class SettingsTest(unittest.TestCase):
    def test_invalid_saved_tank_goal_never_adopts_lowered_pump_target(self):
        self.path.parent.mkdir(parents=True)
        Path(str(self.path) + ".dhw").write_text("aquarea-settings-v1\ndhw_delay=1\n")
        saved = Path(str(self.path) + ".tank")
        for value in (b"39", b"76", b"55.0", b"55\0extra", b"55\nextra", b"9" * 100):
            saved.write_bytes(b"aquarea-settings-v1\ntank_target=" + value + b"\n")
            probe = self.probe()
            self.assertEqual(self.command(probe)["tank_goal"], 55)
            self.assertEqual(self.command(probe, "mqtt main/DHW_Target_Temp 53")["tank_goal"], 55)

    def test_tank_goal_is_persistent_and_independent_from_pump_feedback(self):
        probe = self.probe()
        self.assertEqual(self.command(probe)["tank_goal"], 55)
        self.assertTrue(self.command(probe, "tank 55")["ok"])
        for value in ("53", "40", "75", "bad"):
            state = self.command(probe, "mqtt main/DHW_Target_Temp " + value)
            self.assertTrue(state["tank_known"])
            self.assertEqual(state["tank_goal"], 55)
        self.assertEqual(self.command(self.probe())["tank_goal"], 55)
        for value in (39, 76):
            self.assertFalse(self.command(probe, f"tank {value}")["ok"])
        self.command(probe, "start")
        self.command(probe, "goal_mqtt 57")
        saved = Path(str(self.path) + ".tank")
        self.wait(probe, lambda state: saved.read_text().endswith("tank_target=57\n"))
        self.assertEqual(self.command(self.probe())["tank_goal"], 57)
        self.assertEqual(self.command(probe, "goal_mqtt nan")["tank_goal"], 57)

    def test_local_edit_during_slow_mqtt_save(self):
        probe = self.probe()
        self.command(probe, "goal_mqtt 58")
        self.command(probe, "start")
        self.wait(probe, lambda s: s["slow_write"])
        self.assertTrue(self.command(probe, "tank 61")["ok"])
        self.assertEqual(self.command(probe, "stop")["tank_goal"], 61)
        self.assertEqual(self.command(self.probe())["tank_goal"], 61)

    def test_startup_restores_goal_after_configuring_model(self):
        for source in ("main/main.c", "targets/desktop/main.c"):
            code = (ROOT / source).read_text()
            self.assertLess(code.index("panel_heishamon_configure("), code.index("panel_settings_init()"))
        self.assertTrue(self.command(self.probe(), "tank 60")["ok"])
        self.assertEqual(self.command(self.probe())["tank_goal"], 60)

    def test_independent_tank_control_defaults_off_and_persists(self):
        probe = self.probe()
        self.assertFalse(self.command(probe)["dhw"])
        self.assertTrue(self.command(probe, "tank 55")["ok"])
        enabled = self.command(probe, "dhw 1")
        self.assertTrue(enabled["ok"] and enabled["dhw"])
        self.assertTrue(self.command(self.probe())["dhw"])
        disabled = self.command(probe, "dhw 0")
        self.assertTrue(disabled["ok"])
        self.assertFalse(disabled["dhw"])
        self.assertFalse(self.command(self.probe())["dhw"])
        saved = Path(str(self.path) + ".dhw")
        for value in (b"aquarea-settings-v1\ndhw_delay=yes\n", b"bad header", b"aquarea-settings-v1\ndhw_delay=1\0extra\n"):
            saved.write_bytes(value)
            restored = self.command(self.probe())
            self.assertFalse(restored["dhw"])

    def test_mqtt_mode_address_validation_and_persistence(self):
        probe = self.probe()
        original = self.command(probe)
        self.assertFalse(original['mqtt_external'])
        for invalid in ['', 'http://host', 'mqtts://host', 'user:pass@host', 'host/path',
                        'host:0', 'host:65536', '[invalid]:1883', 'host:#']:
            self.assertFalse(self.command(probe, 'external ' + invalid)['ok'], invalid)
        for value, normalized in [('mqtt://broker.local', 'broker.local:1883'),
                                  ('127.0.0.1:1884', '127.0.0.1:1884'),
                                  ('[::1]:1883', '[::1]:1883')]:
            state = self.command(probe, 'external ' + value)
            self.assertTrue(state['ok'])
            self.assertTrue(state['mqtt_external'])
            self.assertEqual(state['mqtt_address'], normalized)
        restored = self.command(self.probe())
        self.assertTrue(restored['mqtt_external'])
        self.assertEqual(restored['mqtt_address'], '[::1]:1883')
        self.assertFalse(self.command(probe, 'internal')['mqtt_external'])
        self.assertFalse(self.command(self.probe())['mqtt_external'])

    def test_invalid_mqtt_configuration_does_not_enable_a_listener(self):
        self.path.parent.mkdir(parents=True)
        saved = Path(str(self.path) + '.mqtt')
        for value in [b'aquarea-settings-v1\nmqtt=external \n', b'bad header',
                      b'aquarea-settings-v1\nmqtt=external host\0extra\n']:
            saved.write_bytes(value)
            self.assertTrue(self.command(self.probe())['mqtt_external'])
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix="aquarea-settings-test-")
        source = Path(cls.build.name) / "probe.c"
        source.write_text(HARNESS)
        cls.binary = Path(cls.build.name) / "probe"
        curl_flags = shlex.split(subprocess.check_output(["curl-config", "--libs"], text=True))
        subprocess.run([
            *shlex.split(os.environ.get("HOST_CC", "cc")), "-std=c11", "-pthread",
            "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "main"),
            "-I", str(DESKTOP / "_deps/panel_cjson-src"), str(source),
            "-Dpanel_settings_tank_save=delayed_tank_save", str(ROOT / "main/panel_settings.c"),
            str(DESKTOP / "libaquarea_settings.a"), str(ROOT / "main/panel_heishamon.c"), str(DESKTOP / "libaquarea_cjson.a"),
            *curl_flags, "-lm", "-o", str(cls.binary),
        ], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="aquarea-settings-data-")
        self.path = Path(self.directory.name) / "subdir/settings.conf"
        self.probes, self.servers = [], []
        self.addCleanup(self.cleanup)

    def cleanup(self):
        for probe in self.probes:
            if probe.poll() is None:
                probe.stdin.write("quit\n")
                probe.stdin.flush()
                try:
                    self.assertEqual(probe.wait(timeout=6), 0)
                except subprocess.TimeoutExpired:
                    probe.kill(); probe.wait()
                    self.fail("Settings worker did not stop")
            probe.stdin.close(); probe.stdout.close()
        for server in self.servers:
            server.shutdown(); server.server_close()
        self.directory.cleanup()

    def probe(self, path=None, stale_ms=360000, log=None):
        probe = subprocess.Popen([str(self.binary)], text=True, bufsize=1,
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                 stderr=log if log is not None else subprocess.DEVNULL,
                                 env=dict(os.environ, AQUAREA_SETTINGS_FILE=str(path or self.path), AQUAREA_TEST_STALE_MS=str(stale_ms)))
        self.probes.append(probe)
        return probe

    def command(self, probe, command="status"):
        probe.stdin.write(command + "\n"); probe.stdin.flush()
        line = probe.stdout.readline()
        self.assertTrue(line, "Probe exited")
        return json.loads(line)

    def wait(self, probe, predicate, timeout=7):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            state = self.command(probe)
            if predicate(state): return state
            time.sleep(0.03)
        self.fail(f"Timed out: {state}")

    def server(self, value=0, status=200, delay=0, body=None, hidden=(111,), extra=False):
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(handler):
                server.requests.append(handler.path)
                server.arrived.set()
                if server.delay: time.sleep(server.delay)
                data, response_status = server.body, server.status_by_path.get(handler.path, server.status)
                if data is None:
                    if handler.path == "/json":
                        document = {"heatpump": [entry for topic, entry in server.values.items() if topic not in server.hidden]}
                        if server.extra: document["heatpump extra"] = server.extra_values
                        data = json.dumps(document).encode()
                    else:
                        topic = handler.path.removeprefix("/json?topic=")
                        entry = next((entry for entry in server.values.values() if entry["Topic"] == topic), None)
                        if entry is None:
                            data, response_status = b'{"error":"unknown value"}', 404
                        else:
                            entry = dict(entry)
                            if topic == "TOP111": entry["Value"] = server.value
                            data = json.dumps(entry).encode()
                handler.send_response(response_status)
                handler.send_header("Content-Length", str(len(data)))
                handler.end_headers()
                try: handler.wfile.write(data)
                except (BrokenPipeError, ConnectionResetError): pass
            def log_message(self, *args): pass
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        server.value, server.status, server.delay, server.body = value, status, delay, body
        server.status_by_path = {}
        server.hidden, server.extra = set(hidden), extra
        data = [
            (0,"Heatpump_State",1),(1,"Pump_Flow",17.2),(4,"Operating_Mode_State",4),
            (17,"Powerful_Mode_Time",0),(18,"Quiet_Mode_Level",0),(139,"Heating_Control",0),
            (5,"Main_Inlet_Temp",28.5),(6,"Main_Outlet_Temp",32.25),(7,"Main_Target_Temp",32),
            (8,"Compressor_Freq",38),(9,"DHW_Target_Temp",48),(10,"DHW_Temp",46),
            (22,"DHW_Heat_Delta",-8),
            (11,"Operations_Hours",4294967295),(12,"Operations_Counter",445),(14,"Outside_Temp",7),
            (15,"Heat_Power_Production",4800),(16,"Heat_Power_Consumption",1200),
            (20,"ThreeWay_Valve_State",0),(26,"Defrosting_State",0),(27,"Z1_Heat_Request_Temp",-4),
            (33,"Room_Thermostat_Temp",20),(38,"Cool_Power_Production",0),(39,"Cool_Power_Consumption",0),
            (40,"DHW_Power_Production",0),(41,"DHW_Power_Consumption",0),(42,"Z1_Water_Target_Temp",32),
            (44,"Error","No error"),(76,"Heating_Mode",0),(90,"Room_Heater_Operations_Hours",0),
            (91,"DHW_Heater_Operations_Hours",0),(111,"Z1_Sensor_Settings",value),(115,"Water_Pressure",1.66)]
        server.values = {topic: {"Topic":f"TOP{topic}","Name":name,"Value":value} for topic,name,value in data}
        server.extra_values = [
            {"Topic":f"XTOP{i}","Name":name,"Value":value} for i,name,value in (
                (0,"Heat_Power_Consumption_Extra",1256),(1,"Cool_Power_Consumption_Extra",0),
                (2,"DHW_Power_Consumption_Extra",0),(3,"Heat_Power_Production_Extra",2556),
                (4,"Cool_Power_Production_Extra",0),(5,"DHW_Power_Production_Extra",0))]
        if extra:
            for topic in (15,16,38,39,40,41): server.values[topic]["Value"] = -200
        server.requests, server.arrived = [], threading.Event()
        self.servers.append(server)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        server.host = f"127.0.0.1:{server.server_port}"
        return server

    def test_target_listen_topic(self):
        probe = self.probe()
        topic = "thermostat/living_room/target_temperature"
        self.assertTrue(self.command(probe, "listen " + topic)["ok"])
        self.assertEqual(self.command(self.probe())["listen_topic"], topic)
        self.assertFalse(self.command(probe, "listen thermostat/+/target_temperature")["ok"])
        self.assertEqual(self.command(probe)["listen_topic"], topic)
        self.assertTrue(self.command(probe, "listen ")["ok"])
        self.assertEqual(self.command(self.probe())["listen_topic"], "")
        for data in (b"thermostat/a/target_temperature\x00junk", b"thermostat/a/target_temperature\nextra", b"x" * 500):
            Path(str(self.path) + ".listen").write_bytes(b"aquarea-settings-v1\ntarget_topic=" + data + b"\n")
            self.assertEqual(self.command(self.probe())["listen_topic"], "")

    def test_local_room_target(self):
        probe = self.probe()
        self.assertFalse(self.command(probe)["target_set"])
        self.assertTrue(self.command(probe, "target 205")["ok"])
        state = self.command(self.probe())
        self.assertTrue(state["target_set"])
        self.assertEqual(state["target"], 205)
        for value in (49, 351, -5, 2147483647):
            self.assertFalse(self.command(probe, f"target {value}")["ok"])
            self.assertEqual(self.command(probe)["target"], 205)
        for data in (b"NaN", b"205.0", b"214748364799999", b"351", b"205\x00junk"):
            Path(str(self.path) + ".target").write_bytes(b"aquarea-settings-v1\nroom_target=" + data + b"\n")
            self.assertFalse(self.command(self.probe())["target_set"])

    def test_room_sensor_persistence(self):
        probe = self.probe()
        topic = "sensors/living_room/temperature"
        self.assertTrue(self.command(probe, "room " + topic)["ok"])
        state = self.command(self.probe())
        self.assertEqual(state["room_topic"], topic)
        self.assertFalse(state["room_known"])
        self.assertFalse(self.command(probe, "room sensors/+/temperature")["ok"])
        self.assertEqual(self.command(probe)["room_topic"], topic)
        self.assertTrue(self.command(probe, "room ")["ok"])
        self.assertEqual(self.command(self.probe())["room_topic"], "")
        room_path = Path(str(self.path) + ".room")
        for data in (b"aquarea-settings-v1\nroom_sensor=sensors/a/temperature\x00garbage\n",
                     b"aquarea-settings-v1\nroom_sensor=sensors/a/temperature\nextra\n",
                     b"aquarea-settings-v1\nroom_sensor=sensors/" + b"a" * 200 + b"/temperature\n"):
            room_path.write_bytes(data)
            self.assertEqual(self.command(self.probe())["room_topic"], "")

    def test_console_logs_each_request_and_result(self):
        server = self.server()
        with tempfile.TemporaryFile(mode="w+") as log:
            probe = self.probe(log=log)
            self.command(probe, "save " + server.host)
            self.command(probe, "start")
            self.wait(probe, lambda s: s["http_connected"])
            self.command(probe, "stop")
            log.seek(0)
            lines = log.read().splitlines()
        for path in ("/json", "/json?topic=TOP111"):
            request = f"HeishaMon HTTP: GET http://{server.host}{path}"
            self.assertIn(request, lines)
            self.assertTrue(any(line.startswith(request + " -> HTTP 200 (") for line in lines))
        failed = self.server(status=503)
        with tempfile.TemporaryFile(mode="w+") as log:
            probe = self.probe(log=log)
            self.command(probe, "save " + failed.host)
            self.command(probe, "start")
            self.wait(probe, lambda s: "retrying" in s["status"])
            self.command(probe, "stop")
            log.seek(0)
            self.assertIn(f"GET http://{failed.host}/json -> HTTP 503", log.read())

    def test_unsupported_http_never_reports_connected(self):
        server = self.server(status=404)
        probe = self.probe()
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        state = self.wait(probe, lambda s: s["http_failed"])
        self.assertFalse(state["http_connected"])
        requests = list(server.requests)
        time.sleep(0.3)
        self.assertEqual(server.requests, requests)  # Unsupported values obey the retry interval.

    def test_single_value_access_error_is_not_treated_as_unsupported(self):
        server = self.server()
        server.status_by_path["/json?topic=TOP111"] = 403
        probe = self.probe()
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        state = self.wait(probe, lambda s: "retrying" in s["status"])
        self.assertTrue(state["http_failed"])
        self.assertEqual(server.requests, ["/json", "/json?topic=TOP111"])

    def test_missing_power_uses_the_same_http_cycle(self):
        for bulk_404 in (False, True):
            with self.subTest(bulk_404=bulk_404):
                server = self.server(hidden=(15, 111))
                if bulk_404: server.status_by_path["/json"] = 404
                probe = self.probe()
                self.command(probe, "save " + server.host)
                self.command(probe, "start")
                state = self.wait(probe, lambda s: s["http_connected"])
                self.assertTrue(state["cop_known"])
                self.assertEqual(state["cop"], 4)
                self.assertEqual(server.requests.count("/json?topic=TOP15"), 1)
                self.command(probe, "stop")

    def test_tiny_fractional_integers_remain_invalid(self):
        server = self.server(value=1e-11, hidden=())
        server.values[11]["Value"] = 1e-11
        server.values[6]["Value"] = 120.00000000001
        probe = self.probe()
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        state = self.wait(probe, lambda s: s["http_connected"])
        self.assertFalse(state["known"])
        self.assertFalse(state["hours_known"])
        self.assertFalse(state["flow_known"])
        state = self.command(probe, "mqtt main/Z1_Sensor_Settings 0.99999999999")
        self.assertFalse(state["known"])

    def test_persistence_restart_and_exact_query(self):
        server = self.server(value=2)
        first = self.probe()
        self.assertEqual(self.command(first)["host"], "")
        saved = self.command(first, f"save http://{server.host}/")
        self.assertTrue(saved["ok"])
        self.assertEqual(saved["host"], server.host)
        self.assertEqual(server.requests, [])
        self.command(first, "stop")
        # A separate process loads the persisted address and fetches at startup.
        second = self.probe()
        self.assertEqual(self.command(second)["host"], server.host)
        self.command(second, "start")
        state = self.wait(second, lambda s: s["known"])
        self.assertEqual(state["value"], 2)
        self.assertEqual(state["flow"], 32.25)
        self.assertEqual(state["hours"], 4294967295)
        self.assertTrue(state["cop_known"])
        self.assertAlmostEqual(state["cop"], 4)
        self.assertEqual(server.requests, ["/json", "/json?topic=TOP111"])
        self.assertEqual(self.path.stat().st_mode & 0o777, 0o600)

    def test_default_disabled_save_reload_clear(self):
        server = self.server()
        probe = self.probe()
        self.command(probe, "start")
        time.sleep(0.2)
        self.assertEqual(server.requests, [])
        self.command(probe, "save " + server.host)
        self.wait(probe, lambda s: s["known"])
        server.value = 3
        self.command(probe, "reload")
        self.assertEqual(self.wait(probe, lambda s: s["known"] and s["value"] == 3 and s["http_connected"])["value"], 3)
        self.assertEqual(server.requests, ["/json", "/json?topic=TOP111"] * 2)
        cleared = self.command(probe, "save ")
        self.assertEqual(cleared["host"], "")
        self.assertFalse(cleared["known"])
        self.command(probe, "reload")
        time.sleep(0.2)
        self.assertEqual(server.requests, ["/json", "/json?topic=TOP111"] * 2)
        restarted = self.probe()
        self.assertEqual(self.command(restarted)["host"], "")

    def test_host_validation_and_storage_failure(self):
        probe = self.probe()
        for host in ("http://user:password@heishamon.local", "https://heishamon.local",
                     "host/path", "host?topic=x", "host\x01", "host:0", "host:65536", "x" * 128):
            self.assertFalse(self.command(probe, "save " + host)["ok"], host)
        for host in ("heishamon.local", "192.0.2.20", "localhost:8080", "[::1]:8080", ""):
            self.assertTrue(self.command(probe, "normalize " + host)["ok"], host)
        self.command(probe, "save heishamon.local")
        # A directory at the settings filename prevents atomic replacement.
        self.path.unlink(); self.path.mkdir()
        state = self.command(probe, "save other.local")
        self.assertFalse(state["ok"])
        self.assertEqual(state["host"], "heishamon.local")

    @unittest.skipIf(sys.platform == "darwin", "XDG configuration is Linux-specific")
    def test_xdg_configuration_without_home(self):
        directory = Path(self.directory.name) / "xdg"
        environment = dict(os.environ, XDG_CONFIG_HOME=str(directory))
        environment.pop("HOME", None)
        environment.pop("AQUAREA_SETTINGS_FILE", None)
        result = subprocess.run([str(self.binary)], input="save heishamon.local\nquit\n",
                                capture_output=True, text=True, env=environment, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(json.loads(result.stdout)["ok"])
        saved = directory / "aquarea-panel/settings.conf"
        self.assertIn("heishamon=heishamon.local", saved.read_text())
        result = subprocess.run([str(self.binary)], input="status\nquit\n",
                                capture_output=True, text=True, env=environment, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["host"], "heishamon.local")

    def test_corrupted_configuration_is_not_accepted_as_a_host_prefix(self):
        self.path.parent.mkdir(parents=True)
        header = b"aquarea-settings-v1\nheishamon="
        for suffix in (b"good.local\x00bad.local\n", b"good.local\rbad.local\n",
                       b"good.local\nextra\n", b"x" * 300):
            with self.subTest(suffix=suffix):
                self.path.write_bytes(header + suffix)
                state = self.command(self.probe())
                self.assertEqual(state["host"], "")
                self.assertIn("Cannot read saved address", state["status"])

    def test_errors_invalid_values_and_size_limit(self):
        cases = [b'{"Topic":"TOP111","Name":"Z1_Sensor_Settings","Value":4}',
                 b'{"Topic":"TOP112","Name":"Z1_Sensor_Settings","Value":0}',
                 b'{"Topic":"TOP111","Name":"Z1_Sensor_Settings","Value":"NaN"}',
                 b'{"Topic":"TOP111","Name":"Z1_Sensor_Settings","Value":1.5}',
                 b'{"Topic":"TOP111","Name":"Z1_Sensor_Settings","Value":0} trailing',
                 b'[' * 20 + b'0' + b']' * 20, b'x' * 70000]
        for body in cases:
            with self.subTest(body=body[:70]):
                server = self.server(body=body)
                probe = self.probe()
                self.command(probe, "save " + server.host)
                self.command(probe, "start")
                state = self.wait(probe, lambda s: "Cannot read" in s["status"])
                self.assertFalse(state["known"])
                self.command(probe, "stop")
                self.assertEqual(server.requests, ["/json"])

    def test_failed_connection_recovers(self):
        server = self.server(status=503)
        probe = self.probe()
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        self.wait(probe, lambda s: "retrying" in s["status"])
        server.status, server.value = 200, 1
        self.assertEqual(self.wait(probe, lambda s: s["known"], timeout=8)["value"], 1)
        self.assertEqual(server.requests, ["/json", "/json", "/json?topic=TOP111"])

    def test_old_host_response_cannot_replace_new_host(self):
        slow, fast = self.server(value=0, delay=0.5), self.server(value=3)
        probe = self.probe()
        self.command(probe, "save " + slow.host)
        self.command(probe, "start")
        self.assertTrue(slow.arrived.wait(2))
        self.command(probe, "save " + fast.host)
        state = self.wait(probe, lambda s: s["known"])
        self.assertEqual((state["host"], state["value"]), (fast.host, 3))
        self.assertEqual(slow.requests, ["/json"])
        self.assertEqual(fast.requests, ["/json", "/json?topic=TOP111"])

    def test_shutdown_during_unresponsive_http(self):
        server = self.server(delay=5)
        probe = self.probe()
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        self.assertTrue(server.arrived.wait(2))
        started = time.monotonic()
        self.assertTrue(self.command(probe, "stop")["ok"])
        self.assertLess(time.monotonic() - started, 3)
        self.assertEqual(server.requests, ["/json"])

    def test_one_bulk_call_when_all_used_values_are_present(self):
        server = self.server(hidden=(), extra=True)
        probe = self.probe()
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        state = self.wait(probe, lambda s: s["http_connected"])
        self.assertTrue(state["known"])
        self.assertEqual(state["flow"], 32.25)
        self.assertEqual(state["power_source"], 2)
        self.assertAlmostEqual(state["cop"], 2556 / 1256, places=5)
        self.assertEqual(server.requests, ["/json"])

    def test_http_and_mqtt_update_one_value_and_guard_slow_response(self):
        server = self.server(delay=0.4)
        probe = self.probe()
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        self.assertTrue(server.arrived.wait(2))
        changed = self.command(probe, "mqtt main/Main_Outlet_Temp 44.5")
        self.assertEqual(changed["flow"], 44.5)
        state = self.wait(probe, lambda s: s["http_connected"])
        self.assertEqual(state["flow"], 44.5)  # Delayed HTTP still contained 32.25.
        self.assertEqual(self.command(probe, "mqtt main/Main_Outlet_Temp 45")["flow"], 45)
        server.delay = 0
        self.command(probe, "reload")
        state = self.wait(probe, lambda s: s["http_connected"] and s["flow"] == 32.25)
        self.assertEqual(state["flow"], 32.25)  # A newer HTTP request updates the same slot.
        self.assertEqual(self.command(probe, "mqtt main/Z1_Sensor_Settings 3")["value"], 3)

    def test_stale_data_refetched_and_fresh_mqtt_left_untouched(self):
        server = self.server(hidden=(), extra=True)
        probe = self.probe(stale_ms=1000)
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        self.wait(probe, lambda s: s["http_connected"])
        server.values[5]["Value"] = 30
        deadline = time.monotonic() + 1.4
        while time.monotonic() < deadline:
            self.command(probe, "mqtt main/Main_Outlet_Temp 42")
            time.sleep(0.1)
        state = self.command(probe)
        self.assertEqual(state["flow"], 42)
        self.assertTrue(state["http_connected"])
        self.assertEqual(server.requests, ["/json", "/json"])
        # Fresh MQTT continues to update the same slot after the HTTP fallback.
        self.assertEqual(self.command(probe, "mqtt main/Main_Outlet_Temp 43")["flow"], 43)

    def test_only_stale_installer_value_uses_one_single_request(self):
        server = self.server()
        probe = self.probe(stale_ms=1000)
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        self.wait(probe, lambda s: s["known"])
        # Push every other used main value via MQTT, leaving just TOP111 stale.
        deadline = time.monotonic() + 1.3
        while time.monotonic() < deadline:
            for topic, entry in server.values.items():
                if topic != 111:
                    self.command(probe, f'mqtt main/{entry["Name"]} {entry["Value"]}')
            time.sleep(0.1)
        self.assertEqual(server.requests, ["/json", "/json?topic=TOP111", "/json?topic=TOP111"])

    def test_invalid_installer_and_sensor_values_share_validation(self):
        server = self.server(value=4)
        server.values[6]["Value"] = "127"
        probe = self.probe()
        self.command(probe, "save " + server.host)
        self.command(probe, "start")
        state = self.wait(probe, lambda s: s["http_connected"])
        self.assertFalse(state["known"])
        self.assertFalse(state["flow_known"])
        self.assertFalse(self.command(probe, "mqtt main/Main_Outlet_Temp 127")["flow_known"])
        self.assertFalse(self.command(probe, "mqtt main/Z1_Sensor_Settings 4")["known"])
        self.assertEqual(self.command(probe, "mqtt main/Z1_Sensor_Settings 0")["value"], 0)


if __name__ == "__main__":
    unittest.main()

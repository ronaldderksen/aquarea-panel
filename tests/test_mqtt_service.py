#!/usr/bin/env python3
"""Exercise internal/external switching on isolated brokers and settings files."""
import json
import os
from pathlib import Path
import queue
import select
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
DESKTOP = ROOT / 'build/desktop'
HARNESS = r'''
#define _POSIX_C_SOURCE 200809L
#include "panel_mqtt_service.h"
#include "panel_settings.h"
#include "panel_heishamon.h"
#include "panel_control.h"
#include "panel_master.h"
#include "panel_time.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static void *run(void *arg) { (void)arg; panel_mqtt_service_run(); return NULL; }
int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    panel_heishamon_configure("service_test", 360000);
    panel_settings_init();
    pthread_t thread;
    if (pthread_create(&thread, NULL, run, NULL)) return 2;
    char line[256];
    while (fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\n")] = 0;
        if (!strcmp(line, "quit")) break;
        bool ok = true;
        if (!strncmp(line, "external ", 9)) ok = panel_settings_save_mqtt(true, line + 9);
        if (!strcmp(line, "internal")) ok = panel_settings_save_mqtt(false, "");
        int value;
        if (sscanf(line, "tank_goal %d", &value) == 1) ok = panel_settings_save_tank_target(value);
        if (sscanf(line, "quiet %d", &value) == 1) ok = panel_control_request(PANEL_CV_QUIET, value);
        if (sscanf(line, "dhw %d", &value) == 1) ok = panel_control_set_function(true, value != 0);
        if (sscanf(line, "heating %d", &value) == 1) ok = panel_control_request(PANEL_CV_HEATING, value);
        if (sscanf(line, "target %d", &value) == 1) ok = panel_settings_save_room_target(value);
        if (!strncmp(line, "topic ", 6)) ok = panel_settings_save_target_topic(line + 6);
        panel_hm_snapshot_t model;
        panel_heishamon_snapshot(panel_now_ms(), &model);
        panel_cv_command_snapshot_t control;
        panel_control_snapshot(&control);
        panel_settings_snapshot_t settings;
        panel_settings_snapshot(&settings);
        panel_room_control_input_t room;
        panel_room_control_input(&room);
        panel_master_snapshot_t master;
        panel_master_snapshot(&master);
        printf("STATE {\"ok\":%s,\"external\":%s,\"live\":%s,\"flow_known\":%s,\"flow\":%.1f,\"available\":%s,\"busy\":%s,\"message\":\"%s\",\"room_known\":%s,\"room\":%.1f,\"target_known\":%s,\"target\":%.1f,\"tank_ui\":%d,\"tank_ui_known\":%s,\"tank_pump\":%.0f,\"master\":%s,\"id\":\"%s\",\"owner\":\"%s\"}\n",
          ok ? "true" : "false", settings.mqtt_external ? "true" : "false",
          model.mqtt_status == PANEL_HM_LIVE ? "true" : "false",
          model.fields[PANEL_HM_FLOW_TEMP].known ? "true" : "false", (double)model.fields[PANEL_HM_FLOW_TEMP].value,
          control.available ? "true" : "false", control.busy ? "true" : "false", control.message,
          room.temperature.known ? "true" : "false", (double)room.temperature.value,
          room.target.known ? "true" : "false", (double)room.target.value,
          control.tank_target, control.tank_target_known ? "true" : "false", (double)model.fields[PANEL_HM_TANK_TARGET].value,
          master.master ? "true" : "false", master.self, master.owner);
    }
    panel_mqtt_service_stop();
    pthread_join(thread, NULL);
    return 0;
}
'''
BROKER = r'''
#include "mosq_broker.h"
#include <stdlib.h>
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    struct mosq_broker_config config = {.host = "127.0.0.1", .port = atoi(argv[1])};
    return mosq_broker_run(&config);
}
'''


def free_port():
    with socket.socket() as connection:
        connection.bind(('127.0.0.1', 0))
        return connection.getsockname()[1]


def listening(port):
    with socket.socket() as connection:
        connection.settimeout(.1)
        return connection.connect_ex(('127.0.0.1', port)) == 0


class WireProxy:
    """Transparent TCP fixture; selectively interrupt a connection or its replies."""
    def __init__(self, destination):
        self.destination = destination
        self.stop = threading.Event()
        self.pairs = []
        self.threads = []
        self.listener = socket.socket()
        self.listener.bind(('127.0.0.1', 0))
        self.listener.listen()
        self.listener.settimeout(.1)
        self.port = self.listener.getsockname()[1]
        self.thread = threading.Thread(target=self.accept, daemon=True)
        self.thread.start()

    def accept(self):
        while not self.stop.is_set():
            try:
                client, _ = self.listener.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            try:
                server = socket.create_connection(('127.0.0.1', self.destination), timeout=1)
            except OSError:
                client.close()
                continue
            client.settimeout(.5)
            pair = {'client':client, 'server':server, 'mute':threading.Event()}
            self.pairs.append(pair)
            thread = threading.Thread(target=self.forward, args=(pair,), daemon=True)
            self.threads.append(thread)
            thread.start()

    def forward(self, pair):
        client, server = pair['client'], pair['server']
        try:
            while not self.stop.is_set():
                readable, _, _ = select.select([client, server], [], [], .05)
                for source in readable:
                    data = source.recv(65536)
                    if not data:
                        return
                    if source is server and pair['mute'].is_set():
                        continue
                    (server if source is client else client).sendall(data)
        except (OSError, ValueError):
            pass
        finally:
            client.close()
            server.close()

    def close(self):
        self.stop.set()
        self.listener.close()
        self.thread.join(timeout=2)
        for pair in self.pairs:
            pair['client'].close()
            pair['server'].close()
        for thread in self.threads:
            thread.join(timeout=2)


class ServiceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix='aquarea-service-build-')
        directory = Path(cls.temporary.name)
        cls.local_port = free_port()
        component = DESKTOP / '_deps/desktop_mosquitto-src'
        compiler = [*shlex.split(os.environ.get('HOST_CC', 'cc')), '-std=c11', '-pthread', '-Wall', '-Wextra', '-Werror',
                    '-I', str(ROOT / 'main'), '-I', str(component / 'port/include'),
                    '-I', str(component / 'mosquitto/include'), '-I', str(ROOT / 'targets/desktop/mosquitto/compat')]
        discard = '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections'
        broker_library = str(DESKTOP / 'mosquitto/libaquarea_mosquitto.a')
        (directory / 'broker.c').write_text(BROKER)
        cls.broker = directory / 'broker'
        subprocess.run([*compiler, str(directory / 'broker.c'), broker_library, discard, '-o', str(cls.broker)], check=True)
        (directory / 'service.c').write_text(HARNESS)
        cls.binary = directory / 'service'
        curl = shlex.split(subprocess.check_output(['curl-config', '--libs'], text=True))
        subprocess.run([*compiler, f'-DPANEL_MQTT_PORT={cls.local_port}', str(directory / 'service.c'),
            *(str(ROOT / 'main' / name) for name in ['panel_mqtt_service.c', 'panel_mqtt_broker.c',
                                                     'panel_heishamon.c', 'panel_control.c', 'panel_master.c']),
            broker_library, str(DESKTOP / 'libaquarea_settings.a'), str(DESKTOP / 'libaquarea_cjson.a'),
            '-L' + str(DESKTOP / 'client'), '-laquarea_mqtt_client', '-Wl,-rpath,' + str(DESKTOP / 'client'),
            *curl, '-lm', discard, '-o', str(cls.binary)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix='aquarea-service-data-')
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name) / 'settings.conf'
        self.clients = []
        self.services = []
        self.brokers = []
        self.service_logs = {}
        self.addCleanup(self.cleanup)

    def cleanup(self):
        for client in self.clients:
            client.disconnect()
            client.loop_stop()
        for process in self.services:
            if process.poll() is None:
                process.stdin.write('quit\n')
                process.stdin.flush()
                self.assertEqual(process.wait(timeout=8), 0)
            process.stdin.close()
            process.stdout.close()
        for process in self.brokers:
            process.terminate()
            process.wait(timeout=5)

    def until(self, condition, timeout=7):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            value = condition()
            if value:
                return value
            time.sleep(.025)
        self.fail('Timed out waiting for isolated MQTT fixture')

    def start_broker(self, port=None):
        port = port or free_port()
        process = subprocess.Popen([str(self.broker), str(port)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.brokers.append(process)
        self.until(lambda: listening(port))
        return port

    def start_service(self):
        log_path = Path(self.directory.name) / f'service-{len(self.services)}.log'
        with log_path.open('w') as log:
            process = subprocess.Popen([str(self.binary)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                stderr=log, text=True, bufsize=1,
                env=dict(os.environ, AQUAREA_SETTINGS_FILE=str(self.path)))
        self.service_logs[process.pid] = log_path
        self.services.append(process)
        return process

    def command(self, process, command='status'):
        process.stdin.write(command + '\n')
        process.stdin.flush()
        while line := process.stdout.readline():
            if line.startswith('STATE '):
                return json.loads(line[6:])
        self.fail('Service probe exited')

    def connect(self, port, topic='service_test/commands/#'):
        connected, subscribed = threading.Event(), threading.Event()
        messages = queue.Queue()
        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        client.on_connect = lambda c, u, f, r, p: connected.set() if not r.is_failure else None
        client.on_subscribe = lambda *args: subscribed.set()
        client.on_message = lambda c, u, message: messages.put(message)
        client.connect('127.0.0.1', port, 10)
        client.loop_start()
        self.clients.append(client)
        self.assertTrue(connected.wait(3))
        client.subscribe(topic)
        self.assertTrue(subscribed.wait(3))
        return client, messages

    def feedback(self, client, topic, value):
        client.publish('service_test/' + topic, value, qos=1, retain=True).wait_for_publish(3)

    def test_shared_tank_goal_and_independent_cv_from_master(self):
        external = self.start_broker()
        observer, commands = self.connect(external)
        for name, value in (("Operating_Mode_State", "3"), ("DHW_Temp", "54"),
                            ("DHW_Target_Temp", "47"), ("DHW_Heat_Delta", "-8"),
                            ("Heatpump_State", "1"), ("Defrosting_State", "0"),
                            ("ThreeWay_Valve_State", "0"), ("Compressor_Freq", "0")):
            self.feedback(observer, "main/" + name, value)
        self.path.with_suffix(".conf.mqtt").write_text(f"aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n")
        self.path.with_suffix(".conf.tank").write_text("aquarea-settings-v1\ntank_target=55\n")
        self.path.with_suffix(".conf.dhw").write_text("aquarea-settings-v1\ndhw_delay=1\n")
        first = self.start_service()
        self.until(lambda: self.command(first)["master"] and self.command(first)["live"])
        second = self.start_service()
        self.until(lambda: self.command(second)["master"] and not self.command(first)["master"])
        topic = "aquarea_panel/service_test/tank_target"
        _, goals = self.connect(external, topic)
        self.assertTrue(self.command(first, "tank_goal 56")["ok"])
        self.assertEqual(goals.get(timeout=3).payload, b"56")
        self.until(lambda: self.command(second)["tank_ui"] == 56)
        changed = commands.get(timeout=3)
        self.assertEqual(changed.payload, b"48")
        self.feedback(observer, "main/DHW_Target_Temp", "48")
        self.until(lambda: not self.command(second)["busy"])
        _, retained = self.connect(external, topic)
        self.assertTrue(retained.get(timeout=3).retain)
        self.assertTrue(self.command(first, "tank_goal 65")["ok"])
        message = commands.get(timeout=3)
        self.assertEqual((message.topic, message.payload, message.retain),
                         ("service_test/commands/SetDHWTemp", b"65", False))
        self.feedback(observer, "main/DHW_Target_Temp", "65")
        self.until(lambda: not self.command(second)["busy"])
        self.assertEqual(self.command(second)["tank_ui"], 65)
        self.assertTrue(self.command(second, "heating 4")["ok"])
        message = commands.get(timeout=3)
        self.assertEqual((message.topic, message.payload), ("service_test/commands/SetOperationMode", b"4"))
        self.feedback(observer, "main/Operating_Mode_State", "4")
        self.until(lambda: not self.command(second)["busy"])
        self.assertEqual(self.command(first)["tank_ui"], 65)
        self.assertTrue(self.command(first, "dhw 0")["ok"])
        message = commands.get(timeout=3)
        self.assertEqual((message.topic, message.payload), ("service_test/commands/SetOperationMode", b"0"))
        self.feedback(observer, "main/Operating_Mode_State", "0")
        self.until(lambda: not self.command(first)["busy"])
        self.assertTrue(self.command(first, "tank_goal 66")["ok"])
        self.until(lambda: self.command(second)["tank_ui"] == 66)
        time.sleep(.2)
        self.assertTrue(commands.empty(), "Externally disabled DHW must remain untouched")

    def test_tank_only_power_switches_preserve_cv_off(self):
        external = self.start_broker()
        observer, commands = self.connect(external)
        self.path.with_suffix(".conf.mqtt").write_text(f"aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n")
        for name, value in (("Operating_Mode_State", "3"), ("Heatpump_State", "1")):
            self.feedback(observer, "main/" + name, value)
        service = self.start_service()
        self.until(lambda: self.command(service)["master"] and self.command(service)["available"])
        self.assertTrue(self.command(service, "dhw 0")["ok"])
        message = commands.get(timeout=3)
        self.assertEqual((message.topic, message.payload), ("service_test/commands/SetHeatpump", b"0"))
        self.feedback(observer, "main/Heatpump_State", "0")
        self.until(lambda: not self.command(service)["busy"])
        self.assertTrue(self.command(service, "dhw 1")["ok"])
        message = commands.get(timeout=3)
        self.assertEqual((message.topic, message.payload), ("service_test/commands/SetHeatpump", b"1"))
        self.feedback(observer, "main/Heatpump_State", "1")
        self.until(lambda: not self.command(service)["busy"])
        self.assertTrue(commands.empty())

    def test_switching_closes_listener_and_preserves_receiving_and_commands(self):
        external = self.start_broker()
        observer, commands = self.connect(external)
        service = self.start_service()
        self.until(lambda: listening(self.local_port))
        self.assertTrue(self.command(service, f'external localhost:{external}')['ok'])
        self.until(lambda: not listening(self.local_port))
        self.until(lambda: self.command(service)['available'])
        self.feedback(observer, 'main/Main_Outlet_Temp', '33.5')
        self.feedback(observer, 'main/Quiet_Mode_Level', '0')
        self.until(lambda: self.command(service)['flow_known'])
        self.assertEqual(self.command(service)['flow'], 33.5)
        self.until(lambda: self.command(service, 'quiet 2')['ok'])
        self.assertEqual(commands.get(timeout=3).payload, b'2')
        self.feedback(observer, 'main/Quiet_Mode_Level', '2')
        self.until(lambda: not self.command(service)['busy'])
        self.assertIn('Confirmed', self.command(service)['message'])
        topic = 'thermostat/service_room/target_temperature'
        self.assertTrue(self.command(service, 'topic ' + topic)['ok'])
        self.command(service, 'target 225')
        _, values = self.connect(external, topic)
        message = values.get(timeout=3)
        self.assertEqual(message.payload, b'22.5')
        _, retained = self.connect(external, topic)
        message = retained.get(timeout=3)
        self.assertTrue(message.retain)
        time.sleep(.2)
        self.assertTrue(values.empty(), 'Targets must not echo')
        self.assertTrue(commands.empty(), 'No command replay')
        for _ in range(2):
            self.command(service, 'internal')
            self.until(lambda: listening(self.local_port))
            self.command(service, f'external localhost:{external}')
            self.until(lambda: not listening(self.local_port))
            self.until(lambda: self.command(service)['available'])
        self.assertTrue(commands.empty())

    def test_saved_external_mode_and_reconnect_never_start_internal_listener(self):
        external = free_port()
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n')
        service = self.start_service()
        time.sleep(.3)
        self.assertFalse(listening(self.local_port))
        self.assertFalse(self.command(service)['available'])
        self.start_broker(external)
        observer, commands = self.connect(external)
        self.until(lambda: self.command(service)['available'])
        self.feedback(observer, 'main/Main_Outlet_Temp', '31')
        self.until(lambda: self.command(service)['flow_known'])
        process = self.brokers.pop()
        process.terminate()
        process.wait(timeout=5)
        self.until(lambda: not self.command(service)['available'])
        self.assertFalse(self.command(service)['flow_known'])
        self.assertFalse(listening(self.local_port))
        self.start_broker(external)
        self.until(lambda: self.command(service)['available'])
        self.assertTrue(commands.empty())

    def test_offline_tank_edit_wins_over_retained_goal_on_connection(self):
        external = self.start_broker()
        topic = "aquarea_panel/service_test/tank_target"
        observer, goals = self.connect(external, topic)
        observer.publish(topic, "50", qos=1, retain=True).wait_for_publish(3)
        self.assertEqual(goals.get(timeout=3).payload, b"50")
        self.feedback(observer, "main/Main_Outlet_Temp", "32")
        self.path.with_suffix(".conf.mqtt").write_text(f"aquarea-settings-v1\nmqtt=external 127.0.0.1:{free_port()}\n")
        service = self.start_service()
        self.assertTrue(self.command(service, "tank_goal 61")["ok"])
        self.assertTrue(self.command(service, f"external 127.0.0.1:{external}")["ok"])
        self.assertEqual(goals.get(timeout=5).payload, b"61")
        self.assertEqual(self.command(service)["tank_ui"], 61)
        _, retained = self.connect(external, topic)
        self.assertEqual(retained.get(timeout=3).payload, b"61")
        observer.publish(topic, "59", qos=1, retain=True).wait_for_publish(3)
        self.until(lambda: self.command(service)["tank_ui"] == 59)

    def test_external_retained_sensor_and_target_feedback_never_echoes(self):
        external = self.start_broker()
        observer, messages = self.connect(external, '#')
        sensor, target = 'sensors/service_room/temperature', 'thermostat/service_room/target_temperature'
        for topic, value in [(sensor, '19.6'), (target, '21.5')]:
            observer.publish(topic, value, qos=1, retain=True).wait_for_publish(3)
            self.assertEqual(messages.get(timeout=3).payload, value.encode())
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n')
        self.path.with_suffix('.conf.room').write_text(f'aquarea-settings-v1\nroom_sensor={sensor}\n')
        self.path.with_suffix('.conf.listen').write_text(f'aquarea-settings-v1\ntarget_topic={target}\n')
        service = self.start_service()
        self.until(lambda: self.command(service)['room_known'] and self.command(service)['target_known'])
        state = self.command(service)
        self.assertEqual((state['room'], state['target']), (19.6, 21.5))
        self.assertFalse(listening(self.local_port))
        time.sleep(.2)
        while not messages.empty():
            self.assertEqual(messages.get_nowait().topic, 'aquarea_panel/service_test/cv_master',
                             'Receiving retained state must not echo or publish commands')

    def test_large_retained_startup_burst_does_not_trigger_reconnects(self):
        external = self.start_broker()
        publisher, commands = self.connect(external)
        # QoS 0 retained telemetry is delivered before the later subscription
        # acknowledgements. Hundreds of topics must not starve those ACKs.
        for i in range(300):
            publisher.publish(f'service_test/main/Unused_{i}', str(i), retain=True)
        self.feedback(publisher, 'main/Main_Outlet_Temp', '33.5')
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n')
        service = self.start_service()
        started = time.monotonic()
        self.until(lambda: self.command(service)['available'], timeout=7)
        self.assertLess(time.monotonic() - started, 3, 'Retained telemetry must drain promptly')
        state = self.command(service)
        self.assertTrue(state['flow_known'])
        self.assertEqual(state['flow'], 33.5)
        time.sleep(.2)
        log = self.service_logs[service.pid].read_text()
        self.assertEqual(log.count('Connecting to external MQTT broker'), 1)
        self.assertEqual(log.count('External MQTT subscriptions active'), 1)
        self.assertTrue(commands.empty(), 'Startup feedback must not create pump commands')

    def test_newest_panel_is_master_followers_keep_ui_controls_and_failover(self):
        external = self.start_broker()
        observer, commands = self.connect(external)
        self.feedback(observer, 'main/Operating_Mode_State', '4')
        self.feedback(observer, 'main/Heatpump_State', '1')
        self.feedback(observer, 'main/Quiet_Mode_Level', '0')
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n')
        first = self.start_service()
        self.until(lambda: self.command(first)['master'])
        first_id = self.command(first)['id']
        second = self.start_service()
        self.until(lambda: self.command(second)['master'] and not self.command(first)['master'])
        self.assertNotEqual(first_id, self.command(second)['id'])
        self.until(lambda: self.command(first)['owner'] == self.command(second)['id'])
        self.assertFalse(self.command(first, 'heating 3')['ok'], 'Follower must not switch CV')
        self.assertTrue(self.command(second, 'heating 3')['ok'])
        request = commands.get(timeout=3)
        self.assertEqual((request.topic, request.payload), ('service_test/commands/SetOperationMode', b'3'))
        self.feedback(observer, 'main/Operating_Mode_State', '3')
        self.until(lambda: not self.command(second)['busy'])
        self.assertTrue(self.command(first, 'quiet 2')['ok'], 'Follower UI controls stay usable')
        self.assertEqual(commands.get(timeout=3).payload, b'2')
        self.feedback(observer, 'main/Quiet_Mode_Level', '2')
        self.until(lambda: not self.command(first)['busy'])
        # A displaced ownership connection must not keep reconnecting and
        # stealing master status back from the newly started panel.
        time.sleep(3)
        self.assertTrue(self.command(second)['master'])
        self.assertFalse(self.command(first)['master'])
        self.assertTrue(commands.empty())
        second.terminate()
        second.wait(timeout=5)
        self.until(lambda: self.command(first)['master'], timeout=20)
        self.assertTrue(self.command(first, 'heating 4')['ok'])
        self.assertEqual(commands.get(timeout=3).payload, b'4')

    def test_automatic_room_control_only_publishes_from_current_master(self):
        external = self.start_broker()
        observer, commands = self.connect(external)
        for topic, value in [('Z1_Sensor_Settings', '0'), ('Operating_Mode_State', '4'), ('Heatpump_State', '1'),
                             ('Defrosting_State', '0'), ('Error', 'No error')]:
            self.feedback(observer, 'main/' + topic, value)
        sensor = 'sensors/service_room/temperature'
        observer.publish(sensor, '21', qos=1, retain=True).wait_for_publish(3)
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n')
        self.path.with_suffix('.conf.room').write_text(f'aquarea-settings-v1\nroom_sensor={sensor}\n')
        self.path.with_suffix('.conf.target').write_text('aquarea-settings-v1\nroom_target=200\n')
        first = self.start_service()
        self.until(lambda: self.command(first)['master'])
        self.assertEqual(commands.get(timeout=3).payload, b'3')
        self.feedback(observer, 'main/Operating_Mode_State', '3')
        self.until(lambda: not self.command(first)['busy'])
        second = self.start_service()
        self.until(lambda: self.command(second)['master'] and not self.command(first)['master'])
        observer.publish(sensor, '19', qos=1, retain=True).wait_for_publish(3)
        self.assertEqual(commands.get(timeout=3).payload, b'4')
        self.feedback(observer, 'main/Operating_Mode_State', '4')
        self.until(lambda: not self.command(second)['busy'])
        time.sleep(.2)
        self.assertTrue(commands.empty(), 'Follower must not duplicate automatic CV commands')
        command = 'TX COMMAND topic="service_test/commands/SetOperationMode"'
        self.assertEqual(self.service_logs[first.pid].read_text().count(command), 1)
        self.assertEqual(self.service_logs[second.pid].read_text().count(command), 1)

    def test_internal_thermostat_uses_only_zone_setpoints(self):
        external = self.start_broker()
        observer, commands = self.connect(external)
        for topic, value in (("Z1_Sensor_Settings", "2"), ("Z1_Heat_Request_Temp", "20"),
                             ("Operating_Mode_State", "4"), ("Heatpump_State", "1"), ("Defrosting_State", "0")):
            self.feedback(observer, "main/" + topic, value)
        sensor = "sensors/service_room/temperature"
        self.path.with_suffix(".conf.mqtt").write_text(f"aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n")
        self.path.with_suffix(".conf.room").write_text(f"aquarea-settings-v1\nroom_sensor={sensor}\n")
        self.path.with_suffix(".conf.target").write_text("aquarea-settings-v1\nroom_target=205\n")
        service = self.start_service()
        self.until(lambda: self.command(service)["master"])
        for temperature, expected in (("20.4", "23"), ("20.5", "19")):
            observer.publish(sensor, temperature, qos=1).wait_for_publish(3)
            message = commands.get(timeout=3)
            self.assertEqual((message.topic, message.payload, message.qos, message.retain),
                             ("service_test/commands/SetZ1HeatRequestTemperature", expected.encode(), 0, False))
            self.assertTrue(self.command(service)["busy"])
            self.feedback(observer, "main/Z1_Heat_Request_Temp", expected)
            self.until(lambda: "Confirmed" in self.command(service)["message"])
            self.assertEqual(self.command(service)["target"], 20.5)
        observer.publish(sensor, "20.6", qos=1).wait_for_publish(3)
        time.sleep(.3)
        self.assertTrue(commands.empty())

    def test_single_internal_panel_becomes_master_after_listener_is_ready(self):
        service = self.start_service()
        self.until(lambda: self.command(service)['master'], timeout=5)
        self.assertTrue(listening(self.local_port))

    def test_external_panel_can_take_over_from_the_shared_internal_broker_host(self):
        host = self.start_service()
        self.until(lambda: self.command(host)['master'], timeout=5)
        self.path.with_suffix('.conf.mqtt').write_text(
            f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{self.local_port}\n')
        follower = self.start_service()
        self.until(lambda: self.command(follower)['master'] and not self.command(host)['master'])
        self.assertFalse(self.command(host)['external'])
        self.assertTrue(self.command(follower)['external'])
        self.assertTrue(listening(self.local_port), 'Master handover must keep the shared broker running')

    def test_four_panels_settle_on_one_master_and_fail_over_without_fighting(self):
        external = self.start_broker()
        _, commands = self.connect(external)
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n')
        panels = []
        for _ in range(4):
            panel = self.start_service()
            self.until(lambda: self.command(panel)['master'])
            self.until(lambda: all(not self.command(old)['master'] for old in panels))
            panels.append(panel)
        panels[-1].terminate()
        panels[-1].wait(timeout=5)
        remaining = panels[:-1]
        self.until(lambda: sum(self.command(panel)['master'] for panel in remaining) == 1, timeout=20)
        time.sleep(1)
        winners = [panel for panel in remaining if self.command(panel)['master']]
        self.assertEqual(len(winners), 1)
        owner = self.command(winners[0])['id']
        time.sleep(3)
        self.assertEqual([self.command(panel)['id'] for panel in remaining if self.command(panel)['master']], [owner])
        self.assertTrue(commands.empty(), 'Election traffic must not issue heat-pump commands')

    def test_ownership_ack_stall_revokes_master_and_does_not_accumulate_heartbeats(self):
        external = self.start_broker()
        _, announcements = self.connect(external, 'aquarea_panel/service_test/cv_master')
        proxy = WireProxy(external)
        self.addCleanup(proxy.close)
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{proxy.port}\n')
        panel = self.start_service()
        self.until(lambda: self.command(panel)['master'])
        self.until(lambda: len(proxy.pairs) >= 2)
        # Telemetry is connection 0; the ownership connection is 1. Keep the
        # data client working while dropping all ownership acknowledgements.
        proxy.pairs[1]['mute'].set()
        while not announcements.empty():
            announcements.get_nowait()
        self.until(lambda: not self.command(panel)['master'], timeout=9)
        self.assertTrue(self.command(panel)['available'])
        online = 0
        while not announcements.empty():
            online += announcements.get_nowait().payload.startswith(b'online ')
        self.assertLessEqual(online, 1, 'Only one heartbeat may wait for PUBACK')

    def test_data_reconnect_does_not_preempt_a_healthy_newer_master(self):
        external = self.start_broker()
        proxy = WireProxy(external)
        self.addCleanup(proxy.close)
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{proxy.port}\n')
        first = self.start_service()
        self.until(lambda: self.command(first)['master'])
        self.path.with_suffix('.conf.mqtt').write_text(f'aquarea-settings-v1\nmqtt=external 127.0.0.1:{external}\n')
        second = self.start_service()
        self.until(lambda: self.command(second)['master'] and not self.command(first)['master'])
        proxy.pairs[0]['server'].shutdown(socket.SHUT_RDWR)
        self.until(lambda: len(proxy.pairs) >= 3)
        self.until(lambda: self.command(first)['available'])
        time.sleep(3)
        self.assertFalse(self.command(first)['master'])
        self.assertTrue(self.command(second)['master'])


if __name__ == '__main__':
    unittest.main()

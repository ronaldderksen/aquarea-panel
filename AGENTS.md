# Aquarea Panel — development guidelines

## Zone 1 internal thermostat — December 12, 2026

- Automatic room control requires known TOP111. Water (0) keeps the existing
  mode/power logic. Internal thermostat (2) uses only SetZ1HeatRequestTemperature
  on the master connection, with fresh matching MQTT TOP27 confirmation.
  External thermostat (1), thermistor (3) and unknown suspend automation.
- Compare the selected sensor with the unrounded effective UI target. Request
  ceil(target + 2) below it and ceil(target - 2) at equality or above. Never
  copy TOP27 into the UI target or use TOP33 as the selected MQTT sensor.
  Recheck demand and pump conditions before dispatch. Preserve manual controls.
- The 10–30 °C room range follows the heating limits in
  [the HeishaMon Home Assistant integration](https://github.com/kamaradclimber/heishamon-homeassistant/blob/main/custom_components/aquarea/climate.py).
  Reject missing or out-of-range feedback and computed values. Confirm the
  actual TOP27 semantics and limits on the installed model before relying on
  this behavior. Host simulations cannot establish pump compatibility.

## Control and settings review — December 12, 2026

- Configure HeishaMon before loading preferences on all platforms. Configuration
  clears the model, including its tank goal. Read room and tank state directly
  from their shared models instead of caching copies in settings snapshots.
- Only a confirmed automatic CV shutdown can authorize automatic power-on.
  Revoke that permission on MQTT session or master changes, loss of the known
  off state or a change away from heat-only mode. Manual Tank Off never grants it.
- Check autonomous tank writes at scheduling, queuing and dispatch, including
  restoring the UI goal with independent regulation disabled. Require a live
  session, DHW enabled, a known pump target, confirmed defrost Off and no known
  fault. Direct manual tank requests remain a separate API.
- Serialize the settings worker's tank revision read and save with local edits.
  Pending local goals win on reconnect. An external retained snapshot can arrive
  after subscription acknowledgement and the first local publication. Ignore
  that stale snapshot for this connection while accepting later live updates.
  Internal broker retain flags describe live writes, not subscription replay.
- Regression coverage includes tests/test_tank_control.py, tests/test_master.py,
  tests/test_settings.py and tests/test_mqtt_service.py. Host tests use isolated
  settings files and local brokers. They do not validate physical boards.

## Code review follow-up — December 11, 2026

- Removed the unused thermostat interaction option, redundant room snapshots,
  and the GUI's cached target integer. Target edits read the shared effective
  target directly, preserving MQTT selection and None/local-save semantics.
- Desktop application and adapter sources passed Clang static analysis. Host
  model, settings, control, GUI and broker tests do not validate physical boards.

## Saved HeishaMon address — December 10, 2026

- The home screen has two independent connection indicators: `MQTT connected`
  follows fresh incoming MQTT feedback, while `HeishaMon connected` follows a
  successful HTTP refresh. Each expires using the configured freshness interval.
  HTTP failure does not change MQTT status; MQTT Offline/broker failure does not
  change HTTP status. HTTP recovery must not clear the MQTT Offline gate.
  Track only transport timestamps/flags alongside the shared parameter model.
  Show pump faults separately below the title so both indicators stay visible.
- Heat pump details has an Installation settings section for the fetched zone 1
  sensor and MQTT heating mode/curve correction. The CV subtitle uses the fetched
  sensor. With confirmed water control and fresh weather-compensation feedback,
  its main readout shows received curve correction (K), with flow temperature
  still shown below it and the reported water target in the footer. Direct or
  unknown mode retains the flow readout. No commands were added.
- The user's latest decision explicitly permits hardcoded -5/+5 K correction
  bounds from the HeishaMon documentation, superseding the earlier requirement
  to read these bounds from the pump. Show `Min -5` / `Max +5` at the bottom
  left/right of the CV arc in correction mode, and scale the arc accordingly.
  The current offset and control mode still come from the shared live model.
  HeishaMon exposes no separate correction min/max readings; these are fixed
  documented bounds, not retrieved installation settings or curve endpoints.
- Read-only follow-up on heishamon.local (192.168.8.223) returned TOP111=0,
  TOP76=0 and TOP27=-4. The actual configured heating curve returned TOP29=52,
  TOP30=25, TOP31=15 and TOP32=-10 (water at cold/warm outside endpoints).
  These are curve points, not minimum/maximum allowable correction settings.

- Settings now has a shared auto-saving IP/hostname text field, Reload and a touch
  keyboard. Desktop also connects SDL keyboard input through an LVGL group.
- The latest user instruction supersedes the earlier installer-only HTTP scope:
  fetch all parameters used by the app on startup, address changes and Reload. Use `/json`
  to retrieve available readings together, ignoring unrelated values. Request
  missing used parameters individually through `/json?topic=TOP...` or XTOP.
  An absent extra-power block does not trigger six unsupported channel queries.
  Never change pump settings or enable topic groups. Keep the address screen
  general: no sensor result, read status or explanatory text; show only errors.
- `panel_heishamon.c` owns the single canonical topic/TOP definition registry
  and current-value model. MQTT and HTTP use the same scalar validation and
  value slots, exact uint32 counters, timestamps and expiry. Settings stores no
  parameter copies. JSON and temporary update batches exist only during reads.
  Installation sensor data also arrives through MQTT in the same model.
- `panel_settings.c` owns host validation, JSON parsing and the background
  worker. Load the address before GUI startup; start the worker after networking
  initialization. Empty disables reads. Re-fetch values with no update during
  the configured stale interval (default 360 s), batching multiple due values
  into one JSON request. A single due value uses its individual endpoint.
  Unsupported values have the same retry interval; network failures back off
  5–30 s. Reload forces a full refresh while retaining still-fresh live readings.
- Commit HTTP batches under the model mutex. Per-parameter revisions prevent a
  slow response overwriting newer MQTT data. Availability/host generations reject
  responses begun before Offline, configuration changes or transport loss.
  Concurrent mode/valve updates exclude HTTP power from the preceding cycle.
  HTTP mode/valve updates in the same fetch cycle must not exclude that cycle's
  individually fetched power values. Only MQTT revisions trigger this guard.
  Broker failure clears only MQTT-owned readings; fresh HTTP data can still work.
  HTTP reads recover independently but return HeishaMon's cached decoded data,
  not proof of a new heat-pump measurement or confirmation of a future command.
  No network calls or GUI mutations cross into the wrong thread.
- Log every GET URL before execution, and its status/failure and elapsed time
  afterwards, on all platforms. Do not log full JSON documents.
  Only a successful, readable JSON response can mark HTTP connected. All-404
  responses and queries skipped because MQTT refreshed the values cannot do so.
  Only 404 means an unsupported parameter; other HTTP errors use failure backoff.
- Platform adapters use ESP HTTP client/NVS on both firmware targets and
  libcurl/atomic private configuration files on desktop. HTTP is GET-only with
  redirects disabled, bounded body size (64 KiB), timeouts and cancellation.
  macOS resolves `.local` with the native Bonjour DNSService API, then passes
  the address to libcurl without changing the Host header. Linux uses system
  resolution; IDF uses lwIP mDNS queries. Confirm firmware resolution on hardware.
- Persist only the configured address, never fetched settings, logs or history.
  Desktop uses macOS Application Support or Linux XDG config. Tests must set
  `AQUAREA_SETTINGS_FILE` to an isolated temporary file.
  Reject embedded NUL, extra lines and oversized saved configuration instead of
  accepting a truncated hostname prefix. Validate integer/range constraints
  before JSON decimal formatting or float conversion can round invalid values.
- JSON uses cJSON 1.7.19 (IDF component revision ~2), pinned source/hash on
  desktop and manager-generated locks for IDF. Shared parsing rejects excessive
  nesting before calling cJSON. No firmware compilation was requested: both
  IDF profiles were reconfigured only to update dependency metadata.
- Preserve the existing esp_sccb_intf 1.0.0 (P4) and esp_lvgl_port 2.9.2 (S3)
  versions explicitly while resolving the new parser, avoiding unrelated upgrades.
- Test persistence, bulk/missing-value reads, stale-data fallback, MQTT/HTTP
  precedence, console requests, disabled state, errors and host-change races with
  `python3 tests/test_settings.py`. `tests/test_heishamon.py` additionally checks
  HTTP recovery, Offline races and power-cycle changes.
  `tests/test_heishamon_gui.py` covers editing/saving/reopening in both sizes.

## Project language

- Use English throughout the project, as requested by the user: documentation
  (including `README.md` and `AGENTS.md`), application UI, logs, error messages,
  configuration menus, scripts, source comments, and tests.
- Apply this rule to future additions and changes unless the user explicitly
  requests otherwise. Keep documentation examples consistent with the English UI
  and diagnostic messages. Preserve identifiers, commands, and source references.

## Final goal and user context

The user wants to build a **Panasonic Aquarea Smart Control Panel**: custom
firmware for a standalone touchscreen that monitors and controls the heat pump
through HeishaMon. The starting point is the project description the user pasted
from ChatGPT, supplemented by the later decisions below. Use these notes as
context in future sessions; later user instructions take precedence.

### Final decisions and changes to the original description

- Hardware: **Waveshare ESP32-P4-WIFI6-Touch-LCD-4B**, product number **31416**,
  4-inch IPS, **720 × 720**, capacitive touch, P4 main processor, and C6 Wi-Fi
  coprocessor. The previously mentioned **7B** was a mistake and has been replaced
  by the 4B. Also distinguish it from the separate 86-Panel-ETH-2RO variant.
- Added at the user's request on December 7, 2026: a build for the
  **ESP32-S3-Touch-LCD-4B**, product number **32052**, 480 × 480, 16 MB flash,
  8 MB PSRAM, and native Wi-Fi. Use the same application code. **The S3 now has OTA**
  (user decision, December 10, 2026), with rollback and a password-free upload page.
  An older USB-only S3 installation needs a full USB migration first.
  P4 build artifacts may be removed if needed,
  but this is not an instruction to remove P4 support.
- The panel must communicate with HeishaMon independently over Wi-Fi, without
  depending on Home Assistant, Homey, a Raspberry Pi, or an external server.
- The panel must contain its own **MQTT broker**, allowing HeishaMon to connect
  directly to it. Other MQTT clients must also be able to connect. An external
  broker is not required. The earlier proposal to use an external broker by
  default has been superseded by the supplied project description.
- **Version 1 has no local history, SD logging, or historical charts.** The user
  leaves history to **Homey**. The original request for microSD storage,
  aggregation, and charts over 1/6/24 hours and 7/30 days is deferred. Do not add
  these back as requirements for the first version. Homey remains supplementary,
  not a dependency for control.
- Custom firmware lives in the **standalone Git repository `aquarea-panel`**,
  alongside the other repositories under `${HOME}/Projects/git/esp32/`.
  The project does not need to remain part of Waveshare or ESP-Brookesia.
- The user first wanted a working sample as a starting point, without immediately
  developing the full thermostat application. The official Waveshare
  **LVGL benchmark example** was therefore copied. Brookesia has been investigated
  but is not currently used by this firmware; a launcher or app store is not an
  agreed requirement.
- **OTA is wanted and has been implemented without an OTA password**, at the
  user's explicit request. The initially added OTA password check and input field
  have been removed. Home network Wi-Fi credentials remain configurable.
- For firmware profiles, `build.sh` uses the ESP-IDF installation selected by `IDF_PATH`, or an
  `esp-idf` directory next to this project when `IDF_PATH` is unset. It sources
  that installation's `export.sh` and runs `idf.py build`. Do not depend on the
  maintainer's home directory or personal checkout layout.
- Keep README.md focused on users building firmware on Linux and macOS from a
  fresh checkout. Use plain English, explain setup and build steps, and keep
  internal architecture and development history in AGENTS.md.
- `./build.sh` or `./build.sh desktop` builds the desktop in `build/desktop/`
  without activating ESP-IDF. `./build.sh p4` builds the P4 in `build/p4/`;
  `./build.sh s3` builds the S3 in `build/s3/`. The IDF projects live in
  `targets/p4/` and `targets/s3/`, each with its own sdkconfig, dependency lock,
  and managed components. The P4 BSP and generated board configuration live under
  `targets/p4/components/`. The repository root contains only shared files and
  directories. Do not mix these configurations or use `set-target` to switch chips
  within the same build directory.
- `upload.sh [p4|s3] <ip-address|url>` uses curl to upload only the selected build
  (`build/p4/aquarea_panel.bin` or `build/s3/aquarea_panel_s3.bin`); omitted profile
  defaults to P4 for backward compatibility. **This script must not build firmware** or activate
  ESP-IDF. No automatic retries; check an uncertain outcome before trying again.

## Functional requirements for the final panel

- Create a modern, clear interface for the square display: current key readings
  on the dashboard, with details and settings on separate screens.
- Where available, show outdoor/room/flow/return temperatures, delta T, target
  flow temperature, actual/target tank temperature, water flow rate, compressor
  frequency, electrical and thermal power, and current COP.
- Show compressor, circulation pump, space heating, domestic hot water, and
  defrost status, connection status, and fault codes.
- Energy consumption and average COP were also part of the original request.
  Agree with the user how these fit into version 1; do not silently reintroduce
  the deferred local history feature.
- Provide controls for space heating and domestic hot water, heating curve
  correction from **-5 to +5**, target tank temperature, forced domestic hot water
  heating, and any other settings that are actually supported.
- Use the official HeishaMon MQTT topics and commands. Check which values are
  available and valid for each heat pump model, firmware, and configuration.
  Missing or invalid values must remain visibly unknown.
- After a change, verify that it was applied through **fresh feedback from the
  heat pump**. Sending an MQTT message is not confirmation.
- Room control and setpoint meanings must match the actual installation. The
  user has not yet supplied the exact Aquarea model, HeishaMon version, current
  control mode, zones, or available room temperature source.
- A settings menu is wanted for Wi-Fi, DHCP/static IP, MQTT configuration and
  authentication, HeishaMon topic prefix, brightness/dimming/display sleep,
  timezone/NTP server, measurement interval, firmware version, and system
  information. Removing the **OTA** password does not automatically remove the
  original requirement for configurable **MQTT** authentication.

## Architecture and reliability

- Prefer C/C++, ESP-IDF, FreeRTOS, LVGL, and existing open-source components.
  Investigate official Waveshare drivers and existing libraries before writing
  new infrastructure.
- Keep hardware/display/touch, Wi-Fi, broker/client, HeishaMon, data model, GUI,
  configuration, and OTA modular. NVS is for persistent settings.
- Espressif's Mosquitto port (`espressif/mosquitto`, in `esp-protocols`) is the
  embedded broker; ESP-MQTT remains a candidate for a future local client.
  Do not implement the MQTT protocol from scratch.
- The panel must run 24/7. Account for reconnects, timeouts, watchdogs, bounded
  memory use, resource cleanup, power loss, and stale or missing data. The heat
  pump must keep operating normally when the panel is off.
- Do not bypass heat pump protections or send unintended commands on startup,
  reconnect, or recovery. Align controls with the existing control strategy.
- Keep user setup and build instructions in README.md and internal development,
  architecture, and hardware notes in AGENTS.md, in English. Investigate an LVGL
  desktop simulator for the custom GUI; a simulator does not replace board validation.

## Recorded status — December 6, 2026

- Development on an Apple Silicon Mac with ESP-IDF **v6.1.1**, a working P4
  compiler, and an ESP-IDF Python environment created with Python **3.13**.
  The environment is activated per shell; the installed ESP-IDF environment does
  not need a permanent Python PATH change.
- The standalone baseline contains the copied Waveshare BSP, LVGL 9.3.0,
  LVGL adapter 0.6.3, and board package 0.3.9. Origins and licenses are in README.md.
- Firmware **0.2.0** contains the benchmark, P4/C6 Wi-Fi through ESP-Hosted 3.0.10
  and ESP-WiFi-Remote 1.6.5, a local HTTP upload page, and rollback startup checks.
  Without a configured Wi-Fi SSID, the graphical demo still works and OTA is
  unavailable.
- The OTA layout has two **8 MiB** application slots, otadata, NVS, and 7 MiB
  SPIFFS. First installation requires USB with the new bootloader/partition table.
  Normal OTA updates send only the application binary to the inactive slot.
- Uploads are bounded and fully validated before slot selection. Firmware
  confirmation waits for a working GUI heartbeat and, if Wi-Fi is configured,
  an IP address. Startup and rollback behavior is implemented in
  `main/panel_ota.c`; the upload flow is in `main/ota_upload.c`.
- ESP-IDF builds with and without dummy Wi-Fi settings have passed. Upload flow
  host tests, curl script tests, and Chrome tests with a simulated HTTP API have
  passed. **No physical board validation** has been performed; display/touch,
  C6 compatibility, real Wi-Fi/OTA, and rollback still need testing.
- The MQTT broker/client, HeishaMon integration, thermostat dashboard, and final
  settings menu have not yet been implemented. The current display is the benchmark.
- First local commit: `4a6c0ff` — `feat: initialize Aquarea Panel with local OTA updates`.
  Nothing was pushed or flashed to a device in that session.

## Addition — S3 build profile, December 7, 2026

- Both profiles use `main/main.c` and `main/panel_wifi.c`. `main/panel_ota.c`,
  `main/ota_upload.c`, and the upload page were initially P4-only. This restriction
  was superseded by the user's S3 OTA decision on December 10, 2026.
- S3 uses Waveshare BSP 2.0.0 and LVGL 9.5.0 from the official example. The P4
  retains its existing BSP and LVGL 9.3.0. Check both builds after shared GUI
  changes, because not every new LVGL API exists in both minor versions.
- The initial S3 layout had an 8 MiB factory application slot and 7 MiB SPIFFS,
  without OTA. Superseded by the December 10, 2026 OTA layout described below.
- The Xtensa tools for S3 have been added to the existing ESP-IDF installation.
  Both profiles compile with ESP-IDF 6.1.1. The S3 ELF has been checked: the
  shared application is present, OTA/HTTP server functions are absent, and
  rollback is disabled. Display, touch, power supply, and networking still need
  physical validation on both boards.

## Working agreements

- This is a standalone ESP-IDF project with P4 and S3 profiles for the Waveshare
  boards listed above. Use ESP-IDF v6.1.1; see README.md for build commands.
- The current baseline is the shared thermostat home screen with Wi-Fi, local HTTP OTA,
  and rollback. Add functionality within the user's request. The first product
  version will provide current readings and controls through HeishaMon, without
  history, SD logging, or historical charts.
- The intended product works independently with its own MQTT broker. Homey can
  supplement it and is not required for control.
- Before flashing, identify the actual chip revision, display variant, serial
  port, and existing configuration. The current profile selects P4 rev >=3.0.
  Do not flash, erase, write eFuses, or replace C6 firmware without an instruction
  to do so.
- Clearly distinguish compilation results, desktop tests, and physical board tests.
- Use existing drivers and components. Preserve the origins and licenses of the
  copied Waveshare BSP; change it only when necessary.
- Do not manually edit generated `targets/*/managed_components/`,
  `targets/p4/components/gen_bmgr_codes/`, `targets/*/dependencies.lock`, or build
  files. Let the tools generate them. Keep generated dependency locks in Git.
- Store reproducible configuration in sdkconfig.defaults files; do not commit
  passwords, local sdkconfig files, or build artifacts.
- Run firmware builds only after application code changes or substantial changes
  to the build environment, unless the user explicitly requests a build. Do not
  build for documentation, naming, formatting, comments, or other minor changes
  that do not affect the application or substantially change its build environment.
  Build only the affected profiles and avoid repeating successful builds without
  a new relevant change or unresolved failure.
- Preserve reasonable timeouts, reconnect behavior, bounded memory use, and
  resource cleanup.
- Do not bypass heat pump protections. Validate control commands and verify
  them through fresh status feedback.
- OTA writes only the inactive application slot and selects it only after full
  validation. As requested, OTA has no password. Preserve upload limits, abort
  paths, and startup confirmation. Check error paths with
  `python3 tests/test_ota_upload.py`.
- Do not add plan or report files unless requested.

## Desktop GUI target

- `targets/desktop/` is a standalone CMake project, independent of ESP-IDF.
  Build with `cmake -S targets/desktop -B build/desktop` and
  `cmake --build build/desktop --parallel`.
- Desktop and firmware call `main/panel_gui.c:panel_gui_start()` after their own
  display initialization. Keep future GUI code platform independent here;
  board initialization, Wi-Fi, and OTA remain outside it. Firmware calls this
  function while holding the BSP display lock.
- Desktop uses pinned upstream LVGL 9.3.0 and the SDL2 driver. SDL2 must be installed locally; never download SDL2 as part of this target.
  FetchContent dependencies stay in the ignored desktop build directory, separate from IDF
  managed components. Upstream licenses remain with those dependencies.
- `--p4` (default) previews 720 × 720; `--s3` previews 480 × 480, with the same
  desktop LVGL version. This is not a P4/S3 binary emulator and does not validate
  hardware, ESP-Hosted, networking, OTA, or the S3's LVGL 9.5.0 behavior.
- `--smoke-test` runs for three seconds and exits. Headless checks can use
  `SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software`.

## Thermostat home screen — December 10, 2026

- Replaced the benchmark entry point with a code-drawn CV/TANK home screen in
  `main/panel_gui.c`, shared by desktop, P4, and S3. Demo features and the LVGL
  performance overlay are disabled in defaults; preserve upstream LVGL sources.
- The 720 px design scales to the 480 px S3 display. Values remain unknown;
  there is no HeishaMon integration, fabricated state, or active heat pump control.
  CV currently labels flow temperature, not an assumed room temperature source.
- The gear opens a settings placeholder with a working return button. It does
  not persist settings yet. UI text remains English.
- Existing local sdkconfig files retain old LVGL selections: disable all
  `LV_BUILD_EXAMPLES`, `LV_BUILD_DEMOS`, all `LV_USE_DEMO_*` options and
  `LV_USE_PERF_MONITOR`, and enable Montserrat 32/48
  to match the updated defaults when retaining an existing configuration.
- Desktop `--screenshot output.bmp` saves the rendered window and exits, including
  with SDL's dummy video/software renderer for reviewing both screen sizes.

## Build preference — December 10, 2026

- Desktop builds may run automatically after relevant changes; they are quick.
  Run firmware builds only when the user explicitly requests them. Do not
  automatically build firmware after GUI edits. This overrides earlier
  instructions to build affected firmware profiles after application changes.

## Embedded MQTT broker — December 10, 2026

- Both IDF profiles depend on `espressif/mosquitto` pinned to `2.0.20~9`.
  `main/panel_mqtt.c` waits for `panel_wifi_state() == PANEL_WIFI_CONNECTED`,
  then runs one Mosquitto instance in an 8192-byte FreeRTOS task at priority 3.
- Listen on `0.0.0.0:1883`, TCP, no TLS and no authentication, as explicitly
  requested for this stage. Configurable MQTT authentication remains a future
  requirement. Desktop uses the same component and shared broker configuration.
- Keep the broker/listener alive across Wi-Fi reconnects. Never start multiple
  instances: upstream uses global state. No automatic retry after broker exit,
  because upstream early initialization failures can retain resources. Log the
  failure without rebooting the GUI; restarting the panel retries startup.
- This stage only routes messages between MQTT clients, including HeishaMon.
  No local MQTT client, HeishaMon parsing, GUI data updates, control commands,
  persistent MQTT database, or history has been added. Upstream retained data
  lives in RAM. The public port API does not expose packet/queue memory limits;
  account for this limitation before broadening use beyond a few local clients.
- Physical listener, reconnect, heap, and sustained-traffic validation on S3/P4
  are still required. Firmware builds run only on the user's explicit request.
- Host startup checks: `python3 tests/test_panel_mqtt.py`, after dependency
  resolution. They use the actual Mosquitto API header and mock Wi-Fi/tasks;
  they do not prove network interoperability or compile either firmware.

## Feature parity — December 10, 2026

- Desktop, P4, and S3 must provide the same application features. Share GUI,
  MQTT configuration, HeishaMon processing, and future control logic; isolate
  platform lifecycle and hardware access. Both firmware targets now support OTA
  and rollback. Desktop uses the host network, not emulated Wi-Fi or firmware OTA.
- `main/panel_mqtt_broker.c` owns the shared broker configuration/run/stop API.
  The existing `main/panel_mqtt.c` is its FreeRTOS/Wi-Fi lifecycle adapter.
  Desktop's `panel_mqtt_desktop.c` runs the same broker in a pthread and joins it
  on normal exit, window close, SIGINT, or SIGTERM. No independent MQTT daemon
  or external broker is required. Failure to bind logs an error without closing
  the GUI. Only one instance can own desktop port 1884 on the same host.
- Desktop fetches the published `espressif/mosquitto` 2.0.20~9 archive with a
  pinned SHA-256. Its native CMake adapter reuses the upstream source list,
  excludes IDF's libc overrides, and substitutes a POSIX monotonic clock and
  explicit unsupported-TLS functions (all targets currently use plain TCP).
  Native per-source symbol renames preserve upstream auth/deferred-mux wrappers
  without GNU ld --wrap, allowing the same design on Linux and macOS. Sources
  and licenses in fetched/managed components are not edited.
- Test real desktop routing/lifecycle with `python3 tests/test_desktop_mqtt.py`
  after building desktop and installing `paho-mqtt==2.1.0` in a test environment.
  Tests require a free local port 1884 and use SDL dummy video. They cover both
  display sizes, QoS 0/1, wildcard subscriptions, binary and retained payloads,
  Last Will, shutdown with live clients, occupied-port failure, and screenshot
  shutdown. These checks do not replace physical board validation.

## HeishaMon test publisher — December 10, 2026

- `scripts/heishamon_simulator.py` publishes retained sensor strings on official
  `panasonic_heat_pump/main/*` topics, with configurable host, port, prefix,
  interval, count/once, and heating/DHW/standby modes. `--dry-run` needs no Paho.
- It models a fictional one-zone, water-controlled, weather-compensated system
  with a DHW tank and legacy `main/*` power readings in watts (200 W steps).
  Do not treat its values or configuration as the user's actual installation.
  No extra-data-block topics, invented COP topic, or control commands are sent.
- Availability uses retained Online/Offline on `LWT`; normal exit publishes
  Offline and abrupt disconnect relies on the broker's Last Will. Dependencies
  are pinned in `scripts/requirements.txt`. Keep `.venv/` out of Git.
- Desktop MQTT integration tests also execute all three simulator modes, check
  retained readings/status and verify Last Will after killing the simulator.
- If the user already has desktop listening on port 1884, use
  `AQUAREA_TEST_MQTT_EXTERNAL=1` for the desktop test script. It runs only the
  simulator tests on unique prefixes and does not stop or restart that broker.

- Simulator connection failures and rejected connections must not terminate the
  publisher. Paho retries with 1–30 second backoff; the main loop waits until
  connected or explicitly stopped. Retry interrupted snapshots without advancing
  `--count`, and remain responsive to SIGINT/SIGTERM while disconnected.
- `tests/test_simulator_reconnect.py` uses a tiny native harness for the already
  built desktop Mosquitto library on an ephemeral port. It tests rejection then
  acceptance, broker absence beyond ten seconds, broker restart, and stopping
  while disconnected, without touching an existing listener or building firmware.

## Live HeishaMon readings — December 10, 2026

- `main/panel_heishamon.c` is a bounded, shared current-value model. Its exact
  topic/payload parser accepts only configured-prefix sensor/status topics and
  validates decimal values, ranges, enums and fault strings. No JSON, commands,
  or MQTT protocol implementation was added. Binary/NUL, overlong, non-finite,
  and invalid payloads invalidate their reading rather than preserving old data.
- `panel_mqtt_broker.c` calls the model from the public incoming-message callback.
  A shared pthread mutex serializes model updates and snapshot reads on all
  targets; no LVGL call is made from the MQTT worker. `panel_time.h` supplies
  monotonic milliseconds (ESP timer or POSIX clock). IDF requires pthread.
- The GUI refreshes snapshots once per second, including temperatures, targets,
  outdoor/flow/COP, compressor/power, operating state and fault code. CV means
  water flow temperature. Prefer Z1 water target; only fall back to main target
  when the three-way valve confirms space operation. Never reinterpret a curve
  correction or room target as a flow target.
- Prefix defaults to `panasonic_heat_pump`; per-reading expiry defaults to 360 s,
  longer than HeishaMon's default 300 s full-data republish interval. Firmware
  uses Kconfig AQUAREA_HEISHAMON_PREFIX / AQUAREA_HEISHAMON_STALE_SECONDS;
  desktop has --prefix / --stale-seconds. Settings UI remains a placeholder.
- Explicit incoming Offline invalidates readings; subsequent Online alone does
  not restore them. The broker port's public message callback skips generated
  Last Wills, so unexpected publisher loss is detected by expiry. No local
  subscriber/retained-state replay has been added. Broker exit invalidates state.
- COP selects heating/cooling/DHW power by reported mode and valve. Once any
  extra power topic is observed, never fall back to or combine legacy power.
  Require valid fresh power, a running compressor/power state, known non-defrost
  state, input >0, output >0, and power readings from the current mode/valve
  cycle. Allow a 2 s publication burst when checking transitions. Otherwise
  display unknown. This is instantaneous COP, not averaging or history.
- Test model parsing, timestamps, COP, concurrency with tests/test_heishamon.py;
  broker callback wiring with tests/test_panel_mqtt.py; and real LVGL updates,
  faults, Offline and settings in both sizes with tests/test_heishamon_gui.py.
  These are host tests, not firmware builds or physical-board validation.

## MQTT console logging

- The shared broker callback logs every incoming PUBLISH before prefix filtering,
  with escaped client/topic/payload, QoS, retain and original byte length.
  CONNECT callbacks accept anonymous clients and log only their client ID.
- Desktop logs to stderr; firmware uses ESP_LOGI with tag panel_mqtt. Logging
  uses bounded stack buffers: 128 payload bytes, 128 topic bytes, 64 client bytes,
  expanded at most fourfold for escaping. Truncation is explicitly marked.
  Never treat payloads as NUL-terminated strings or log credentials.
- This is console diagnostics, not disk/SD history or every MQTT control packet.
  Upstream's callback still omits broker-generated Wills. Existing broker logs
  report disconnects. Host callback tests cover binary payloads and truncation.

## Current counters and diagnostic details — December 10, 2026

- No history is wanted at this stage (reconfirmed explicitly). Keep only latest
  values in RAM. Read Operations_Hours, Operations_Counter and Room/DHW heater
  operation hours directly; do not increment, integrate, aggregate, or persist
  them. No energy counters were present in the user's capture; do not invent any.
- Counters use a separate validated uint32_t type, preserving exact integers,
  reported resets, real zero values, and per-value expiry/Offline invalidation.
- The list button beside Settings opens a live, scrollable details screen shared
  across targets: counters, return/delta T, pressure, controller sensor, control
  mode, curve shift and power source. It adds no SD/database/history facility.
- Controller sensor is explicitly Room_Thermostat_Temp, not confirmed room
  control. Do not map Z1_Temp to room temperature (51 °C in the actual capture).
  Curve correction requires Heating_Mode=0 and request in [-5,+5]; mode=1 is
  direct water control. Sensor sentinel values must remain unknown.
- Extra power blocks take precedence once actually observed and suppress legacy
  power readings. A legacy -200 is invalid, but an unsupported cooling channel
  alone must not falsely identify an extra-data model. Expose power source in
  details. COP may use on-change readings with different timestamps if both are
  fresh. On actual mode/valve change, exclude earlier-cycle power values, allowing
  2 s for one decoded publication burst. There is no power integration/history.

## S3 OTA migration — December 10, 2026

- The user explicitly superseded the previous S3 USB-only rule and requested
  OTA, exactly 1 MiB reserved data, and the largest possible alternating slots.
  S3 now uses ota_0/ota_1 of 0x770000 bytes (7.4375 MiB) at 0x20000/0x790000;
  storage is 1 MiB at 0xf00000 and ends at 16 MiB. Keep the existing NVS/PHY
  locations; add 8 KiB otadata at 0x10000. No factory slot is retained.
- Both IDF targets include the shared HTTP upload page, upload flow and startup
  confirmation supervisor. AQUAREA_OTA_ENABLED selects bootloader rollback on
  both targets, including existing local sdkconfig files. OTA remains password
  free. Header validation checks the target-specific chip ID and project name;
  status reports the correct application filename and exact slot capacity.
- A pre-OTA S3 installation requires a full USB flash of the newly generated
  bootloader, table, otadata initial image and application. Do not attempt to
  migrate partitions by uploading only an application image. Do not flash or
  erase a board without explicit authorization. Reserved SPIFFS remains unused,
  with no history, SD logging or database added.
- upload.sh accepts an explicit p4/s3 profile; its original address-only form
  still selects P4. Never build inside upload.sh, guess another profile, or
  automatically retry an upload after an uncertain result.
- The user explicitly requested the S3 validation build. It passed with IDF
  6.1.1: application 1,275,584 bytes; both generated application and bootloader
  configs have rollback enabled, AQUAREA_OTA_ENABLED is active, and flash args
  include otadata at 0x10000 and application at 0x20000. No board was flashed;
  real Wi-Fi upload/rollback still need physical validation.
- Check layouts without compiling via tests/test_partitions.py (uses IDF's
  official CSV/binary parser). Upload flow host tests run with
  `HOST_CC=clang python3 tests/test_ota_upload.py` on this host because the default
  compiler's sanitizer runtime is unavailable; upload script tests use a local
  HTTP stub and verify profile selection, no build, no fallback and no retries.

## Session handoff — December 10, 2026

### Current repository and working preferences

- Latest implementation commit: `0dbdee9` (`feat: integrate HeishaMon MQTT
  telemetry and enable S3 OTA`); previous desktop/UI commit: `2cabe54`.
  Neither commit was pushed in this session. The working tree was clean before
  this handoff note. Do not infer that the user flashed any generated image.
- The user communicates in Dutch; all repository content/UI/logs remain English.
  Work autonomously within the requested scope. Do not start firmware builds
  automatically; desktop builds after relevant changes are allowed. The S3 OTA
  build was explicitly requested and passed, as recorded above.
- Feature parity is required across desktop/P4/S3 for application behavior.
  Firmware OTA is now enabled on both boards; desktop uses native networking.
  No local history, charting, SD/database logging or energy integration is wanted.
  Lifetime counters are read-only totals received from the pump, not accumulated
  locally. MQTT and OTA authentication are currently disabled by explicit request.
- The custom thermostat currently monitors only. It sends no heat pump commands.
  Settings are still a placeholder; future controls must validate supported
  meanings against this installation and confirm changes through fresh feedback.

### Real HeishaMon capture (not simulator data)

- At the user's request, desktop ran from **16:29:41 to 16:39:51 CET** on
  December 10, 2026 and shut down normally (result 0) after 610 seconds.
- Local capture: `build/logs/desktop-mqtt-20261210-162941.log` (1,112 lines,
  182 distinct published topics). This is an ignored local build artifact, not
  available from a fresh checkout. Preserve it if present; it was explicitly
  requested as a diagnostic capture, not an ongoing history feature.
- MQTT client `HeishaMon` connected from `192.168.8.223`, using prefix
  `panasonic_heat_pump`. Do not assume its DHCP address is permanent.
- Latest received observations (not necessarily simultaneous):
  - Main outlet 51 °C, inlet 47.25 °C; difference 3.75 K.
  - Tank 52 °C, tank target 55 °C; outdoor 10 °C.
  - Flow 9.80 l/min, water pressure 1.66 bar, compressor 35 Hz.
  - Extra DHW electrical/thermal power 1,256/2,556 W (indicative instantaneous
    ratio about 2.0, not an average or a synchronized performance measurement).
  - Operations_Hours 622; Operations_Counter 445; room/DHW heater hours both 0.
  - Error `No error`; Defrosting_State 0; Heatpump_State 1.
- Actual `extra/*_Power_*_Extra` topics are present. Legacy main heating/cooling/
  DHW power topics report -200 and must not be used. No energy-total topics were
  present in this capture; do not infer energy counters from instantaneous power.
- Unused sensor fields reported 127, -128 or -78. In particular,
  Second_Room_Thermostat_Temp alternated between invalid 127 and -128. Z1_Temp
  rose from 45 to 51 °C; do not label it as room temperature.
- `stats` payloads are 281–282 bytes and were truncated by the 128-byte console
  preview. The log does not contain a complete stats JSON object; do not try to
  recover missing fields from it. Live callbacks still receive the full payload.

### Heating strategy: confirmed versus unknown

The user's latest question was whether the pump uses a room thermostat or an
offset. The answer is **weather compensation with zone-1 offset -5 is confirmed;
room thermostat involvement is not determined**. These are separate settings,
not mutually exclusive alternatives.

Confirmed in two full-data publications:

| Topic (under `panasonic_heat_pump/main/`) | Value | Interpretation |
| --- | --- | --- |
| `Heating_Mode` | `0` | Weather-compensated heating curve |
| `Z1_Heat_Request_Temp` | `-5` | Zone-1 curve correction -5 K, not a room setpoint |
| `Z1_Water_Target_Temp` | `26` | Reported zone-1 target water temperature, °C |
| `Zones_State` | `0` | Zone 1 selected |
| `Z1_Active` / `Z2_Active` | `1` / `0` | Zone 1 active, zone 2 inactive |
| `Operating_Mode_State` | `4` | Heating + DHW enabled |
| `ThreeWay_Valve_State` | `1` | DHW routing during the capture |
| `External_Control` / `External_Heat_Cool_Control` | `0` / `0` | Reported external-control flags; not proof of room sensor selection |

- `Room_Thermostat_Temp` was 19–20 °C. Receiving that reading does **not** prove
  the controller uses it to regulate room temperature. The UI therefore calls
  it **Controller sensor** rather than a confirmed room-control temperature.
- `Z1_Sensor_Settings` and `Z2_Sensor_Settings` were **absent**, not zero. To
  establish room thermostat involvement, obtain the configured zone sensor type:
  `0` = water, `1` = external thermostat, `2` = internal thermostat,
  `3` = thermistor. Verify the actual installation/control configuration too.
- `Main_Target_Temp` was 75 °C while the three-way valve indicated DHW. Do not
  present that as the CV zone target or a room setpoint; Z1_Water_Target_Temp
  supplied the distinct 26 °C zone value.
- The exact physical Aquarea model and HeishaMon firmware version remain
  unconfirmed. A raw Heat_Pump_Model value was published, but has not been
  decoded/validated against the physical model. Do not silently assume one.
- Topic meanings were checked against the official HeishaMon MQTT reference:
  https://github.com/Egyras/HeishaMon/blob/master/MQTT-Topics.md
  The adjacent `../HeishaMon` checkout also contains the topic definitions and
  decoders, but may be absent on another machine.

### Validation and useful next steps

- Desktop broker/data/UI integration has passed native tests, including both
  screen sizes, invalid/stale/offline values, exact counters, extra-versus-legacy
  power, on-change COP, settings/details navigation, and simulator reconnects.
- S3 firmware with the latest OTA layout compiled successfully: 1,275,584 bytes
  in each 7,798,784-byte slot. Compiled image chip ID is 0x9 (S3), appended hash
  enabled. OTA/HTTP/rollback functions are linked; generated bootloader and app
  configurations enable rollback. P4 was not rebuilt for this latest OTA change.
  No firmware was flashed or physically tested by this agent.
- New S3 layout needs a **full USB installation first**. Existing USB-only S3
  firmware cannot migrate its partition layout by uploading an app binary.
  Physical display/touch, networking, upload, restart and rollback still require
  board validation. Do not flash/erase/change eFuses without explicit instruction.
- For a follow-up on room regulation, first obtain Z1_Sensor_Settings and the
  actual control configuration. Do not implement room-temperature controls from
  the existing capture alone. Offset -5 is already the lower agreed curve-shift
  limit; it is a reported setting, not a request to change it.

## Desktop MQTT listener — December 11, 2026

- Desktop listens on port 1884 by default; firmware keeps port 1883.
- Desktop MQTT tests use port 1884, including external-broker mode.

## MQTT forwarding removed — December 11, 2026

- At the user's request, desktop MQTT forwarding has been removed completely, including its command-line options, outgoing client library and dedicated tests.
- Preserve the local MQTT broker; desktop listens on 1884 and firmware on 1883.

## Review fixes — December 11, 2026

- Firmware NVS address loading validates the returned length, final terminator,
  embedded NULs and line breaks before normalization. Run
  `python3 tests/test_settings_esp.py` for host stub coverage of the actual adapter;
  this does not build firmware or validate NVS on a board.
- Unsupported HTTP responses obey the same availability-generation guard as
  successful readings, so an old 404 cannot suppress reads after a newer Online.
- Reinitializing the GUI replaces its screen-deletion callback instead of
  accumulating callbacks. The unused legacy P4 `component.mk` was removed;
  both profiles use the shared CMake application registration.
- Linux honors an absolute `XDG_CONFIG_HOME` even when `HOME` is unset; only
  the fallback path requires `HOME`. Settings tests cover save and reload here.

## External room temperature — December 11, 2026

- Settings discovers up to 16 valid `sensors/+/temperature` topics from incoming
  publications on the panel's own MQTT broker. Only one nonempty location level
  matches. Choose a topic or None, then Save. A saved topic stays selectable even
  before its publisher reconnects. Discovery updates while Settings is open.
- The shared mutex-protected current-value model accepts finite decimal room
  temperatures from -50 to +60 °C. Invalid, empty or binary readings invalidate
  the value. Room readings have no time expiry, as explicitly requested: sensors
  may publish only when their temperature changes. Broker loss invalidates room
  readings; HeishaMon Offline does not. Room data does not mark pump feedback live.
- The home screen displays the chosen external measurement as `Room ... °C`;
  it does not change CV meanings, pump settings or send commands. No fallback to
  the Panasonic controller sensor is implied by an unavailable external reading.
- Persist only the selected topic: NVS `room_sensor` on firmware and an atomic
  private `settings.conf.room` companion on desktop (also follows the isolated
  `AQUAREA_SETTINGS_FILE` override). Never persist temperatures or discovery data.
- Host model, settings, NVS adapter, callback and both-size GUI tests cover this
  feature. Firmware compilation and physical validation were not requested.

## Settings layout and leaving with changes — December 11, 2026

- Settings places Reload readings with the HeishaMon address and keeps the
  shared Save / Back to home actions below all fields. Reload refreshes readings
  for the saved address and does not discard edits.
- Back compares the edited address and selected room topic with saved settings.
  Unsaved changes offer Save and leave, Discard changes, or Keep editing.
  Invalid inputs or storage failures keep Settings open. Reverted edits and
  newly discovered topics alone do not trigger the question.
- Both-size desktop GUI tests cover saving both fields, each confirmation path,
  sensor-only edits, discarded drafts, reverted edits, and invalid save attempts.

## Room sensor in CV — December 11, 2026

- A selected external room sensor supplies the CV main readout, labelled ROOM
  and Room temperature, with flow below and Water target explicitly labelled.
  Missing/invalid room feedback stays unknown rather than falling back to flow.
  The correction bounds are hidden in room display mode. Without a selected room
  sensor, the existing flow/curve display applies. This changes presentation only;
  it does not switch pump control modes or add room-temperature commands.

## Expanded CV and local room target — December 11, 2026

- Tapping CV opens a larger view that covers the dashboard and tank. It keeps
  the live CV readout and flow temperature, and offers a local room target in
  half-degree steps from 5 to 35 °C, Save and Back. These are local preference
  bounds, not retrieved or asserted heat-pump command limits.
- A previously unset target starts as an unsaved 20 °C proposal. Only Save
  persists it and immediately returns to the dashboard on success; a failed save
  keeps the view open. Returning with changes offers save/discard/continue editing.
  The target is a local preference only; no pump commands or control loop exist.
- Persist integer tenths via NVS room_target or the atomic desktop .target
  settings companion. Loaded values must be valid half-degree steps in range;
  a missing or malformed target stays unset. No measurements/history are saved.

## CV shows room temperatures only — December 11, 2026

- Latest user decision supersedes flow/curve presentation in CV: both compact
  and expanded CV show only the selected external room temperature and the saved
  local room target. No sensor means unknown; no water-temperature fallback.
- Flow and reported water target moved to the scrollable heat-pump details.
  The tank retains its own water temperatures. Internal readings, curve feedback,
  pump control strategy and MQTT/HTTP processing remain unchanged.

## Room target listen topic — December 11, 2026

- Settings separately discovers up to 16 `thermostat/+/target_temperature`
  topics received by the panel broker. Save persists the selected listen topic
  or None (NVS target_topic; desktop atomic .listen companion). Unsaved topic
  choices participate in the leave-confirmation dialog.
- Incoming selected targets accept decimal Celsius in [5,35] at 0.1 °C precision,
  without expiry. They update compact CV and a clean expanded editor. An unsaved
  edit stays intact and reports an external change; the dashboard still follows
  the incoming value. Local Save replaces the active target until a new message.
- Invalid selected payloads or broker failure invalidate the received target;
  other topics and HeishaMon Offline do not. None uses the saved local target.
  Only local Save persists a target value; incoming readings stay in RAM.
- This is receive-only and adds no outgoing MQTT or heat-pump command. On a
  new broker process, publishers must publish again (normally with retain);
  discovery follows incoming publications and does not query another broker.
- Local target storage accepts integer tenths; +/- still changes by 0.5 °C.
  Host model, callback, settings persistence and both-size GUI tests cover it.

## Immediate CV target adjustments — December 11, 2026

- The expanded CV view applies and persists each +/- adjustment immediately,
  updating both views. Save and the CV leave-confirmation dialog are removed;
  Back closes directly. Storage failures show an error and retain the active value.
- Incoming values on the selected room-target listen topic continue to update
  the expanded view, including after a local adjustment. Each click uses the
  latest received target. The target remains a local preference; no outgoing
  MQTT or heat-pump command was added. Settings keeps its existing Save workflow.
- Expanded CV uses the compact CV's room-temperature subtitle, reading, unit,
  operating status and target, with matching ring styling, range, value and
  unknown-state visibility. It does not introduce additional measurements.

## CV controls and matching left card — December 11, 2026

- Expanded CV reuses the dashboard thermostat card constructor on the left,
  including its icon, typography, ring, status and target footer. All controls
  appear in a scrollable column on the right, with immediate actions and no Save.
- Use Panasonic names: Comfort / Efficiency (Heating_Control TOP139), Powerful
  (TOP17: Off or 30/60/90 minutes), Quiet (TOP18: Off or levels 1/2/3). Do not
  invent Eco temperature presets. These are separate settings, not exclusive modes.
- Space heating On/Off switches Heat+DHW (4) and DHW-only (3), preserving tank
  operation. Disable it in other operating modes instead of changing cooling,
  auto, zones or the whole heat pump implicitly. Curve shift uses -5..+5 K only
  with confirmed water sensor and weather compensation. The room target retains
  its existing local-preference meaning; it does not regulate the heat pump.
- The user now explicitly requests pump controls, superseding the read-only
  restriction for these actions. Use the documented HeishaMon HTTP command API
  from the existing background worker, keeping network operations off the GUI.
  Commands use the saved HeishaMon address and are not MQTT publications.
- Permit one explicit request at a time, require fresh MQTT connectivity and
  valid supported feedback, bound command values, and never retry or persist
  commands. New host/availability generations cancel pending requests. Sending
  or HTTP 200 is not confirmation: require newer matching MQTT feedback for the
  affected parameter, with a 15-second confirmation deadline. Cached HTTP JSON
  cannot confirm a write. No command runs on startup/reconnect/reload.
- The canonical model includes these three additional readings in the normal
  bulk/missing/stale HTTP refresh. Command HTTP responses do not mark the HTTP
  reading connection as healthy. Host tests use a local fake HeishaMon only;
  hardware command acceptance and firmware builds have not been validated.


## Fixed CV control layout — December 11, 2026

- The latest layout request supersedes matching the dashboard widget and the
  scrollable right column. Expanded CV uses a fixed square layout: room readout
  and target/heating controls above, Powerful and Quiet below, then curve shift.
  Every control stays visible at 720 and 480 px; no CV container scrolls.
- Remove the duplicate page-level CV heading. Keep CV only inside the temperature
  card and use a muted Back text action. Preserve live data and command behavior.
- GUI tests check all clickable objects fit both the screen and their parent
  without scrolling, plus the shared live values. The HTTP test waits for a
  completed successful refresh before stopping its worker, rather than cancelling
  the refresh immediately after the sensor value has been committed.


## Target buttons beneath CV arcs — December 11, 2026

- Both dashboard CV and expanded CV place room-target minus/plus buttons below
  the arc ends. Expanded CV no longer repeats those buttons in the right column.
  Keep all zoom controls visible without scrolling at both display sizes.
- Both pairs use the same immediate local-target adjustment and latest live
  target. Dashboard button taps do not open zoom. Storage failures retain the
  active value and show an error; no heat-pump command semantics have changed.


## Local MQTT commands — December 11, 2026

- The latest user instruction supersedes HTTP commands. Remove every HTTP
  command path; preserve the existing JSON startup/Reload/missing/stale reads.
  Controls do not require a saved HTTP address or a running settings worker.
- `panel_control.c` owns the bounded current request, validation and confirmation.
  GUI requests are processed from the local broker thread through the pinned
  Mosquitto public publish API. Publish once to the configured prefix's
  `commands/Set...` topic, QoS 0, non-retained, without retries or persistence.
  Require newer matching MQTT feedback, with the existing 15-second deadline
  and availability-generation guard. Broker exit cancels the request.
- `panel_mqtt_tick.c` replaces the port's empty plugin tick hook through GNU
  wrapping on IDF and per-source symbol renames on desktop. Compile the pinned
  upstream `plugin_public.c` unchanged; rename its duplicate username accessor
  to preserve the port's existing definition. All broker API calls stay on the
  broker thread. Do not edit managed or downloaded dependency sources.
- The panel has no proxy/remote-broker awareness. An external bridge may route
  its locally published commands to HeishaMon; standalone direct connections
  use exactly the same application code. The local room target remains a local
  preference, with no pump command or temperature control loop added.
- Test real local command routing, prefixes, validation, fresh confirmation,
  timeout/no retries, Offline races, non-retention and MQTT 5 No Local with
  `python3 tests/test_panel_control.py` after building desktop and installing
  the pinned Paho test dependency. It uses an isolated port, fake pump feedback,
  and no HTTP adapter, proxy or real heat pump. Firmware builds remain opt-in.


## MQTT request cancellation fix — December 11, 2026

- Command requests use a separate MQTT generation, changed only by model/prefix
  configuration, explicit Offline or broker loss. Repeated LWT Online and HTTP
  host/reset operations must not cancel an otherwise valid MQTT request.
- Keep the existing availability revision for HTTP response race protection;
  its semantics remain unchanged. No extra parameter values are cached.
- Cancellation messages distinguish MQTT session changes, unavailable MQTT
  feedback and unavailable/changed control settings. Timeout still means no
  fresh confirmation; commands are never resent automatically.
- The real local broker control test reproduces repeated Online and HTTP reset
  during pending requests, then confirms them with new MQTT feedback. Explicit
  Offline/Online races must still cancel. No live pump commands are used.


## MQTT code review — December 11, 2026

- A request for an already active, fresh supported setting is now a no-op:
  report "Already set; no command sent" instead of publishing and waiting for
  an on-change reading that may never arrive. All real changes still require
  fresh matching feedback. Tests verify no MQTT publication for active settings.
- Outgoing command diagnostics now use the same bounded escaping as incoming
  publications. The panel has no receive-to-publish relay or automatic command
  retry; simulator output is sensor/status only, not a command echo.
- The separate homey-graphs proxy review found/rejected duplicate target routes,
  and documented remaining retained-command replay and MQTT 3 fallback risks.
  The normal distinct MQTT 5 topology passed routing tests, including both
  destinations together. Do not infer this validates arbitrary proxy topology.


## Automatic room-temperature control — December 11, 2026

- The latest user instruction supersedes the local-target-only / no automatic
  control limitation: above the effective room target request Space heating Off
  (SetOperationMode=3, DHW-only); below request On (4, Heat+DHW). Equality holds
  the present state. No additional temperature hysteresis or delay was requested.
  The user deferred the tank-reheating side effect of mode changes; preserve it
  rather than adding an unverified workaround or changing tank settings.
- The selected external room sensor and the exact same effective target shown
  by the GUI feed a compact atomic model snapshot. Restore the saved local target
  into that model on settings load without overriding a selected MQTT target.
  MQTT target feedback and local edits retain their previous precedence. Only
  the local target preference is persisted, never temperatures or control history.
- The existing broker thread evaluates automatic demand. Require valid room and
  target, fresh MQTT connectivity, a known mode 3/4, known pump power On, known
  non-defrost state and no reported fault. Missing/invalid inputs suspend control;
  the existing explicit no-expiry policy for room sensors remains unchanged.
- Permit one attempt per above/below demand, target/sensor configuration and
  MQTT generation. Feedback or repeated same-side readings never retransmit an
  attempted request after failure. Equality holds the current state. If current
  mode already matches the demand, emit nothing; later mode feedback may reveal
  that the still-unattempted demand needs its first correction. Serialize pending
  requests and apply changed demand only after confirmation/cancellation/timeout.
- Manual CV On/Off buttons are disabled while automatic control has valid
  operating conditions, with current operating state shown in both CV views. Target +/- and other
  supported controls remain available. Broker shutdown and actual Offline still
  cancel requests; repeated Online and HTTP reset do not. New valid state after
  reconnection may generate a fresh demand request; no old command is replayed.
- Tests cover strict comparison/equality, saved and MQTT targets, invalid input,
  pump-off/defrost/fault/unsupported-mode guards, no repeated attempts, and room
  changes during pending requests, using only an isolated local broker. Model,
  settings and both-size GUI tests cover effective target parity and control UI.
  Do not build firmware, restart the user's app or send live pump commands unless
  requested. This feature has no physical-board or real-pump validation yet.


## Curve-shift edits during requests — December 11, 2026

- Curve +/- remains usable while a request is pending, subject to valid water/
  weather-compensation feedback and the documented -5/+5 K bounds. Snapshot
  curve_target exposes the last requested editor value; relative clicks are
  accumulated atomically against it rather than stale received feedback.
- Keep one latest pending curve edit in RAM. The first idle edit queues normally;
  subsequent edits settle for 400 ms. Send the final value once, including when
  it equals older received feedback or the user returns to the initial value.
  A settled curve edit supersedes an older pending curve request, and only newer
  matching feedback can confirm the final request. Other commands finish before
  the buffered final curve value is queued. Every follow-up requires a new user
  edit; feedback alone never creates repeat commands.
- UI shows the received curve and `set` target separately. Old/intermediate
  feedback cannot overwrite the editor or confirm the final value. Bounds use
  the editor value, so only the relevant boundary button becomes disabled.
- Broker stop, MQTT generation changes and unsupported control modes discard
  pending edits. Never persist or replay the buffer after reconnection.
- The isolated real-broker test covers accumulated bursts, late feedback, final
  superseding without prior confirmation, returning to the original value,
  buffering during another action, bounds and Offline cancellation. Both-size
  GUI tests cover enabled buttons while busy and requested-value rendering.


## Shared room target topic — December 11, 2026

- Settings now labels the field Room target topic, dropping Listen. Preserve
  existing target_topic NVS and desktop .listen storage for compatibility.
- Successful local room-target saves stage one latest outbound state value on
  the selected thermostat/+/target_temperature topic. None keeps edits local.
  The existing broker thread consumes it and publishes decimal Celsius with
  QoS 0 and retain=true. Pump command publication remains retain=false.
- The model owns the pending local edit and updates its target discovery value.
  Incoming target publications never stage outbound state, and a newer incoming
  selected value cancels an unsent local edit. Topic changes and broker loss
  discard pending publications. Startup loads and choosing a topic do not publish.
  Latest incoming/local values retain their established precedence; no history
  or additional persistent values are added. Retained state lives in broker RAM.
- homey-graphs returns thermostat/+/target_temperature from both panel bridges.
  Per-destination TARGETS flags default to the corresponding COMMANDS flag, with
  an explicit override available. The panel still only knows its local broker.
- Model and real local-broker tests cover local publication, decimal precision,
  retained replay for new subscribers, coalescing, topic changes, incoming-value
  precedence, Offline cleanup and absence of MQTT echoes. Proxy tests cover both
  panel targets and propagation to the central broker without a loop. Existing
  services are not restarted automatically.

## Internal or external MQTT — December 12, 2026

- Settings > MQTT chooses the internal listener or an external plain-TCP broker.
  External mode requires a validated hostname/IP with optional port (default
  1883). Save persists one mode/address record (.mqtt on desktop, mqtt in NVS).
  A corrupt record leaves MQTT disabled in external mode until repaired; never
  silently enable the internal listener. Missing configuration defaults internal.
- panel_mqtt_service.c owns serialized runtime switching. Join the old broker
  before starting the external client, and destroy that client before returning
  to internal mode. Normal stops permit later broker restart; initialization
  failures still require an application restart before retrying that listener.
  No existing service or application is restarted to deploy source changes.
- Desktop uses a private, hidden-symbol libmosquitto client from the same pinned
  archive as the broker. Keep it isolated: client and broker have overlapping
  symbols and incompatible struct layouts. P4/S3 use espressif/mqtt 1.1.0;
  dependency locks were regenerated by IDF reconfigure, without firmware builds.
- External subscriptions cover configured-prefix main/#, extra/# and LWT plus
  sensors/+/temperature and thermostat/+/target_temperature. It is a client,
  never a bridge. Both transports use the existing shared model and controller.
  Fresh feedback requirements, command QoS 0/retain=false and retained explicit
  room target edits remain unchanged. No received value is echoed.
- A settings revision gates outgoing publications and invalidates MQTT data on
  mode/address changes. External loss destroys the client and queued packets;
  reconnect uses a new clean session with 1–30 s backoff. Controls become
  available only after all six subscriptions succeed. ESP fragmented input is
  bounded and oversized readings become unknown. Network and GUI threads stay
  separate. macOS .local resolution uses native Bonjour with a bounded wait.
- tests/test_mqtt_service.py uses isolated real brokers to check listener closure,
  repeated mode changes, external command confirmation, retained room targets,
  receiving retained sensors/targets without echo, saved startup and reconnect.
  tests/test_mqtt_client_esp.py checks the firmware adapter with host stubs and
  sanitizers. Settings and GUI tests cover validation, persistence, discarding
  changes and both display sizes. Hardware validation is still required.

## External MQTT retained startup fix — December 12, 2026

- A real log showed repeated retained snapshots and five connection attempts,
  with no outgoing commands or targets. The desktop client reads QoS 0 packets
  individually; the service's extra 50 ms sleep per packet let retained main/#
  messages delay later SUBACKs beyond the five-second startup deadline.
- Remove that per-packet sleep. Desktop poll already waits when idle; the ESP
  adapter now yields its service worker inside poll while ESP-MQTT receives on
  its own task. Preserve connection deadlines, cancellation and backoff.
- Incoming logs say RX PUBLISH; outgoing logs say TX COMMAND / TX TARGET.
  tests/test_mqtt_service.py reproduces the old timeout using 300 retained topics
  and now verifies one successful subscription sequence without reconnection or
  unintended commands. No existing application or service was restarted.

## CV master among panels — December 12, 2026

- Cooperating panels must use the same actual MQTT broker and HeishaMon prefix.
  One panel may host that broker with the others connected as external clients.
  Separate internal brokers connected through forwarding do not share ownership
  sessions. The panel remains unaware of proxy configuration.
- panel_master.c generates a random 128-bit boot ID in RAM. A new boot or explicit
  broker/mode change claims CV ownership; an ordinary reconnect does not preempt
  a healthy peer. Retained aquarea_panel/<prefix>/cv_master payloads are strictly
  bounded online/offline records containing that ID, with a 2 s heartbeat.
- A separate clean-session MQTT client uses the fixed aq-cv-<prefix-hash> client
  ID. Broker session takeover closes the preceding owner's socket. Only that
  connection sends SetOperationMode for CV, QoS 0 and retain=false. The ordinary
  telemetry client continues handling all other UI commands and room targets.
  Retained announcements alone never grant command authority. The initial online
  announcement needs PUBACK before enabling CV switching.
- Do not automatically reconnect a displaced ownership client. Followers wait
  12 s plus 0–3 s boot-specific jitter after the last owner heartbeat before
  attempting failover. Queue only one CV request, clear it on loss, and destroy
  the old client/outbox. No queued CV command is replayed after a takeover.
- Both automatic room demand and manual CV On/Off require master authority.
  Other UI controls remain usable on followers. Losing authority cancels pending
  CV requests; gaining it permits a fresh room-demand evaluation. The master has
  an orange settings icon; CV and MQTT settings show role/owner information.
- External telemetry has a sixth subscription for coordination. Internal mode
  waits for its listener's first working tick before claiming via loopback.
  Native clients keep separate globals and hidden libmosquitto symbols; firmware
  uses a second ESP-MQTT client with automatic reconnection disabled and a Will.
- tests/test_master.py checks claims, reconnects, validation and cancellation with
  a fake clock and sanitizers. Real-broker service tests run multiple isolated
  panels: latest join takeover, follower UI, master-only automatic commands,
  failover, and using a panel's internal broker as the shared server. GUI tests
  check role-based button gating and icon colors at both sizes. No real heat-pump
  command, application restart, firmware build or hardware upload was performed.

## Master/MQTT review follow-up — December 12, 2026

- CV dispatch carries the controller's original deadline and MQTT generation.
  Recheck expiry, fresh MQTT, the same session and the same ownership generation
  immediately before dispatch, including after a blocking heartbeat publication.
  Discard an obsolete queued command without replaying it on a later session.
- Allow only one unacknowledged ownership announcement/heartbeat. Both adapters
  relinquish authority if PUBACK is absent for five seconds, bounding the native
  client's queue as well as firmware outbox use. ESP records received ACK IDs
  independently of publish() returning its ID, handling an early-ACK race.
- Consume the new-panel claim only after the broker accepts CONNECT. An initial
  TCP failure retries promptly; a genuinely displaced owner still waits for
  missing peer heartbeats. Stopping clears a stale self-owner display record.
- Removed redundant master shutdown on service initialization, an unused include
  and a redundant condition, and corrected the broker retry comment.
- Expanded real-broker tests to four panels with stable failover among survivors,
  selectively dropped ownership replies with telemetry still connected, and a
  normal data reconnect while a newer master remains healthy. Unit/sanitizer
  cases cover expired/session-invalidated queued CV requests, a network call
  crossing the deadline, early PUBACK and bounded heartbeats. Desktop build,
  static analysis and host suites passed; no firmware/hardware validation ran.


## Independent tank regulation and function controls — December 12, 2026

- The latest correction supersedes all earlier CV/DHW workarounds: no five-minute
  timer, no measured-minus-one target and no tank preparation around CV changes.
  `Prevent unnecessary tank heating` remains default Off. Its On/Off buttons
  live in Tank details, styled like the CV controls; it is absent from Settings.
  Its `.dhw` / NVS `dhw_delay` storage key stays compatible.
- The persistent own tank UI goal never follows a HeishaMon target. Invalid or
  missing preference uses the explicit application default of 55 °C. Both +/-
  buttons work without MQTT, on followers and during pending commands, within
  40–75 °C. Settings persists `tank_target` in `.tank` / NVS.
- The resting operational target is UI goal plus the signed negative DHW delta.
  For 55 °C and -8 K this is 47 °C. At measured <= threshold, latch heating and
  follow changes to the current UI goal. Clamp commands to 40–75 °C while
  keeping the true threshold. Never use measured-minus-one.
- Finish a heating cycle only when TOP10 >= the current UI goal and tank heating
  has stopped in the same live snapshot. Require fresh TOP8 and TOP20. Accept
  compressor 0 Hz or the space valve position in a combined mode. Defrost,
  known faults and missing feedback cannot complete the cycle. A prior peak
  does not count if the temperature has since fallen below the goal.
- Observe the cycle on followers, during unrelated command waits and after short
  transport outages. On startup, wait for activity feedback before lowering the
  target, including when the measured temperature already exceeds the goal.
  Only the master sends autonomous targets. Require fresh usable inputs and fresh
  MQTT acknowledgement. Repeated unchanged failed targets are not retried.
- DHW is enabled only with power On and mode 3/4/5/6/8. Externally disabling DHW
  prevents all autonomous tank writes and must never cause DHW to be enabled.
  Keep UI edits available. Validate mode and power again before owned dispatch.
- Goals use retained `aquarea_panel/<prefix>/tank_target`; native and ESP already
  subscribe to that namespace. Incoming goals do not echo; the settings worker
  persists them even with HTTP disabled. Only valid integer goals are accepted.
- Both CV and Tank open fixed control screens with physical power icons inside
  the upper right of their reading/arc cards. Back stays at the upper right of
  the screen. Remove all `/ Auto` UI suffixes.
  Tank retains +/- under its arc; both sizes use the same layout.
- Manual function switching preserves the other function. Both Off requires pump
  power Off. To enable one from both Off, confirm the required operation mode
  before SetHeatpump=1. CV uses mode 0/3/4 and the exclusive master connection;
  Tank toggles preserve heating/cooling/Auto and work on followers. Auto-Cool
  telemetry 7/8 maps to Auto wire commands 2/6 and canonical fresh confirmation.
- Manual CV Off pauses the room controller until manual On; automatic CV Off with
  DHW Off can power down and resume CV without enabling DHW. Function transactions
  cancel on unexpected source mode/power, transport, ownership or room changes.
  Tank target requests must not block an explicit CV function request.
- Autonomous tank and CV commands share the ownership socket; explicit Tank
  function commands use the selected ordinary MQTT transport. Every actual
  command is non-retained and requires fresh pump feedback. No HTTP writes.
- UI always shows its own goal; Details separately shows pump target and reheat
  delta. Tests cover true pointer taps, offline edits, both control screens,
  cycle latching, master/follower behavior and real-broker function commands.
  Desktop/host checks do not replace physical board/pump validation.

## Automatic settings persistence — December 12, 2026

- All panel settings save automatically. Topic dropdowns and the tank switch
  commit on value changes; text fields commit on defocus, Enter/keyboard Ready,
  or navigation. Do not reconnect or write storage on each text edit. Skip
  unchanged normalized host/MQTT configurations. Keyboard Cancel restores saved
  text. Invalid input preserves saved configuration and shows an error.
- MQTT mode changes apply immediately with a valid address. External without
  one prompts and keeps the active connection until editing finishes. Internal
  applies immediately. Save buttons and both unsaved-change dialogs are gone.
  Back/Reload/MQTT navigation commits a valid HTTP address before continuing.
- Defocus handlers ignore overlay deletion through separate closing guards.
  GUI tests cover immediate switch/topic persistence, text editing boundaries,
  validation, restart/reopen and both screen sizes.

## Tank target buttons — December 12, 2026

- The tank card shares the CV arc geometry and +/- placement. Each press changes
  the persistent own UI goal by 1 °C. These preferences can be edited offline;
  the active master applies them via MQTT. No HTTP command path exists.
- The direct tank command API retains one latest edit during rapid presses,
  settles for 400 ms and verifies fresh `DHW_Target_Temp` feedback. GUI edits
  instead use the own goal model. Never roll back that goal on a command timeout
  or incoming HeishaMon target change. Pump values stay in the shared live model.


## Consistent power icons and navigation — December 12, 2026

- Both home cards have compact power icons at their upper right. Their expanded
  CV/Tank screens use the same icon inside the upper right of the reading/arc card. Icons reflect confirmed actual
  function state through accent color/checked state; pending sends do not fake it.
- All secondary screens share one subtle Back button at the far upper right,
  including Settings, MQTT and diagnostic details. Power icons stay inside their
  reading cards; they are not part of the Back/navigation row. Remove the old bottom navigation buttons and left-side Back.
- The settings icon color is the only UI ownership indication. Remove all master,
  follower and owner-ID labels from control/MQTT screens. Keep ownership checks
  and console diagnostics, but use neutral text for UI-visible cancellation.
- GUI tests use pointer taps on home/detail power controls and verify navigation
  positions in both display sizes without contacting a real heat pump.


## Target adjustment row — December 12, 2026

- Center the desired temperature between minus and plus on both home cards and
  both expanded reading cards. Remove the duplicate Room/Tank target captions,
  home footer/divider and expanded right-panel copies of the desired target.
- Keep received pump tank target and reheat threshold labelled separately in the
  Tank details; these are different values from the user's desired goal.
- Compact the home cards after removing the footer and keep the metric/status
  rows aligned below them. GUI tests verify target bounds between both buttons
  and exercise edits on both display sizes.

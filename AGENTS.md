# Aquarea Panel — development guidelines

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
  8 MB PSRAM, and native Wi-Fi. Use the same application code. **The S3 has no OTA**;
  updates use USB. The P4 retains OTA. P4 build artifacts may be removed if needed,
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
- `upload.sh <ip-address|url>` uses curl to upload only the standard build
  `build/p4/aquarea_panel.bin`. **This script must not build firmware** or activate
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
  preferred broker candidate investigated so far; ESP-MQTT is the client
  candidate. These have not yet been integrated. Do not implement the MQTT
  protocol from scratch.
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
  `main/ota_upload.c`, and the upload page are included only for the P4.
  `AQUAREA_OTA_ENABLED` is active only on the P4.
- S3 uses Waveshare BSP 2.0.0 and LVGL 9.5.0 from the official example. The P4
  retains its existing BSP and LVGL 9.3.0. Check both builds after shared GUI
  changes, because not every new LVGL API exists in both minor versions.
- S3 has an 8 MiB factory application slot and 7 MiB SPIFFS, without OTA selection
  data. Do not include rollback selection or an HTTP upload page in S3 firmware.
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

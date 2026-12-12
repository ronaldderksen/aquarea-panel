# Aquarea Panel

Build your own firmware for a Waveshare touchscreen panel on **Linux or macOS**.
You can build the firmware without connecting a board.

This project is still in development. It currently shows a thermostat home screen for space heating (CV) and hot water
(TANK), with Wi-Fi, a built-in MQTT broker and wireless firmware updates on both boards.
HeishaMon readings update the interface. Tap CV to open its live readings and heating controls.

## Choose your board

| Board | Build profile | Screen | Firmware updates | Amazon (affiliate links) |
| --- | --- | --- | --- | --- |
| Waveshare ESP32-P4-WIFI6-Touch-LCD-4B (31416) | `p4` | 720 × 720 | USB and Wi-Fi | [Shop P4](https://link.amazon/B0f25p6a7) |
| Waveshare ESP32-S3-Touch-LCD-4B (32052) | `s3` | 480 × 480 | USB and Wi-Fi | [Shop S3](https://link.amazon/B0bBhgbmp) |

Purchases through these links may earn the project maintainer a commission.

Use the profile that matches your board. The firmware files are not interchangeable.
The P4 preset is for chip revision **3.0 or newer**; check your board before flashing.

## 1. Prepare your computer

You need an internet connection and **ESP-IDF v6.1.1**, Espressif's firmware build
tools. Python **3.10 or later** is required; Python 3.13 has been tested.

Follow the instructions for your operating system below. If you already have
ESP-IDF v6.1.1 installed, you can use that installation and skip its download.

### macOS

Install Apple's command-line tools if they are not already installed:

```bash
xcode-select --install
```

Install [Homebrew](https://brew.sh/) if needed, then run:

```bash
brew install python@3.13 cmake ninja dfu-util
```

### Ubuntu or Debian Linux

```bash
sudo apt update
sudo apt install git wget build-essential flex bison gperf python3 python3-pip \
  python3-venv cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0 curl
```

Check that `python3 --version` reports 3.10 or later. Older distributions may
need a newer Python installed separately.

### Rocky Linux 9

Install Python 3.13 alongside the system Python, plus the build tools:

```bash
sudo dnf install dnf-plugins-core epel-release
sudo dnf config-manager --set-enabled crb
sudo dnf install python3.13 python3.13-pip git wget gcc gcc-c++ make flex bison \
  gperf cmake ninja-build ccache libffi-devel openssl-devel dfu-util libusb1 curl
```

Check with `python3.13 --version`. The regular `python` command can remain on 3.9.
If the ESP-IDF scripts offer to install Python 3.11 or 3.12, answer **N**; they
will continue looking for 3.13. To suppress those prompts in the current Bash
session, run `unset -f command_not_found_handle`.

For other Linux distributions, follow
[Espressif's Linux and macOS setup guide](https://docs.espressif.com/projects/esp-idf/en/v6.1.1/esp32s3/get-started/linux-macos-setup-legacy.html).
Python 3.13 for Rocky Linux 9 is provided by
[EPEL](https://developers.redhat.com/articles/2025/09/22/install-python-313-red-hat-enterprise-linux-epel).

## 2. Get the project and ESP-IDF

Clone or download **this repository** into a folder named `aquarea-panel`.
The examples below place it at `~/esp/aquarea-panel`. If you download a ZIP,
extract it and rename the extracted folder to `aquarea-panel`.

Download ESP-IDF next to it:

```bash
mkdir -p "$HOME/esp"
cd "$HOME/esp"
git clone --branch v6.1.1 --recursive https://github.com/espressif/esp-idf.git
```

Your folders should now look like this:

```text
esp/
├── aquarea-panel/
└── esp-idf/
```

You can use any folder location. Keeping these two folders next to each other
lets the build script find ESP-IDF automatically. If ESP-IDF is elsewhere,
activate that installation before building.

Install the tools for both boards once:

```bash
cd "$HOME/esp/esp-idf"
./install.sh esp32p4,esp32s3
source ./export.sh
```

This downloads the tools for your computer and creates a local Python environment.
You do not need to replace your system Python or install Python packages with sudo.

## 3. Choose a build profile

Go to the project folder and choose **one** profile:

```bash
cd "$HOME/esp/aquarea-panel"
profile=p4
```

For the S3, use `profile=s3` instead. Keep using the same terminal for the
following steps.

**P4 only:** install the board helper and generate the board settings once:

```bash
python -m pip install "esp-bmgr-assist==0.8.4"
idf.py -C targets/p4 -B "$PWD/build/p4" bmgr -b esp32_p4_wifi6_touch_lcd_4b
```

The first run downloads the required components. The **S3 skips this step**.
Run the P4 board generator before entering your Wi-Fi settings; running it again
can reset your local configuration.

## 4. Set up Wi-Fi (optional)

If you want Wi-Fi, open the settings:

```bash
idf.py -C "targets/$profile" -B "$PWD/build/$profile" menuconfig
```

Open **Aquarea Panel**, enter your **Wi-Fi SSID** and **Wi-Fi password**, then
save and exit. Use a 2.4 GHz WPA2/WPA3 network.

You can leave the SSID empty to build and run the thermostat interface without Wi-Fi.
Your Wi-Fi details are saved locally for the selected board and included in its
firmware. Do not share a firmware file containing your personal credentials.

## 5. Build the firmware

```bash
./build.sh "$profile"
```

The first build takes longer because it downloads and compiles dependencies.
When it finishes, look for **Project build complete**.

Your firmware is here:

| Profile | Application firmware |
| --- | --- |
| P4 | `build/p4/aquarea_panel.bin` |
| S3 | `build/s3/aquarea_panel_s3.bin` |

For later builds, you can also use `./build.sh p4` or `./build.sh s3` directly.
Running `./build.sh` without an argument builds the desktop version.

In a new terminal, activate ESP-IDF again before using `idf.py` or `menuconfig`:

```bash
source "$HOME/esp/esp-idf/export.sh"
cd "$HOME/esp/aquarea-panel"
profile=p4
```

Change the paths and profile if needed. The build script accepts an activated
ESP-IDF installation through `IDF_PATH`; it does not depend on these example paths.

## Install on your board over USB

The first installation requires USB. Connect the correct board with a USB data
cable, then list the available serial ports:

```bash
python -m serial.tools.list_ports
```

Typical names are `/dev/cu.usbmodem...` on macOS and `/dev/ttyACM0` or
`/dev/ttyUSB0` on Linux. Unplug and reconnect the board to identify its port.

With `profile` set to your board, replace `YOUR_PORT` below with the actual port:

```bash
idf.py -C "targets/$profile" -B "$PWD/build/$profile" -p YOUR_PORT flash monitor
```

This installs the matching application, bootloader, and partition table, then
shows the device logs. Flashing replaces the existing firmware. Exit the log
monitor with **Ctrl+]**.

Both profiles compile successfully on macOS. Display, touch, and networking
still need physical board validation; a successful build does not prove that
those features work on your hardware.

## S3 OTA partition layout

The S3 uses two alternating OTA slots and **1 MiB of reserved SPIFFS storage**.
The application slots are the largest equal slots that fit this 16 MiB layout.

| Partition | Offset | Size |
| --- | --- | --- |
| `nvs` | `0x9000` | 24 KiB |
| `phy_init` | `0xf000` | 4 KiB |
| `otadata` | `0x10000` | 8 KiB |
| `ota_0` | `0x20000` | 7.4375 MiB |
| `ota_1` | `0x790000` | 7.4375 MiB |
| `storage` | `0xf00000` | 1 MiB |

**Upgrading an older USB-only S3 build requires a full USB installation first**,
including the newly built bootloader, partition table, OTA selection data and
application. Use the `idf.py ... flash` command above, not an application-only
upload. An OTA upload cannot change the partition layout. Normal Wi-Fi updates
then write only the inactive slot and retain rollback to the previous confirmed
firmware. First USB installation has no previous OTA image to roll back to.

SPIFFS remains reserved and unused; it is not history storage. This change does
not add historical logging, energy integration, or a database.

## Connect HeishaMon to the panel

Open **Settings > MQTT** to choose **Internal broker** (the default) or
**External broker**. The choice and external address persist across restarts.
Choose External broker, enter an IP address or hostname (optionally `:port`,
default `1883`), then finish editing with Enter, the keyboard checkmark, or Back.
The valid address is saved automatically and the internal listener stops before
connecting to that server. Choosing Internal broker applies immediately, stops
the external client and starts the panel's listener again. No application restart
is needed for normal mode changes.

Both modes receive HeishaMon readings, room sensors and shared room targets,
and send the same control commands. In external mode, HeishaMon and the panel
must use the same broker and topic prefix. The panel subscribes directly; it
does not forward traffic between brokers. External connections currently use
plain TCP without authentication or TLS. No credentials or URL paths belong in
the address field.

When multiple panels control the same heat pump, connect them to **the same
MQTT broker** and use the same HeishaMon prefix. The newest panel to join becomes
**CV master**. Only that panel can switch space heating on/off, including the
automatic room controller. All other UI controls remain available on followers.
The controlling panel's settings icon is orange. No role labels or panel IDs are
shown in the UI. An ordinary reconnect does not take control from a healthy
master. If the master disappears, a follower takes over after about 12–15 seconds.

The common broker may be an external server, or one panel's internal broker with
the other panels connecting to it in External broker mode. Separate internal
brokers linked by forwarding do not share the broker's ownership session.
Master announcements use retained `aquarea_panel/<prefix>/cv_master` messages and
a two-second heartbeat. Losing broker connectivity disables CV switching.

All targets include the same Espressif Mosquitto MQTT broker. In internal mode it listens on TCP
port **1883** on firmware and **1884** on desktop, without a username, password,
or TLS. No external broker is required.
On P4 and S3 it starts once Wi-Fi has an IP address. On desktop it starts with the
application and uses your computer's existing network connection.

In HeishaMon's MQTT settings, enter the panel's IP address as the server, use
port `1883` for firmware or `1884` for desktop, and leave the username and
password empty. Other MQTT clients can
connect to the same address. A DHCP reservation on your router keeps the panel's
address stable. On desktop, use the computer's LAN IP address instead of the
panel's address; local MQTT clients can use `127.0.0.1`. Allow incoming TCP port
1884 in the computer's firewall if HeishaMon connects over the LAN.

The device logs show `Starting internal MQTT broker` followed by Mosquitto's
`mosquitto version ... running` when the listener has started. You can check
incoming messages from a computer with the Mosquitto command-line clients:

```bash
mosquitto_sub -h PANEL_IP -p 1883 -t 'panasonic_heat_pump/#' -v
```

Replace `PANEL_IP` with the panel's address and adjust the topic prefix if your
HeishaMon configuration uses a different one. The broker routes MQTT messages between clients and processes HeishaMon sensor
publications for the thermostat display. Explicit controls and automatic room
demand publish commands through the selected MQTT transport. Internal retained
values are held in RAM and lost when that broker stops. External retained values
are managed by the selected external broker.

Every incoming MQTT publication is logged, including topics outside the configured
HeishaMon prefix. Each line contains client ID, topic, QoS, retain flag, payload
length, and escaped payload. Desktop writes to its terminal; P4/S3 use the serial
ESP-IDF log (`panel_mqtt`). Connection attempts are logged without passwords.
`RX PUBLISH` means received data; `TX COMMAND` and `TX TARGET` mean outgoing
control requests and room targets. A retained startup snapshot is received once
per subscription; it does not mean the panel is republishing those readings.
Payload previews are limited to 128 bytes, topic previews to 128 bytes, and client
IDs to 64 bytes; longer values are marked as truncated. These are console logs,
not persistent history or an MQTT packet capture. Broker-generated Last Wills
are not passed to this incoming-publication callback.

The home screen shows the selected external room temperature and room target in
CV, alongside tank temperatures, outdoor temperature, water flow and instantaneous
COP when available. Missing room readings stay unknown. Flow temperature, reported
water target and other pump readings are available in **Heat pump details**.
Heating, DHW, standby, defrost and reported faults follow received feedback.

Tap **CV** for a full-screen layout with live room temperature, room target and
all heating controls visible together, without scrolling. Room target +/- applies
and saves changes immediately. **Room target topic** selects a shared MQTT topic:
the panel receives values there and publishes local +/- edits back to that same
topic. Publications use decimal Celsius, QoS 0 and retain enabled so subscribers
can obtain the latest target. Received values never trigger an echo publication.
With None selected, changes remain local. Selecting a topic or loading saved
preferences does not publish an initial value; only explicit local target edits
publish. Incoming target values remain in RAM and can replace a local edit.

With a valid room sensor and target, the master panel uses the zone 1 sensor
setting reported by the heat pump. Check **Heat pump details** before enabling
room control. The panel does not change the Panasonic installer setting.

- **Internal thermostat**. Leave space heating enabled on the Panasonic.
  Below the panel target, the panel requests the target plus 2 °C. At or above
  the target, it requests the target minus 2 °C. The comparison uses the exact
  panel target. Only the Panasonic request rounds up to whole degrees.
  At a 20.5 °C target, a reading of 20.4 °C requests 23 °C and a reading of
  20.5 °C requests 19 °C. The CV page shows the reported **Panasonic room
  target** separately. The panel keeps displaying your original 20.5 °C.
  This automatic control leaves pump power, operating mode and tank settings
  unchanged. The Panasonic uses its own sensor to decide whether to heat.
- **Water temperature**. The panel turns space heating on below the target
  and off above it. At the target it keeps the current state. If the tank is
  already off, it can turn the pump off and resume heating after its own
  confirmed shutdown within the same MQTT session and master ownership.
- **External thermostat**, **Room thermistor** or unknown sensor. The panel
  suspends automatic room control.

Internal thermostat control requires Heat or Heat + Tank and a reported
Panasonic room target of 10–30 °C. Requests outside this range are skipped.
Select **None** under **Room temperature sensor** to stop automatic requests.
The last Panasonic setting can remain in effect if the panel stops sending
requests. Check the target on the controller when switching control methods.

Selecting **CV Off** manually pauses room regulation until you select **CV On**
again. Automatic room control leaves cooling and Auto modes unchanged.

The controller needs fresh MQTT feedback, a supported operating mode, known
power and defrost states, and no active defrost or known fault. Missing room
readings or targets suspend automatic commands. Room sensor values can remain
unchanged indefinitely. Each change in demand or room configuration permits
one automatic request. Unchanged readings and timeouts do not trigger retries.

In Tank details, **Prevent unnecessary tank heating** enables independent tank
regulation. It is off by default. The UI tank target is a separate, saved
preference, initially 55 °C when no valid preference exists. Pump feedback never
overwrites it. Tank +/- changes it in 1 °C steps, including offline or while a
command is pending. Values stay within 40–75 °C.

With a UI goal of 55 °C and a DHW delta of -8 K, the resting pump target is
**47 °C**. When the measured tank reaches **47 °C or lower**, the panel requests
**55 °C**. During heating, +/- changes update the requested temperature.
The panel returns to the resting target only when both conditions hold together.

- The measured tank temperature is at or above the current UI goal.
- The heat pump has stopped heating the tank. The compressor reads 0 Hz or the
  three-way valve has switched to the space circuit in a combined operating mode.

The panel waits for valid, current compressor and valve readings. While the tank
is at the goal and heating continues, Tank details shows **Waiting for tank
heating to stop**. If the temperature drops below the goal before heating stops,
the panel waits until both conditions hold again.

The pump command is limited to 40–75 °C. The reheat threshold still uses the
full received delta. CV changes have no tank
preparation, timer, temperature adjustment or dependency on tank data.

Only the current master sends autonomous tank targets. If DHW is externally Off,
the regulation sends no pump commands and never enables DHW. The UI goal remains
editable. Missing/stale data, faults, defrost or no master suspend automatic
writes. An unconfirmed target is not repeatedly sent with unchanged inputs.
Disabling the setting returns the pump target to the UI goal when DHW is enabled.
This also waits for defrost to end and any reported fault to clear.

Tap **CV** or **TANK** for its control screen. Both home widgets and their expanded controls have a physical power icon at
the top right inside the card containing the temperature arc, including the
expanded CV/Tank views. On every secondary screen, **Back** stays at the far top
right of the screen. Active power icons use
the CV/tank accent color; Off uses a muted icon. CV switching requires the master; Tank switching also
works on followers. Switching Tank Off preserves heating/cooling. When both
functions are Off, the pump is powered off; enabling one selects its operating
mode before powering on. Each step waits for fresh MQTT confirmation. These
manual buttons are separate from automatic tank regulation. Heat pump details
shows **Pump tank target** and **Tank reheat delta** separately from the UI goal.

UI tank goals are saved locally and exchanged as retained integer state on
`aquarea_panel/<prefix>/tank_target`. Incoming goals never echo back. Followers
can edit the shared goal. Only the master applies automatic temperatures.
If you edit the goal offline, the panel keeps your pending change when MQTT
reconnects and publishes it once pump feedback is live. An older retained
message cannot replace it. Later live changes from other panels apply normally.
The saved goal survives a restart. Pending publication state lasts only until
the panel exits or restarts.

Pump controls use Panasonic names: **Comfort**, **Efficiency**, **Powerful**
(Off, 30, 60 or 90 minutes) and **Quiet** (Off, Level 1, 2 or 3).
**Space heating** preserves the current Tank enable state; Off stops only space
heating. Cooling/Auto modes are left to the pump controller. **Curve shift** is
available from -5 to +5 K with confirmed water control and weather compensation.
Unavailable or unknown settings have disabled controls.
Curve-shift +/- stays available during pending requests, within the -5 to +5 K
bounds. Rapid clicks accumulate from the last chosen value. The first change is
sent immediately; further edits are combined and the final value is sent after
400 ms without another click. A newer final curve request replaces an older
curve request awaiting feedback; edits during other commands wait for their
completion. The display shows received correction and `set` correction separately
until the final value is confirmed. Connection loss cancels buffered edits.


Connect HeishaMon's MQTT publications and command subscription to the selected
broker before using pump controls. The panel sends pump commands under
`<prefix>/commands/`, with QoS 0 and retain disabled. The panel needs no proxy
configuration. The saved HTTP address
is only used for the existing measurement refresh, not for commands.
The panel waits for newer matching MQTT feedback before reporting confirmation.
Failed or unconfirmed requests are never retried automatically.
Startup, reconnect and Reload do not replay old commands. Automatic room control
can issue a new request once its current inputs and pump status are valid.
Hardware acceptance of these controls still needs validation on the installation.

Use the same topic prefix on HeishaMon and the panel. Firmware settings are under
**Aquarea Panel > HeishaMon MQTT topic prefix** and **HeishaMon value expiry** in
menuconfig. Desktop accepts `--prefix TOPIC` and `--stale-seconds SECONDS`.
The default prefix is `panasonic_heat_pump`, with an expiry of 360 seconds. This
allows HeishaMon's normal 300-second full-data republish interval. For the
five-second simulator, `--stale-seconds 30` gives faster loss detection.

Each measurement expires independently; malformed values become unknown instead
of retaining an old number. Explicit `LWT Offline` publications hide readings
immediately; Online does not revive cleared readings without new measurements.
In internal mode, the port's message callback does not include broker-generated
Last Wills, so abrupt publisher loss is detected through expiry. In external
mode, the subscription also receives Last Wills and retained readings from the
external broker. Transport loss or a mode/address change invalidates MQTT data
and pending controls. Reconnection does not resend old commands.

COP uses the current operating mode's power readings. Extra-data-block power
readings take precedence once observed; legacy readings are not mixed with them.
COP stays unknown for missing/invalid/zero input power, idle or defrost operation,
or power values carried over from a previous operating mode/valve cycle.
Unchanged power readings may be older than their counterpart, as HeishaMon
publishes on change; each must remain within its expiry. These are current
values, not stored history or control feedback confirmation.

Open the list button next to Settings for **Heat pump details**. It shows reported
operating hours, heat pump starts, CV/tank backup heater hours, return temperature,
delta T, water pressure, controller sensor temperature, heating control strategy,
curve correction, and the selected power source. Scroll for additional readings.
The **Installation settings** section groups the fetched zone 1 sensor, heating
control mode and current curve correction. These update from the settings
snapshot and fresh MQTT feedback; missing values remain unknown.

Counters are the latest totals reported by the heat pump, stored only in RAM.
The panel does not increment them, derive daily totals, save history, or log to an
SD card/database. A reported counter reset is displayed as received. Expired,
invalid or offline counters show unknown, including distinguishing a real zero
from missing data. No energy total is inferred by integrating power.

The controller sensor is labelled separately; `Z1_Temp` is not treated as a room
temperature because it can contain water temperature. Temperature sentinel values
such as 127, -128 and -78 are rejected by sensor-specific ranges. A curve correction
is shown only in weather-compensation mode and within -5 to +5 K; direct water
temperature requests are never presented as a curve correction.

The listener stays active across Wi-Fi reconnects. If broker startup fails, the
interface stays available and the log reports the failure; restart the panel to
retry. On desktop, closing the window or pressing Ctrl+C stops the broker and
releases its port. If port 1884 is already in use, the application logs the error
and keeps the interface open. Authentication is intentionally disabled for now.

The desktop listener uses port **1884**; firmware uses **1883**. When sending
simulated data to the desktop app, pass `--port 1884`.

## Send simulated HeishaMon data

Start the desktop application or use a panel running the broker, then open a
second terminal in the project directory. Install the simulator dependency once:

```bash
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r scripts/requirements.txt
```

Publish a CV heating simulation to the local desktop broker:

```bash
python scripts/heishamon_simulator.py 127.0.0.1 --port 1884
```

Replace `127.0.0.1` with a panel or another MQTT server's address as needed. The
script defaults to plain TCP port 1883 for firmware; use `--port 1884` for
the desktop app. It uses no authentication and publishes every five
seconds until Ctrl+C. Temperatures, water flow, and compressor frequency vary
slowly. Sensor values are retained; availability uses `LWT` with `Online` and
`Offline`, including a Last Will for an interrupted connection.

Other examples:

```bash
python scripts/heishamon_simulator.py 192.168.1.50 --mode dhw
python scripts/heishamon_simulator.py --mode standby --once
python scripts/heishamon_simulator.py --interval 2 --count 10
python scripts/heishamon_simulator.py --prefix test_heat_pump --port 1884
python scripts/heishamon_simulator.py --dry-run
```

`--dry-run` prints one snapshot without connecting or requiring Paho MQTT.
`--once` sends one snapshot, marks the simulator Offline, and exits. Continuous
runs and finite `--count` runs also mark it Offline when they stop normally.

If the broker is unavailable, rejects the connection, or disconnects, the script
keeps retrying with a 1–30 second backoff until Ctrl+C. Publishing resumes after
reconnection. Interrupted updates are retried and do not consume `--count`;
`--once` also waits for a successful update rather than exiting after a connection
failure.

The simulator follows the [official HeishaMon topics](https://github.com/Egyras/HeishaMon/blob/master/MQTT-Topics.md)
under the default prefix `panasonic_heat_pump`. It models one zone with weather
compensation, water temperature control, and a DHW tank. Power readings use the
legacy `main/Heat_Power_*` and `main/DHW_Power_*` topics in watts; this is not a
profile for every Aquarea model. COP is derived from power values rather than
published as an invented sensor topic. The script sends sensor data only, with
no commands or command handling.

Use a separate test broker or `--prefix` when a real HeishaMon already publishes
to the same server, so test values do not replace its readings. The panel's GUI
updates while the simulator is running. It returns to unknown values when the
simulator publishes Offline on exit, or when readings expire.

## Update over Wi-Fi (P4 and S3)

After the first USB installation with Wi-Fi configured:

1. Find `Update page: http://.../` in the device logs.
2. Open that address in a browser on the same local network.
3. Wait until the page says it is ready.
4. Select the application for your board (`build/p4/aquarea_panel.bin` or
   `build/s3/aquarea_panel_s3.bin`) and click **Install update**.
5. Keep the panel powered until it restarts, then reopen the page to check its version.

The update page has no password. Use it on a trusted local network. Upload only
the application for the matching board, not a bootloader or partition table.
The server validates the chip type and project before selecting the inactive slot.

Alternatively, upload an already built image from the terminal:

```bash
./upload.sh p4 192.168.1.50
./upload.sh s3 192.168.1.51
```

Replace the address with your panel's address and choose its profile. Omitting
the profile defaults to P4 for existing scripts. This command uploads the existing
firmware; it does not build it. If an upload is interrupted, reconnect and check
the firmware version before trying again.

## Common questions

**ESP-IDF cannot be found**

Run `source /path/to/esp-idf/export.sh`, using your own installation path.
Check `idf.py --version`; it should report v6.1.1.

**The `bmgr` command is missing**

Activate ESP-IDF and run `python -m pip install "esp-bmgr-assist==0.8.4"` again.
Then retry the P4 board generation command from the project folder.

**Linux reports “permission denied” for the USB port**

Your account needs access to the serial port. On Ubuntu, Debian, and Rocky Linux,
this is usually the `dialout` group:

```bash
sudo usermod -aG dialout "$USER"
```

Log out and back in before trying again. See
[Espressif's serial connection guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/get-started/establish-serial-connection.html)
if your distribution uses a different group or the port does not appear.

**Can I build on both a Mac and a Linux computer?**

Yes. Install ESP-IDF's tools separately on each computer. Share the source files,
configuration defaults, and `dependencies.lock` files, but keep `build/`,
`managed_components/`, generated `components/gen_bmgr_codes/`, and local
`sdkconfig` files separate. Set up Wi-Fi on each computer as needed.

## License and credits

This project is based on Waveshare's
[P4 LVGL example](https://github.com/waveshareteam/ESP32-P4-WIFI6-Touch-LCD-4B/tree/642bb78010b6a5782d3ee88fefcb08206391db9e/examples/esp-idf/lvgl-v9)
and [S3 LVGL example](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-4B/tree/main/examples/esp-idf/02_lvgl_demo_v9).
The copied P4 board support comes from the same P4 repository's
`examples/factory/components/esp32_p4_wifi6_touch_lcd_4b/` directory.

See [LICENSE](LICENSE) for the Apache-2.0 license. Third-party components retain
their own licenses. Project documentation and application text are in English.

## Run the interface on your computer

The desktop target runs the shared LVGL thermostat interface in a window. Use the mouse
as a touchscreen. It also runs the same MQTT broker on port 1884. ESP-IDF and a
connected board are not required. The computer supplies networking; this target
does not emulate ESP32 hardware or provide firmware OTA updates.

Install CMake, Git, a C/C++ compiler, SDL2 and libcurl development files:

- Ubuntu/Debian: `sudo apt install build-essential cmake git libsdl2-dev libcurl4-openssl-dev`
- Rocky Linux 9 (with EPEL enabled): `sudo dnf install gcc gcc-c++ cmake git SDL2-devel libcurl-devel`
- macOS (with Apple's command-line tools installed): `brew install cmake sdl2`

macOS supplies libcurl through Apple's developer tools. The desktop build also
downloads a pinned cJSON source archive; its upstream license is retained.

From the project directory:

```bash
./build.sh desktop
./build/desktop/aquarea_panel_desktop --p4
```

You can also build with `./build.sh` (desktop is the default).

Use `--s3` instead of `--p4` for a 480 × 480 window; the default is 720 × 720.
Close the window to exit. Both sizes use LVGL 9.3.0, matching the P4; the S3
firmware uses LVGL 9.5.0, so its appearance still needs checking on the board.

The first configuration downloads pinned LVGL and Espressif Mosquitto sources
into `build/desktop/`. No separate Mosquitto service needs to be installed.
SDL2 must already be installed; the build never downloads SDL2.
A graphical desktop session is required for an interactive window.

For a three-second rendering check without a graphical session:

```bash
SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software \
  ./build/desktop/aquarea_panel_desktop --p4 --smoke-test
```

This checks startup and rendering, not real touch input or board performance.
The broker also runs during smoke tests and screenshots.
Use `--screenshot output.bmp` to save a preview and exit.

The home screen updates from HeishaMon messages on the configured prefix.
Missing, invalid, offline, or expired readings remain unknown. The settings button
opens the HeishaMon address and room-topic settings. Tap CV for heating controls.

## Configure the HeishaMon address

Open **Settings**, enter an IP address or hostname such as `heishamon.local`,
and finish editing with Enter, the keyboard checkmark, or Back. Text fields
save automatically when editing finishes; switches and topic selections save
immediately. There are no Save buttons or unsaved-change dialogs. Invalid text
shows an error and keeps the previous saved setting. Both the on-screen keyboard
and desktop keyboard can be used. An optional HTTP port is accepted, for example `192.0.2.20:8080`.
Leaving the address empty disables automatic reads.

After saving, at startup and when selecting **Reload**, the panel reads the data
used by the application in the background. A read-only GET to `/json` retrieves
the available readings together. Used parameters missing from that response,
such as `Z1_Sensor_Settings` (TOP111), are requested individually through
`/json?topic=TOP111`. Unused parameters are ignored. An absent extra-power block
is treated as unsupported rather than probing every extra-power channel.

HTTP and MQTT update the same current values in RAM. A slow HTTP response cannot
overwrite MQTT values received after that request started. If a value receives
no update within the freshness interval (360 seconds by default, configurable
with desktop `--stale-seconds`), the panel requests it again over HTTP. Several
due values share one JSON request; a single due value uses its individual
endpoint. Missing parameters are retried at that interval, while network
failures use a 5–30 s backoff without blocking the interface. Unsupported or
invalid readings remain unknown. HeishaMon's HTTP response contains its latest
decoded values; it does not force a new measurement by the heat pump.

Every HTTP request appears in the console log, followed by its HTTP status (or
failure) and elapsed time, for example:

```text
HeishaMon HTTP: GET http://heishamon.local/json
HeishaMon HTTP: GET http://heishamon.local/json -> HTTP 200 (34 ms)
```

These reads do not enable topic groups or change the pump configuration.
`.local` names require working mDNS on the LAN.

The home screen shows two independent connection indicators. **MQTT connected**
means fresh MQTT feedback has arrived. **HeishaMon connected** means an HTTP
refresh succeeded within the freshness interval. HTTP failures and MQTT outages
affect their own indicators. Heat pump faults appear separately below the title.

The address persists across restarts. On ESP32 it is stored in NVS; downloaded
values remain in RAM only. Desktop stores the address in:

- macOS: `~/Library/Application Support/Aquarea Panel/settings.conf`
- Linux: `$XDG_CONFIG_HOME/aquarea-panel/settings.conf`, falling back to
  `~/.config/aquarea-panel/settings.conf` when that variable is unset.

Use `AQUAREA_SETTINGS_FILE=/path/to/settings.conf` to select an isolated desktop
configuration, for example during testing. The desktop saves by atomically
replacing a private configuration file. MQTT command-line options are
not persisted by this settings screen.

# Aquarea Panel

Build your own firmware for a Waveshare touchscreen panel on **Linux or macOS**.
You can build the firmware without connecting a board.

This project is still in development. It currently shows a thermostat home screen for space heating (CV) and hot water
(TANK), with Wi-Fi and, on the P4, wireless firmware updates. Heat pump controls and HeishaMon
integration are not available yet.

## Choose your board

| Board | Build profile | Screen | Firmware updates |
| --- | --- | --- | --- |
| Waveshare ESP32-P4-WIFI6-Touch-LCD-4B (31416) | `p4` | 720 × 720 | USB and Wi-Fi |
| Waveshare ESP32-S3-Touch-LCD-4B (32052) | `s3` | 480 × 480 | USB only |

Use the profile that matches your board. The firmware files are not interchangeable.
The P4 preset is for chip revision **3.0 or newer**; check your board before flashing.

[Shop on Amazon (affiliate link)](https://link.amazon/B07NeAMjg).
Purchases through this link may earn the project maintainer a commission.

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

## Update a P4 over Wi-Fi

After the first USB installation with Wi-Fi configured:

1. Find `Update page: http://.../` in the device logs.
2. Open that address in a browser on the same local network.
3. Wait until the page says it is ready.
4. Select `build/p4/aquarea_panel.bin` and click **Install update**.
5. Keep the panel powered until it restarts, then reopen the page to check its version.

The update page has no password. Use it on a trusted local network. Upload only
the P4 application file, not a bootloader or partition table. The S3 does not
support Wi-Fi updates.

Alternatively, upload an already built P4 image from the terminal:

```bash
./upload.sh 192.168.1.50
```

Replace the address with your panel's address. This command uploads the existing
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
as a touchscreen. ESP-IDF and a connected board are not required. This is a GUI
preview; it does not emulate ESP32 hardware, Wi-Fi, or OTA.

Install CMake, Git, a C/C++ compiler, and SDL2 development files:

- Ubuntu/Debian: `sudo apt install build-essential cmake git libsdl2-dev`
- Rocky Linux 9 (with EPEL enabled): `sudo dnf install gcc gcc-c++ cmake git SDL2-devel`
- macOS (with Apple's command-line tools installed): `brew install cmake sdl2`

From the project directory:

```bash
./build.sh desktop
./build/desktop/aquarea_panel_desktop --p4
```

You can also build with `./build.sh` (desktop is the default).

Use `--s3` instead of `--p4` for a 480 × 480 window; the default is 720 × 720.
Close the window to exit. Both sizes use LVGL 9.3.0, matching the P4; the S3
firmware uses LVGL 9.5.0, so its appearance still needs checking on the board.

The first configuration downloads a pinned LVGL version into `build/desktop/`.
SDL2 must already be installed; the build never downloads SDL2.
A graphical desktop session is required for an interactive window.

For a three-second rendering check without a graphical session:

```bash
SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software \
  ./build/desktop/aquarea_panel_desktop --p4 --smoke-test
```

This checks startup and rendering, not real touch input or board performance.
Use `--screenshot output.bmp` to save a preview and exit.

The home screen shows unknown values until HeishaMon is integrated. The settings
button opens a placeholder panel; configuration and heat pump control are not yet
available.

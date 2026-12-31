# Unraid dashboard for a 5 inch ESP32-S3 screen

An always-on 800 x 480 screen that shows your Unraid server's health at a glance: array space, every drive with its temperature and errors, parity checks, CPU, memory, network, containers, UPS and alerts.

![Screens](docs/screens.png)

The pictures are drawn by the real screen code from made-up data.

**Board:** Sunton ESP32-8048S050C (ESP32-S3, 16 MB flash, 8 MB PSRAM, ST7262 panel, GT911 capacitive touch).

## 1. Server

Paste this in the Unraid terminal:

```bash
curl -fsSL https://raw.githubusercontent.com/chonzytron/unraid-esp32-s3/main/server/install.sh | bash
```

It prints the server address you need in step 3. Run it again at any time to update. To stop it flagging something, name it before `bash`: `| IGNORE="Parity 2,radarr" bash`.

## 2. Flash the board

Download [`prebuilt/unraid-dashboard-full.bin`](prebuilt/unraid-dashboard-full.bin) and connect the board by USB-C.

**In a browser (Chrome, Chromium or Edge):** open [Espressif's web flasher](https://espressif.github.io/esptool-js/), press Connect, pick the USB serial port, choose the file, set the flash address to `0x0`, and press Program.

**Or in a terminal:**

```bash
uvx esptool --chip esp32s3 --baud 460800 write-flash 0x0 unraid-dashboard-full.bin
```

This replaces whatever is on the board. If it can't connect, hold **BOOT**, tap **RST**, release BOOT and try again.

For later updates, flash `prebuilt/unraid-dashboard.bin` at `0x10000` instead, which keeps your settings.

## 3. Set up

The screen shows a QR code. Scan it, and the setup page opens on your phone. Enter your Wi-Fi (2.4 GHz), the server address, brightness and night hours. They are stored on the board only.

To change them later, hold a finger still on the screen for 6 seconds.

## Using it

- The top bar is the verdict: dark is fine, amber needs a look, red is urgent.
- Tap the bar for alerts, a drive for the drive list, or Containers for the container list. It goes back by itself after a minute.
- At night it dims (22:00 to 06:30, 8% by default). A touch wakes it for 30 seconds.
- Drives that are asleep stay asleep. The helper reads files Unraid already keeps in memory.
- When the array is stopped, Unraid stops Docker too, so the screen says it can't reach the server.

What gets flagged: disabled, missing or rebuilding drives, read errors, bad-sector counts you haven't acknowledged in Unraid, hot drives (45/55 °C, SSDs 60/70 °C), a pool over 90% or an array over 95% full, parity errors, unhealthy containers or ones that crashed in the last day, unread Unraid alerts, and the UPS on battery.

## Something looks wrong

| You see | Try |
|---|---|
| Blank, but the backlight is on | The setup page still works. The board prints its Wi-Fi name and password over USB: run `uvx --from pyserial pyserial-miniterm /dev/ttyUSB0 115200`, tap RST, join that Wi-Fi, open `http://192.168.4.1`, and under "Picture shifted or flickering?" try a pixel clock of 15, then 14. |
| No backlight at all | Try another USB-C cable and a 5 V, 1 A or stronger supply. |
| Red and blue swapped, or odd colours | The board isn't this model. Swap the blue and red groups in `data_gpio_nums` in `firmware/main/board.c` and rebuild. |
| Picture shifted or flickering | Same pixel clock setting, on the setup page. |
| Touch does nothing | The USB log says "No GT911 touch found" on the R (resistive) and N (no touch) boards. The dashboard still works there, without touch. |
| No serial port on Fedora | Run `sudo usermod -aG dialout $USER` and log in again. If the port appears and vanishes, `brltty` is taking it: `sudo dnf remove brltty`. |
| "Can't reach" your server | Open `http://SERVER-IP:8788/status` on your phone. If that fails, run `docker logs unraid-dash`. Give the server a fixed IP in your router. |

**Which board is it?** The model is printed on the back. C at the end is capacitive touch, R is resistive, N has none.

## How it works

The board asks a small helper on the server for one JSON reply every 5 seconds. The helper is a single Python file with no dependencies, in two containers:

- `unraid-dash` answers the screen on port 8788. It has no access to Docker, all its mounts are read-only, and it has no command that changes anything.
- `unraid-dash-gate` reads container names and states from Docker. It has no network at all.

Anyone on your home network can open the status page, so don't forward the port on your router. It shows drive models, container names and alert text, but no passwords or keys.

**Why not Unraid's own API?** It works, but it is built in only from Unraid 7.2 (earlier versions need the Connect plugin), it needs an API key stored on the board, and a change in it would mean reflashing. The files the helper reads are the ones Unraid's own web page uses, on every version.

### Board details

| Signal | GPIO |
|---|---|
| Red 0 to 4 | 45, 48, 47, 21, 14 |
| Green 0 to 5 | 5, 6, 7, 15, 16, 4 |
| Blue 0 to 4 | 8, 3, 46, 9, 1 |
| DE, VSYNC, HSYNC, PCLK | 40, 41, 39, 42 |
| Backlight (PWM) | 2 |
| Touch SDA, SCL, reset | 19, 20, 38 |

Porches 8, pulses 4 in both directions, pixel clock 16 MHz on the falling edge. Checked against [rzeldent's board files](https://github.com/rzeldent/platformio-espressif32-sunton), [ESPBoards](https://www.espboards.dev/esp32/cyd-esp32-8048s050/), a working [Home Assistant config](https://community.home-assistant.io/t/esp32-8048s050-sunton-5-0-cyd-config/782740) and [HomeDing](https://homeding.github.io/boards/esp32s3/panel-8048S043.htm).

## Building it yourself

```bash
./firmware/build.sh
```

It needs only Docker and git. It uses ESP-IDF 5.4.2 in Espressif's own image and LVGL 9.4.0, both pinned.

- Server tests: `cd server && python3 -m unittest test_server`
- Screen previews without a board: build `sim/` with CMake (`-DCJSON_DIR=` a folder with cJSON), then `python3 sim/render.py`

The typeface is [Barlow](https://github.com/jpt/barlow), under the SIL Open Font License.

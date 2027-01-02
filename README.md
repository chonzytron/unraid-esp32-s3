# Unraid dashboard for a 5 inch ESP32-S3 screen

An always-on 800 x 480 screen that shows your Unraid server's health at a glance: drives, temperatures, parity checks, CPU, memory, network, alerts, what is using the server, and your containers with their icons. It can also show the weather, photos from Immich, and unfinished to-dos from Joplin. With a key that allows it, you can start, stop and restart containers too. A tap ticks a Joplin to-do off. It uses Unraid's own API, so nothing is added to the server.

![Screens](docs/screens.png)

The pictures are drawn by the real screen code from made-up data.

**You need:** a Sunton ESP32-8048S050C (ESP32-S3, 16 MB flash, 8 MB PSRAM, capacitive touch), a USB-C cable that carries data, and Unraid 7.2 or later.

## Flash it (Fedora and other Linux)

**1. Make a read-only key.** Paste this in Unraid's terminal. It prints the key.

```bash
unraid-api apikey --create --name "ESP32 Dashboard" --roles GUEST --permissions "ARRAY:READ_ANY,DOCKER:READ_ANY,INFO:READ_ANY,NOTIFICATIONS:READ_ANY" --json | cut -d'"' -f4
```

**2. Flash and set up.** Plug the board into your PC and paste this there:

```bash
python3 <(curl -fsSL https://raw.githubusercontent.com/chonzytron/unraid-esp32-s3/cursor/joplin-todo-page-7f73/flash.py)
```

It finds the board, flashes it, asks for your Wi-Fi, server address and key, checks the key with Unraid, and waits until the dashboard is up. This replaces whatever was on the board.

- **Updating:** run the same command. Your settings are kept.
- **Changing the key, the weather, the picture frame, Joplin or the page order:** add `--options` at the end. It updates the board too. Press Enter to leave something as it is, or type `-` to turn a page off.
- **Changing settings:** add `--setup` at the end, or hold a finger still on the screen for 6 seconds and use your phone. Press Enter to keep a saved setting. The setup page fills in what is already saved. Passwords and keys stay hidden, and an empty box keeps the saved one. Required fields are marked, and a new password or key can be shown while you type.
- **What it changes on your PC:** nothing lasting. It downloads to a temporary folder and removes it. It may ask for sudo to let your user reach the USB port until the board is unplugged. If Fedora's braille service (brltty) has taken the port, it asks before pausing it.

<details><summary>Without the script</summary>

Flash [`prebuilt/unraid-dashboard-full.bin`](prebuilt/unraid-dashboard-full.bin) at address `0x0` with [Espressif's web flasher](https://espressif.github.io/esptool-js/) in Chrome, Chromium or Edge. The screen then shows a QR code that opens the setup page on your phone. Flashing this way clears the board's settings.
</details>

## Start and stop containers

This is off until the key allows it. Paste this in Unraid's terminal. It replaces the board's key with one that can also start and stop containers, and prints it:

```bash
unraid-api apikey --delete --name "ESP32 Dashboard" --json >/dev/null; unraid-api apikey --create --name "ESP32 Dashboard" --roles GUEST --permissions "ARRAY:READ_ANY,DOCKER:READ_ANY,DOCKER:UPDATE_ANY,INFO:READ_ANY,NOTIFICATIONS:READ_ANY" --json | cut -d'"' -f4
```

The old key stops working at once, so give the board the new one, on your PC:

```bash
python3 <(curl -fsSL https://raw.githubusercontent.com/chonzytron/unraid-esp32-s3/cursor/joplin-todo-page-7f73/flash.py) --options
```

Anyone who can touch the screen can then stop a container. Unraid has no permission for only starting and stopping: `DOCKER:UPDATE_ANY` also lets the key pause and update containers, though this screen never does. It can't remove them.

## Weather and picture frame

Both are optional, and `--options` asks for them. They are on the setup page too.

- **Weather** needs only a town. To set just that, add `--town "Sydney, New South Wales"` in place of `--options`. Temperature, chance of rain, UV and wind now, and the next four days, from [Open-Meteo](https://open-meteo.com/) (CC BY 4.0), which needs no account. The board sends it the town's name and position, and nothing else. The day icons go by how many hours of sun are due, since the service's own icon for a day is its worst moment.
- **Picture frame** needs your Immich address and a key. In Immich, open Account Settings > API Keys > New API Key, and tick only `asset.read`, `asset.view` and `album.read`. It shows random photos from everywhere, or from one album if you name it. It is made for Immich 3 and uses the preview images Immich already has, so nothing changes there. They have to be JPEG and not progressive, which is Immich's default.
- **To-dos** need your Joplin address and a login. Hold the screen for 6 seconds, join the Wi-Fi it shows, and open the setup page. Or run the flash command with `--options`.
  - **Joplin Server**, the usual Unraid app on port `22300`, takes the address, the account email and the password. This only works while the notes are not encrypted.
  - **Joplin's Data API**, usually port `41184`, takes the address and the Web Clipper token, and no email. In Joplin, open Tools > Options > Web Clipper, turn the service on, and copy the token. That port has to be reachable from the rest of the network. Joplin keeps it on the machine itself unless something forwards it.
  - The screen shows unfinished to-dos, soonest first, and a tap ticks one off. Pending or overdue tasks do not turn the top bar yellow.

## Page order

On the setup page, tick the pages you want and use Up and Down to set the order. `--options` still takes a list such as `photos, weather, stats`. The names are `stats`, `containers`, `usage`, `todos`, `calendar`, `weather` and `photos`. The first one comes up when the screen starts. Pages you leave out are hidden, except stats, which goes last because it says what is wrong with the server.

## Using it

- **Top bar:** dark is fine, amber needs a look, red is urgent. Tap it for the alerts.
- **Pages:** swipe sideways, or tap the dots, to go between the pages. They go round, so the last page is one swipe back from the first. A dot turns amber or red when its page has a problem.
- **Containers:** tap an icon for its state, what it is using, and its Restart, Stop or Start button. Stop and Restart ask you to confirm. Trouble gets a ring, and stopped containers fade.
- **Usage:** the four containers using the most processor, as a share of the whole server, and the four using the most memory. Tap one to open it. Unraid only measures this while the page is open.
- **Picture frame:** a new photo every 30 seconds, and a tap skips to the next. It stays up until you swipe away, and the other pages come back to it after a minute. Otherwise they go back to the first page. If something needs a look, a strip along the top says so.
- **To-dos:** unfinished Joplin tasks, overdue ones first. Tap a row to tick it off. Anyone who can touch the screen can do that. The top bar stays dark while tasks are still open.
- **Calendar:** the date as day/month/year, the time, and this month. Today is marked. The arrows move a month, and Today comes back.
- **Drives:** tap the drives for the full list. Drives that are asleep stay asleep.
- **Night:** it dims from 22:00 to 06:30, and a touch wakes it for 30 seconds. Change this on the setup page.

What gets flagged: disabled, missing or rebuilding drives, read errors, hot drives (45/55 °C, SSDs 60/70 °C), a pool over 90% or an array over 95% full, parity errors, unhealthy containers or ones that crashed, and unread Unraid alerts, which include SMART warnings. To stop it flagging something, name it under "Never flag" on the setup page.

**Depends on your Unraid API version:** the network graph needs 4.35 or later (before that you get a CPU graph), and the CPU temperature needs one newer than 4.25. The usage page needs 4.30 or later, and older versions restart a container by stopping and then starting it. The screen copes without all of these. For UPS alerts, add `CONFIG:READ_ANY` to the key's permissions. That also lets the key read Unraid's settings, so leave it out if you have no UPS.

**Icons** come from the addresses in your container templates. The board downloads each one once and keeps it. It reads PNG only, which nearly all are. Anything else gets a coloured letter.

## Security

- Unless you turn on container controls, the key can only read, and only the four things above plus its own profile. That last part is the `GUEST` role, which Unraid's command needs or it answers "Invalid data structure".
- It is stored in the board's flash, not encrypted. Someone holding the board could copy it. If the board is lost, delete the key in Unraid under Settings > Management Access > API Keys.
- The Immich key can see the photos of the account that made it, but can't change or delete anything. It is stored the same way.
- The Joplin password or token can read the notes and tick to-dos off. It is stored the same way, and only sent to the Joplin address you entered.
- The setup page fills in the saved settings, and leaves passwords and keys hidden. Leave those boxes empty to keep the saved ones. They are not shown again, logged, or sent anywhere but the address you entered. Icon downloads don't carry the Unraid key.
- With a plain address like `192.168.1.10`, the key crosses your home network unencrypted. If Unraid gives you an `https://...myunraid.net` address, enter that instead and the connection is encrypted and checked.
- The board has no web page of its own except during setup, on its own password-protected Wi-Fi.

## Something looks wrong

| You see | Try |
|---|---|
| Blank, but the backlight is on | Run the flash command with `--pixel-clock 15` at the end, then 14. |
| No backlight at all | Try another USB-C cable and a 5 V, 1 A or stronger supply. |
| Red and blue swapped, or odd colours | The board isn't this model. Swap the blue and red groups in `data_gpio_nums` in `firmware/main/board.c` and rebuild. |
| Picture shifted or flickering | The same. It is on the setup page too. 16 is normal. |
| Touch does nothing | The model on the back ends in R (resistive) or N (no touch) rather than C. The stats page still works. |
| "Can't reach" your server | It shows after 45 seconds without an answer, with the reason under it. The end of the Alerts page lists the last three drops. See [Can't reach your server](#cant-reach-your-server). |
| "API key refused" or "needs access" | Run the flash command with `--options` at the end. It gives you the command for a new key and asks for it. |
| "This key can only read" | The key doesn't allow container controls. See [Start and stop containers](#start-and-stop-containers). |

## Can't reach your server

| Reason on the screen | What it means |
|---|---|
| It is on, but its API is not answering | The server takes the connection, then Unraid's API says nothing for 10 seconds. `unraid-api restart` in Unraid's terminal starts it afresh. |
| Its API is off or restarting (502) | Unraid's web server is fine, but the API behind it has stopped. If it happens often, look in `/var/log/graphql-api.log`. |
| The router stopped finding it by name | Only if you set the server by name. The screen goes on with the last address that worked. Giving it a fixed IP with `--setup` avoids this. |
| The Wi-Fi link carried no data | The router didn't answer either. The screen starts its Wi-Fi link afresh by itself. |
| The Wi-Fi was lost | The number is Espressif's reason code. Check the signal on the Alerts page. |
| Its web server is not running | The server is on, but nothing listens at that address and port. |
| No sign of it on the network | The router answers and the server doesn't. |

## Board details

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

It needs only Docker and git. It uses ESP-IDF 5.4.2 in Espressif's own image and LVGL 9.4.0, both pinned, with one display fix from a later ESP-IDF (`firmware/rgb_panel.patch`).

To see the screens without a board, build `sim/` with CMake (`-DCJSON_DIR=` cJSON, `-DMINIZ_DIR=` miniz 3.0.2), run `npm install --prefix sim graphql ws graphql-ws` and `python3 sim/make_icons.py sim/out/icons`, then `WEATHER=sim/weather.json PHOTO=any.jpg python3 sim/render.py generated-schema.graphql` with the schema file from [unraid/api](https://github.com/unraid/api).

The typeface is [Barlow](https://github.com/jpt/barlow), under the SIL Open Font License.

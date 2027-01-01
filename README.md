# dot

A desktop companion display. An ESP32-S3 touchscreen shows one glanceable screen, fed over USB
serial by a Python program on your computer.

Each screen is an **app** with a half on each side of the cable, so adding one never touches the
framework.

| Home | After a tap | Now and then |
| --- | --- | --- |
| <img src="docs/images/usage-amoled-home.png" width="260" alt="Tuft, a yellow block with a sprout, above a slim usage bar"> | <img src="docs/images/usage-amoled.png" width="260" alt="The usage meter with its top line, two cards and the status row, and Tuft on the bar"> | <img src="docs/images/usage-amoled-full.png" width="260" alt="The same two cards filling the screen"> |

*The AMOLED screen, rendered from the firmware's UI code with sample numbers.*

## Hardware

Drawn with [LVGL 9](https://lvgl.io/). Choose the board in `idf.py menuconfig` → *Dot: Board*:

- [Waveshare ESP32-S3-Touch-LCD-2.1](https://www.waveshare.com/esp32-s3-touch-lcd-2.1.htm), a
  480×480 round display with touch, 16 MB flash and octal PSRAM (the default).
- [Waveshare ESP32-S3-Touch-AMOLED-2.16](https://www.waveshare.com/esp32-s3-touch-amoled-2.16.htm),
  a 480×480 AMOLED with touch that turns its picture to follow how it is held, and dims when idle.

Pins and per-board details: [`firmware/components/board`](firmware/components/board/README.md).

## Apps

Swipe left or right to move between apps; the screen fades through black, and dots down the left
edge show which one you are on. Only the one on screen is running: the others are on standby, and
the host only fetches data for the active one. Choose which apps are built in under *Dot: Apps* in
menuconfig; they are shown in the order of `main/main.c`. Each app lives in
`firmware/main/apps/<name>/` and has its own README: what it shows, its host setup, its messages
and its touch actions.

Apps: `spotify` (now playing) and `equity` (EquityWatch portfolio return), both on by default, and
`ci` (GitHub Actions status), `cpu` (host CPU gauge) and `usage` (Claude Code token usage), which are
off by default: turn them on under *Dot: Apps* in menuconfig.
The AMOLED board's defaults (`firmware/boards/amoled_2_16.defaults`) build the `usage` meter alone.

### Full screen

After 20 seconds without a touch, the status row and page dots leave and the app on screen grows
into the space. A touch or swipe, turning the board, or a change in Wi-Fi, Bluetooth, USB or power
brings them back. On the AMOLED the usage cards fill the screen, their outer corners following its
rounded edge, and after a minute the `usage` app goes back to its home view.

### Brightness (AMOLED)

A short press of the PWR button steps the brightness through 5, 15, 30, 60 and 100%, with a small
note at the bottom of the screen. The choice is kept across restarts; idle dimming, the app fade
and rotation all return to it. Holding the button still powers the board off, as before.

### Status row (AMOLED)

The AMOLED board shows a row at the bottom of every screen: USB cable, Wi-Fi, Bluetooth and the
battery level (with a bolt and green text while charging). An icon is green when connected, amber
while connecting or advertising, and grey when off.

The host link is still the USB cable. Wi-Fi is used by the `usage` app's
[standalone mode](firmware/main/apps/usage/README.md#standalone-no-host), which takes over while no
host is sending usage; Bluetooth LE only connects
and shows its state for now, advertising as `dot`.

### Wi-Fi (AMOLED)

Plug the device in, then either:

- open [`setup/index.html`](setup/index.html) in Chrome or Edge, with nothing to install. Pick a
  network the device can see, type its password and paste the Claude token. The page talks to the
  device over USB and to nothing else;
- run `dot-host setup --web` for the same page with the networks your computer has saved, which it
  can join without you typing the password (Linux with NetworkManager); or
- run `dot-host setup` to do the same in the terminal.

All of them have the device try each network and the token on the spot. The device remembers up to 8 and joins whichever is in
range, the last used first.

To switch, tap the bottom of the screen, by the status row (touch the screen first if it is hidden) and tap a network. If it
cannot be joined, the screen says why and the device goes back to one that works. Hold a network,
then tap it, to forget it.

A new network needs the cable again, so consider adding your phone's hotspot. The device only
sees 2.4 GHz networks, and cannot use ones with a user name or a sign-in page. Passwords are stored
unencrypted in its flash.

### Updates (AMOLED)

Once a day, and a minute after starting, the device looks at this repository's latest
[release](https://github.com/sotthird/dot/releases) over Wi-Fi. If it is newer, a download icon
appears in the status row. Tap there, then *Update to ...*: the new version is downloaded beside the
running one, and the device restarts into it. Settings are kept. The version running now is at the
bottom of the same screen.

A new version is on trial until it has reached GitHub, normally about 20 seconds after it starts. If
the device restarts or loses power before that, or cannot reach GitHub for 10 minutes, it goes back
to the version before and offers the new one again.

Only release builds look for updates. They have each board's standard apps, so a build of your own,
with other apps or settings, is left alone. To get one, write `dot-amoled_2_16-full.bin` from a
release, or build an unchanged checkout with `DOT_VERSION=v1.2.3` in the environment.

Devices flashed before this existed need one more flash over USB, which also changes the partition
layout. Delete any `firmware/sdkconfig*` you have from before first (not `sdkconfig.defaults`); the
build stops if it is too old. `dot-host` is not updated this way, and neither is the LCD 2.1 board, which has no Wi-Fi.

**To publish an update,** push a tag of the form `v1.2.3`, higher than the last one:

```bash
git tag v1.2.3 && git push origin v1.2.3
```

GitHub builds both boards and creates the release. `dot-<board>.bin` is what devices download;
`dot-<board>-full.bin` is for a new board, written at address 0, which erases its settings. A
release marked as a pre-release is not offered. Whoever can publish releases here controls what the
devices run, and they hold Wi-Fi passwords and a Claude token, so protect the account. A fork should
set its own repository under *Dot: Radios* in menuconfig.

## Quick start

**1. Flash the firmware.** Needs [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/index.html)
v6.0 or newer, active in your shell.

```bash
cd firmware
idf.py set-target esp32s3                    # first time only
idf.py menuconfig                            # Dot: Board picks the hardware, Dot: Apps the apps
idf.py -p /dev/ttyACM0 build flash monitor   # exit the monitor with Ctrl-]
```

**PlatformIO instead of `idf.py`:** `firmware/platformio.ini` has an environment per board.

```bash
cd firmware
pio run -e amoled_2_16 -t upload     # or -e lcd_2_1; pio device monitor
```

The board and its settings come from `firmware/boards/<env>.defaults`, on top of `sdkconfig.defaults`.

**2. Run the host.** Set up each app's data source first, as described in its README.

```bash
cd host
python3 -m venv .venv && source .venv/bin/activate
pip install -e ".[<app>]"                    # extras an app needs are in its README
dot-host                                     # all installed apps, or name some: dot-host ci cpu
dot-host install                             # or run the usage app in the background (Linux)
```

Only one process can hold the serial port, so close the monitor before starting the host.
More host options: [`host/README.md`](host/README.md).

## How it works

```
 host (Python)                                   device (ESP-IDF)
┌──────────────────────┐   USB serial   ┌─────────────────────────────┐
│ App.poll()           │ ─ "<PFX>:.." ─►│ serial_link → app.parse()   │
│                      │                │   app.update() → LVGL       │
│ App.on_command()     │ ◄─ "CMD:..." ─ │ touch → app_send_cmd()      │
└──────────────────────┘                └─────────────────────────────┘
```

The two halves of an app share a **prefix** and speak newline-terminated text:

| Direction | Line | Meaning |
|---|---|---|
| host → device | `<PREFIX>:<payload>` | app data. The format is the app's own. |
| host → device | `IMG:<w>x<h>:<bytes>:<rrggbb>` then `<bytes>` of raw RGB565 | an image and an accent color |
| device → host | `CMD:<name>` | a touch action, named by the app |
| device → host | `APP:<name>` | the app now on screen, sent on every swipe |
| host → device | `HELLO` | asks for an `APP:` line; the host sends it until answered |

The firmware routes each line to the active app if it starts with that app's `prefix`, and drops
the rest. The host polls only the app the device reports. `parse()` runs on the
serial task and stashes the data under a lock; the UI task then calls `update()` to render it, so
LVGL is only ever touched from one task. On the host, an app produces messages from `poll()` and
handles commands in `on_command()`.

The board layer hides the hardware: `board_init()` brings up the display, touch and LVGL, and
`board_set_brightness()` sets the backlight. Apps never see which board they run on.

## Layout

```
firmware/                    ESP-IDF project
├── components/board/        everything board-specific, behind board_init()
│   ├── lcd_2_1/             ST7701S RGB panel, CST820 touch, IO expander
│   ├── lcd_2_16/            CO5300 QSPI AMOLED, CST9217 touch, QMI8658 accelerometer
│   └── lvgl_port.c          LVGL display, input and tick
└── main/
    ├── main.c               startup
    ├── app.c, app.h         app registry, dispatch and the full-screen idle rule
    ├── serial_link.c        framing for the serial protocol
    ├── setup_link.c         the device's half of `dot-host setup`
    ├── settings.c           the Claude token, kept in flash
    ├── wifi.c, wifi_nets.h  saved networks: joining, switching and retrying
    ├── wifi_ui.c            the list of networks
    ├── radio.c              starts Wi-Fi and Bluetooth LE
    ├── status_ui.c          the status row
    ├── brightness.c         brightness steps on the PWR button
    └── apps/<name>/         <name>.c (data), <name>_ui.c (LVGL screen), README.md

setup/index.html             setup page for the browser (Web Serial), one file

host/                        Python package `dot_host`
├── dot_host/cli.py          dot-host entry point and poll loop
├── dot_host/runner.py       polls whichever app is on screen
├── dot_host/serial_link.py  serial port and command listener
├── dot_host/setup.py        `dot-host setup`
├── dot_host/setup_page.py   `dot-host setup --web`
├── dot_host/wifi_networks.py  networks this computer knows
├── dot_host/claude_token.py   makes a token with `claude setup-token`
├── dot_host/apps/           one module per app, with its data source
├── scripts/                 development helpers
└── tests/
```

## Adding an app

1. **Firmware:** create `firmware/main/apps/<name>/` with an `app_t` (copy an existing app as a
   starting point). Its `name` is the host's name for it. Add its sources to `main/CMakeLists.txt`,
   an option to `main/Kconfig.projbuild` and an `app_register()` to `main/main.c`. Build the UI on
   the screen passed to `create_ui()`, and if the app animates by itself, stop that in `suspend()`
   and restart it in `resume()`. An app may also
   grow into the full screen in `fullscreen()`, and change its whole screen at once with `app_fade()`.
2. **Host:** add `dot_host/apps/<name>.py` with an `App` subclass and list it in
   `dot_host/apps/__init__.py` ([details](host/README.md#writing-an-app)).
3. **Docs:** add a `README.md` next to the firmware app, following the existing ones: what it shows,
   host setup, protocol, files.

## Development

Python tests and linting are covered in [`host/README.md`](host/README.md#development). C is formatted
with [clang-format](.clang-format) (Google base, 4 spaces, 100 columns), pinned to the version in
`.pre-commit-config.yaml`:

```bash
find firmware -name '*.[ch]' -not -path '*/build/*' -not -path '*/managed_components/*' | xargs clang-format -i
```

`scripts/setup-hooks.sh` installs the pre-commit hooks (formatting, secret scan, conventional commits).

## Troubleshooting

- **Blank display:** watch `monitor` for errors during `board_init`. Check that *Dot: Board*
  matches your hardware.
- **No data on screen:** the host must run the app that is on screen (`dot-host` with no arguments
  runs them all), on the right port.
- **An app is missing from the swipe:** it is off in *Dot: Apps*. A `sdkconfig` made before apps
  could be combined has them off; enable them in `idf.py menuconfig`.
- **`Resource busy` on the port:** another process, often `idf.py monitor`, has it open.
- **AMOLED picture sideways or mirrored, or touch off:** the scan direction is the `0x36` entry in
  `lcd_2_16/board_amoled_2_16.c` and the touch flags are in `touch_init()` there.
- **AMOLED never rotates:** the log should say `qmi8658: accelerometer ready`. If it says the
  accelerometer was not found, the I2C address in `lcd_2_16/qmi8658.c` is wrong for your board.

App-specific problems are in each app's README.

## License

Apache 2.0 ([`LICENSE-APACHE`](LICENSE-APACHE)). The board code in `firmware/components/board/` derives
from Waveshare's and Espressif's Apache-licensed demo code; see [`NOTICE`](NOTICE).

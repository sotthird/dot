# dot-host

The desktop half of dot: it polls a data source and streams it to the display over USB
serial. Each app here pairs with the firmware app of the same name.

## Install

```bash
cd host
python3 -m venv .venv && source .venv/bin/activate
pip install -e .                  # core (pyserial)
pip install -e ".[<app>]"         # plus the extras an app needs, if it lists any
```

Each app's README, in `firmware/main/apps/<name>/`, says what it needs and how to set up its data
source.

## Run

```bash
dot-host                          # every app whose extras are installed
dot-host ci cpu usage             # or just these; python -m dot_host works too
dot-host setup                    # give the device its Wi-Fi networks and Claude token over USB

dot-host --port /dev/ttyACM1
dot-host install                  # run in the background from login on
```

The device reports which app is on screen and the host polls only that one; the others are on
standby until you swipe to them. Name the apps the firmware was built with. Without
`--port` the device is found by itself, and `--baud` defaults to `115200`. The host waits for the
device, and carries on when it is unplugged and plugged in again. Only one process can hold the port, so close
`idf.py monitor` first. Stop with `Ctrl+C`. Apps may add options of their own, which are
described in their READMEs.

The host polls once a second (`POLL_INTERVAL` in `dot_host/cli.py`). An app that talks to a
rate-limited service should throttle itself inside `poll()`.

## Run in the background

`dot-host install` (Linux with systemd) writes a user service that starts at every login and waits
for the device, so plugging it in is enough. It runs the `usage` app; name others to change that:
`dot-host install usage cpu`. It feeds whichever device is plugged in, one at a time, or only the one
`--port` names. For `ci`, run it in the repository to watch or name that with `--repo`. Run it again after changing your mind, or after moving the virtual environment.

When you plug in a device with no network and no token, dot-host opens the setup page in your browser
(Chrome, Edge or Brave), and lends it the USB port while you use it. `--no-setup-page` turns that off
when you run `dot-host` yourself.

The service holds the port. Pause it to flash the device, watch its log or run `dot-host setup`:

```bash
systemctl --user stop dot-host      # and start it again afterwards
journalctl --user -u dot-host -f    # what it is doing
dot-host install --remove           # undo
```

## Set up the device

Without Python, use the [setup page](../setup/index.html) in Chrome or Edge instead.

`dot-host setup` finds the device by itself and needs no other `dot-host` running. It offers the
networks this computer knows (NetworkManager on Linux; elsewhere it asks for the name and password),
then signs in to Claude in your browser if the device has no working token. The device tries each
network and the token before setup finishes. Run it again to add networks.

- `--web` does it in the browser: it opens the setup page with this computer's saved networks in the
  list. The page is served to this computer only, and a password is read when you click its network.
- `--ssid NAME` adds one network without the list, and `--port` picks the device.
- `--debug` shows the device's own log.

## Writing an app

Subclass `App` ([`dot_host/apps/base.py`](dot_host/apps/base.py)), add it to `_APPS` in
[`dot_host/apps/__init__.py`](dot_host/apps/__init__.py), and write the matching
firmware app. Any existing module in `dot_host/apps/` makes a good starting point.

- `start()`: one-time setup, for every app at startup.
- `on_activate()`: the app came on screen. Apps that only send on change should send again.
- `poll()`: returns the messages to send now: protocol lines (`str`) or binary payloads (`bytes`).
- `on_command(cmd)`: handles a `CMD:<cmd>` line sent back by the device.

## Development

```bash
pip install -e ".[dev,cpu,equity,spotify]"
pytest
ruff check . && ruff format .
```

Helper scripts live in `scripts/` and are described in the README of the app they serve.

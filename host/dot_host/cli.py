import argparse
import sys
import time
from collections.abc import Sequence

import serial

from .apps import APP_NAMES, App, AppUnavailable, create
from .runner import Runner
from .serial_link import SerialLink, device_ports

POLL_INTERVAL = 1.0  # seconds between poll cycles
RECONNECT_INTERVAL = 2.0  # seconds between looks for the device while it is unplugged


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="dot-host", description="Feed the apps on the dot display with data."
    )
    parser.add_argument(
        "apps",
        nargs="*",
        metavar="app",
        help=f"apps to run, from: {', '.join(APP_NAMES)} (default: all that are installed)",
    )
    parser.add_argument("-p", "--port", help="serial port (default: found by itself)")
    parser.add_argument("-b", "--baud", type=int, default=115200)
    parser.add_argument(
        "--repo",
        help="ci: repository to watch (default: $CI_REPO_DIR, else the current directory)",
    )
    args = parser.parse_args(argv)
    unknown = [name for name in args.apps if name not in APP_NAMES]
    if unknown:
        parser.error(f"unknown app {unknown[0]!r} (choose from {', '.join(APP_NAMES)})")
    return args


def create_apps(args: argparse.Namespace) -> dict[str, App]:
    """The apps asked for. With none named, every app whose packages are installed."""
    apps: dict[str, App] = {}
    for name in args.apps or APP_NAMES:
        options = {"repo_dir": args.repo} if name == "ci" else {}
        try:
            apps[name] = create(name, **options)
        except AppUnavailable as e:
            if args.apps:
                sys.exit(str(e))
            print(f"Skipping {name}: {e}")
    if not apps:
        sys.exit("No apps to run.")
    return apps


def connect(port: str | None, baud: int) -> SerialLink:
    """Wait for the device to be plugged in and free, saying once what is in the way."""
    said = ""
    while True:
        ports = [port] if port else device_ports()
        if len(ports) == 1:
            try:
                link = SerialLink(ports[0], baud)
                print(f"Connected to {ports[0]} at {baud} baud.")
                return link
            except (serial.SerialException, OSError) as e:
                problem = str(e)
        elif ports:
            problem = f"several devices found; choose one with --port: {', '.join(ports)}"
        else:
            problem = "no device found; plug it in over USB"
        if problem != said:
            print(f"Waiting for the device: {problem}")
            said = problem
        time.sleep(RECONNECT_INTERVAL)


def feed(link: SerialLink, runner: Runner) -> None:
    """Run the app on screen until the device is unplugged."""
    link.listen(runner.on_command, runner.device_showing)
    while not link.lost.is_set():
        started = time.monotonic()
        try:
            if not runner.known:
                link.send("HELLO\n")  # ask the device which app is on screen
            messages = runner.poll()
            for message in messages:
                link.send(message)
        except serial.SerialException:
            return
        runner.wait(max(0.0, POLL_INTERVAL - (time.monotonic() - started)))


def main(argv: Sequence[str] | None = None) -> None:
    argv = sys.argv[1:] if argv is None else list(argv)
    if argv[:1] == ["setup"]:
        from . import setup

        return setup.main(argv[1:])
    if argv[:1] == ["install"]:
        from . import install

        return install.main(argv[1:])
    args = parse_args(argv)
    apps = create_apps(args)
    runner = Runner(apps)

    for app in apps.values():
        app.start()
    print(f"Running {', '.join(apps)}; the one on the device's screen is active. Ctrl+C to stop.")

    try:
        while True:
            link = connect(args.port, args.baud)
            try:
                feed(link, runner)
            finally:
                link.close()
                runner.device_gone()
            print("The device is gone.")
    except KeyboardInterrupt:
        print("\nStopped.")

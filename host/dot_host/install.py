"""``dot-host install``: run dot-host in the background from login on, with systemd (Linux).

It waits for the device, so plugging it in is enough. Run it again to change the apps or port.
"""

import argparse
import os
import shutil
import subprocess
import sys
from collections.abc import Sequence
from pathlib import Path

from .apps import APP_NAMES
from .serial_link import device_ports

UNIT = "dot-host.service"
BY_ID = Path("/dev/serial/by-id")
KEPT = ("PATH", "CLAUDE_CONFIG_DIR")  # PATH finds `claude`, which systemd's own may not


def unit_path() -> Path:
    base = os.getenv("XDG_CONFIG_HOME")
    return (Path(base) if base else Path.home() / ".config") / "systemd" / "user" / UNIT


def quote(text: str) -> str:
    """One word of a unit file, taken literally."""
    escaped = text.replace("\\", "\\\\").replace('"', '\\"').replace("%", "%%")
    return f'"{escaped}"'


def stable_name(port: str) -> str:
    """The port's name by serial number, which stays the same when it is plugged in again."""
    try:
        for link in sorted(BY_ID.iterdir()):
            if link.resolve() == Path(port).resolve():
                return str(link)
    except OSError:
        pass
    return port


def unit_text(apps: Sequence[str], port: str | None, repo: str | None = None) -> str:
    command = [sys.executable, "-m", "dot_host", *apps]
    command += ["--port", port] if port else []
    command += ["--repo", repo] if repo else []
    environment = {"PYTHONUNBUFFERED": "1"} | {k: os.environ[k] for k in KEPT if k in os.environ}
    lines = [
        "[Unit]",
        "Description=dot-host: feeds the dot display over USB",
        "",
        "[Service]",
        "ExecStart=" + " ".join(quote(word).replace("$", "$$") for word in command),
        *(f"Environment={quote(f'{key}={value}')}" for key, value in environment.items()),
        "Restart=on-failure",
        "RestartSec=10",
        "",
        "[Install]",
        "WantedBy=default.target",
    ]
    return "\n".join(lines) + "\n"


def systemctl(*args: str) -> None:
    subprocess.run(["systemctl", "--user", *args], check=True)


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="dot-host install",
        description="Run dot-host in the background from login on (Linux with systemd).",
    )
    parser.add_argument(
        "apps", nargs="*", metavar="app", help=f"from: {', '.join(APP_NAMES)} (default: usage)"
    )
    parser.add_argument("-p", "--port", help="serial port (default: the device plugged in now)")
    parser.add_argument(
        "--repo",
        help="ci: repository to watch (default: $CI_REPO_DIR, else the current directory)",
    )
    parser.add_argument("--remove", action="store_true", help="stop it and undo the install")
    args = parser.parse_args(argv)
    unknown = [name for name in args.apps if name not in APP_NAMES]
    if unknown:
        parser.error(f"unknown app {unknown[0]!r} (choose from {', '.join(APP_NAMES)})")
    return args


def main(argv: Sequence[str] | None = None) -> None:
    args = parse_args(argv)
    if shutil.which("systemctl") is None:
        sys.exit("Error: this needs systemd. Elsewhere, have your system run `dot-host` at login.")
    path = unit_path()
    try:
        if args.remove:
            if not path.exists():
                sys.exit("dot-host is not installed in the background.")
            systemctl("disable", "--now", UNIT)
            path.unlink()
            systemctl("daemon-reload")
            print("Removed. dot-host no longer runs in the background.")
            return

        ports = [args.port] if args.port else device_ports()
        if len(ports) > 1:
            sys.exit(f"Error: several devices found; choose one with --port: {', '.join(ports)}")
        port = stable_name(ports[0]) if ports else None
        apps = args.apps or ["usage"]
        repo = None
        if "ci" in apps:  # the service starts in the home directory and without this environment
            chosen = args.repo or os.getenv("CI_REPO_DIR") or "."
            repo = str(Path(chosen).expanduser().resolve())
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(unit_text(apps, port, repo))
        systemctl("daemon-reload")
        systemctl("enable", UNIT)
        systemctl("restart", UNIT)
    except (OSError, subprocess.CalledProcessError) as e:
        sys.exit(f"Error: {e}")
    print(
        f"Installed {path}. It runs now and after every login, for "
        f"{port or 'whichever device is plugged in'}.\n"
        "  log:                    journalctl --user -u dot-host -f\n"
        "  before flashing/setup:  systemctl --user stop dot-host   (then start)\n"
        "  undo:                   dot-host install --remove"
    )

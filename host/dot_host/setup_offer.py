"""Opens the setup page by itself when a device that has nothing set up is plugged in.

dot-host holds the USB port that the page needs, so the page borrows it: ``PortLoan``.
"""

import os
import shutil
import subprocess
import sys
import threading
import time
import webbrowser
from collections.abc import Callable
from typing import Protocol

LEASE = 150.0  # seconds without a word from the page before the port is taken back; a browser may
# slow a hidden page down to one call a minute
ASK_INTERVAL = 5.0  # seconds between looks; a device that just started has not joined yet
ASK_TIMES = 8  # then it is older firmware, which does not answer
LOOKS = 2  # in a row that find nothing set up
REPEAT = 30.0  # seconds before the page is opened again, for a cable that flickers


class Link(Protocol):
    def send(self, data: str | bytes) -> None: ...
    def close(self) -> None: ...


class PortLoan:
    """Who has the USB port: dot-host, or the setup page for as long as it keeps asking."""

    def __init__(self, clock: Callable[[], float] = time.monotonic) -> None:
        self._clock = clock
        self._lock = threading.Lock()
        self._until = 0.0
        self._link: Link | None = None

    def hold(self, link: Link) -> bool:
        """dot-host opened the port. False if the page asked for it meanwhile."""
        with self._lock:
            if self._clock() < self._until:
                return False
            self._link = link
            return True

    def let_go(self) -> None:
        with self._lock:
            self._link = None

    def take(self) -> None:
        """For the page, which has to say so again within LEASE. The port is free on return."""
        with self._lock:
            self._until = self._clock() + LEASE
            link, self._link = self._link, None
            if link:
                link.close()

    def give_back(self) -> None:
        with self._lock:
            self._until = 0.0

    @property
    def lent(self) -> bool:
        with self._lock:
            return self._clock() < self._until


def nothing_set_up(line: str) -> bool | None:
    """Whether a ``CFG:STATUS`` line is from a device with no network and no token; None if it is
    no such line."""
    fields = line.split("|")
    if fields[0] != "CFG:STATUS" or len(fields) != 6:
        return None
    return fields[1] == "off" and fields[5] == "none"


class SetupOffer:
    """Call plugged_in(), then step() every second or so while connected."""

    def __init__(
        self, open_page: Callable[[], bool], clock: Callable[[], float] = time.monotonic
    ) -> None:
        self._open_page = open_page
        self._clock = clock
        self._opened_at = float("-inf")
        self._asked = ASK_TIMES
        self._empty = 0
        self._next = 0.0
        self._status: bool | None = None

    def plugged_in(self) -> None:
        """Only for a device that was unplugged, not one whose port the page gave back."""
        self._asked = self._empty = 0
        self._next = 0.0
        self._status = None

    def on_status(self, line: str) -> None:
        """From the serial thread."""
        self._status = nothing_set_up(line)

    def step(self, link: Link) -> None:
        status, self._status = self._status, None
        if status is not None:
            self._empty = self._empty + 1 if status else 0
            if not status:
                self._asked = ASK_TIMES
        now = self._clock()
        if self._empty >= LOOKS:
            if now - self._opened_at < REPEAT:
                self._asked = ASK_TIMES
            elif self._open_page():
                self._opened_at = now
                self._asked = ASK_TIMES
            else:  # no desktop yet, just after login: look again until there is
                self._asked = 0
            self._empty = 0
        if self._asked < ASK_TIMES and now >= self._next:
            self._asked += 1
            self._next = now + ASK_INTERVAL
            link.send("CFG:STATUS\n")


def open_browser(url: str) -> bool:
    """False if there is no desktop to open it on."""
    if not sys.platform.startswith("linux") or not shutil.which("systemd-run"):
        return webbrowser.open(url)
    # As a unit of its own: a service does not know the desktop's settings if it started before it,
    # and a browser started from one would be closed along with it.
    try:
        known = subprocess.run(
            ["systemctl", "--user", "show-environment"],
            capture_output=True,
            text=True,
            timeout=10,
            check=True,
        ).stdout
        if not any(line.startswith(("DISPLAY=", "WAYLAND_DISPLAY=")) for line in known.split("\n")):
            return bool(os.environ.get("DISPLAY")) and webbrowser.open(url)
        command = ["systemd-run", "--user", "--quiet", "--collect", "--property=KillMode=process"]
        # The description would otherwise put the secret address in the log
        command += ["--description=dot-host setup page", "xdg-open", url]
        subprocess.run(command, timeout=10, check=True, capture_output=True)
    except (OSError, subprocess.SubprocessError):
        return webbrowser.open(url)
    return True

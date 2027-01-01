"""``dot-host setup``: give the device its Wi-Fi networks and Claude token over USB.

It copies networks this computer already knows, signs in to Claude in the browser, and has the
device try both before it finishes. Run it again to add networks. Everything is stored in the
device's flash, not built into the firmware, and secrets are never printed.
"""

import argparse
import getpass
import re
import sys
import time
from collections.abc import Callable, Sequence
from dataclasses import dataclass
from typing import TypeVar

import serial

from . import claude_token
from .serial_link import device_ports, discard_input, release_reset, write
from .wifi_networks import Network, saved_networks, saved_password

REPLY_TIMEOUT = 2.5  # seconds to wait for the device to answer a line
REPLY_TRIES = 3
READY_TIMEOUT = 15.0  # seconds to wait for the firmware to come up after the port opens
JOIN_TIMEOUT = 60.0  # the device tries twice, for up to 20 s each
SETTLE_TIMEOUT = 40.0  # to get back on some network after a failed one
TOKEN_TIMEOUT = 60.0
POLL_INTERVAL = 0.5
MAX_NETWORKS = 8  # what the device remembers
MAX_SSID, MAX_PASSWORD, MAX_TOKEN = 32, 64, 199  # bytes
PASSWORD_TRIES = 3

Say = Callable[[str], None]
T = TypeVar("T")


class SetupError(Exception):
    pass


@dataclass(frozen=True)
class Status:
    wifi: str  # off, joining, connected or unsupported
    ssid: str  # joined, or being joined
    fail: str  # none, password, not_found or other
    fail_ssid: str
    token: str  # none, untested, testing, ok, rejected, unreachable or unsupported


def _hex(text: str) -> str:
    return text.encode().hex()


def _unhex(text: str) -> str:
    return bytes.fromhex(text).decode(errors="replace")


class Device:
    """The device's half is ``setup_link.c``, which describes the lines."""

    def __init__(self, ser: serial.Serial, debug: Say | None = None):
        self._ser = ser
        self._debug = debug or (lambda _: None)

    def _readline(self) -> str:
        line = self._ser.readline().decode(errors="replace").strip()
        # The device's log shares the wire and can run into the start of an answer
        answer = re.search(r"(?:CFG|APP):.*", line)
        if line and not (answer and answer[0].startswith("CFG:")):
            self._debug(f"   {line}")
        return answer[0] if answer else line

    def _write(self, line: str) -> None:
        write(self._ser, f"{line}\n".encode())

    def _ask(self, line: str, pick: Callable[[str], T | None], what: str) -> T:
        """Send `line` and return the first answer that `pick` makes something of. A lost or garbled
        answer is asked for again: asking for the same thing twice does no harm."""
        discard_input(self._ser)  # a late answer to an earlier line
        for _ in range(REPLY_TRIES):
            self._write(line)
            deadline = time.monotonic() + REPLY_TIMEOUT
            while time.monotonic() < deadline:
                found = pick(self._readline())
                if found is not None:
                    return found
        raise SetupError(f"no answer for {what}")

    def wait_ready(self) -> None:
        """Opening the port can reset the board; say ``HELLO`` until the firmware answers."""
        deadline = time.monotonic() + READY_TIMEOUT
        while time.monotonic() < deadline:
            self._write("HELLO")
            while line := self._readline():  # the boot log comes first; read until it goes quiet
                if line.startswith("APP:"):
                    return
        raise SetupError(
            "the device is not answering; is it running this firmware, "
            "and is nothing else using the port?"
        )

    def send(self, key: str, *values: str) -> bool:
        """Send ``CFG:<key>|<values>``. True for ``CFG:OK``, False for ``CFG:ERR``.
        The answer names the command, except from older firmware."""
        line = "|".join((f"CFG:{key}", *values))
        if any(ord(c) < 32 for c in line):
            raise SetupError(f"{key}: value has a line break or control character")
        answers = {"CFG:OK": True, "CFG:ERR": False}
        answers |= {f"{answer}|{key}": ok for answer, ok in answers.items()}
        return self._ask(line, answers.get, key)

    def status(self) -> Status:
        def pick(line: str) -> Status | None:
            if line == "CFG:ERR":
                raise SetupError("the device runs older firmware; flash the current one first")
            fields = line.split("|")
            if fields[0] != "CFG:STATUS" or len(fields) != 6:
                return None
            try:
                return Status(fields[1], _unhex(fields[2]), fields[3], _unhex(fields[4]), fields[5])
            except ValueError:  # garbled
                return None

        return self._ask("CFG:STATUS", pick, "the status")

    def wait_for(self, done: Callable[[Status], bool], timeout: float) -> Status:
        """Poll until `done`, or until time is up; either way, the last status."""
        deadline = time.monotonic() + timeout
        while True:
            status = self.status()
            if done(status) or time.monotonic() >= deadline:
                return status
            time.sleep(POLL_INTERVAL)

    def add_network(self, ssid: str, password: str) -> None:
        if len(ssid.encode()) > MAX_SSID or len(password.encode()) > MAX_PASSWORD:
            raise SetupError(f"{ssid}: the name or password is too long for Wi-Fi")
        if not self.send("wifi_add", _hex(ssid), _hex(password)):
            raise SetupError(
                f"the device could not save {ssid}. It remembers {MAX_NETWORKS} networks: to make "
                "room, tap the icons at the bottom of its screen and hold a network to forget it"
            )

    def try_network(self, ssid: str) -> str:
        """Switch to a saved network. ``none`` if it worked, else the reason it did not."""
        if not self.send("wifi_join", _hex(ssid)):
            return "other"

        def settled(s: Status) -> bool:
            joined = s.wifi == "connected" and s.ssid == ssid
            return joined or (s.fail != "none" and s.fail_ssid == ssid)

        status = self.wait_for(settled, JOIN_TIMEOUT)
        if status.wifi == "connected" and status.ssid == ssid:
            return "none"
        return status.fail if status.fail_ssid == ssid and status.fail != "none" else "other"

    def test_token(self) -> str:
        self.send("token_test")
        return self.wait_for(lambda s: s.token != "testing", TOKEN_TIMEOUT).token


def ask(prompt: str, secret: bool = False) -> str:
    # A name or password may begin or end with a space
    return (getpass.getpass if secret else input)(prompt)


def ask_password(prompt: str) -> str:
    """A password that Wi-Fi can have at all; "" for none."""
    while True:
        password = ask(prompt, secret=True)
        size = len(password.encode())
        if size == MAX_PASSWORD and re.fullmatch(r"[0-9a-fA-F]+", password):
            return password  # the key itself
        if size == 0 or 8 <= size < MAX_PASSWORD:
            return password
        prompt = "Wi-Fi passwords have 8 to 63 characters. Type it again: "


def find_port() -> str:
    ports = device_ports()
    if not ports:
        raise SetupError("no device found; plug it in over USB, or name its port with --port")
    if len(ports) > 1:
        raise SetupError(f"several devices found; choose one with --port: {', '.join(ports)}")
    return ports[0]


def parse_choice(answer: str, count: int) -> list[int] | None:
    """Indexes chosen by an answer such as ``1,3`` or ``all``; None if it makes no sense."""
    if answer.strip().lower() == "all":
        chosen = list(range(count))
    else:
        try:
            numbers = [int(part) for part in answer.replace(",", " ").split()]
        except ValueError:
            return None
        if any(not 1 <= n <= count for n in numbers):
            return None
        chosen = [n - 1 for n in dict.fromkeys(numbers)]
    return chosen if chosen and len(chosen) <= MAX_NETWORKS else None


def choose_networks(known: Sequence[Network], say: Say = print) -> list[Network]:
    if not known:
        ssid = ask("Wi-Fi network name (Enter to skip): ")
        return [Network(ssid)] if ssid else []

    say("\nWi-Fi networks this computer knows:")
    for i, network in enumerate(known, 1):
        say(f"  {i}  {network.ssid}{'  (current)' if network.current else ''}")
    say(f"Choose up to {MAX_NETWORKS}, e.g. 1,3 or all. 't' to type another name, 's' to skip.")
    default = "1" if known[0].current else "s"
    while True:
        answer = ask(f"Copy to the device [{default}]: ").strip() or default
        if answer == "s":
            return []
        if answer == "t":
            ssid = ask("Wi-Fi network name: ")
            return [Network(ssid)] if ssid else []
        chosen = parse_choice(answer, len(known))
        if chosen is not None:
            return [known[i] for i in chosen]
        say("Please answer with numbers from the list.")


def set_up_networks(device: Device, networks: Sequence[Network], say: Say = print) -> None:
    """Save every network, then try each. The first one goes last, so the device stays on it."""
    for network in networks:
        password = saved_password(network)
        if network.secured and not password:
            password = ask_password(f"Password for {network.ssid} (hidden, empty if open): ")
        device.add_network(network.ssid, password)

    for network in reversed(networks):
        ssid = network.ssid
        say(f"{ssid}: connecting...")
        for tries_left in reversed(range(PASSWORD_TRIES)):
            result = device.try_network(ssid)
            if result != "password" or not tries_left:
                break
            password = ask_password(f"{ssid}: wrong password. Type it again (Enter to skip): ")
            if not password:
                break
            device.add_network(ssid, password)
        say(
            {
                "none": f"{ssid}: connected",
                "password": f"{ssid}: wrong password. Run setup again to correct it",
                "not_found": f"{ssid}: saved, but not in range. The device only sees 2.4 GHz "
                "networks, not 5 GHz ones",
            }.get(result, f"{ssid}: saved, but the device could not connect")
        )


def obtain_token(say: Say = print) -> str:
    """A new token from the browser sign-in or pasted; "" to do without."""
    if claude_token.can_create():
        say("\nThe device needs a Claude token of its own to work without this computer.")
        pasted = ask("Press Enter to sign in with your browser, or paste a token (hidden): ", True)
        if pasted.strip():
            return pasted.strip()
        token = claude_token.create()
        if token:
            return token
        say("\nCould not pick the token out of that.")
    else:
        say(
            "\nMake a Claude token with `claude setup-token`, where you are signed in to Claude Code."
        )
    return ask("Paste the token (hidden, Enter to skip): ", True).strip()


def set_up_token(device: Device, say: Say = print) -> bool:
    """Make sure the device has a token that works. False if it is left without one."""
    status = device.status()
    if status.token == "unsupported":
        return True
    online = status.wifi == "connected"
    state = status.token
    if online and state != "none":
        say("Claude token: checking the one on the device...")
        state = device.test_token()

    while state in ("none", "rejected"):
        if state == "rejected":
            say("Claude token: not accepted by Claude")
        token = obtain_token(say)
        if not token:
            say("Claude token: skipped")
            return False
        if len(token.encode()) > MAX_TOKEN:
            say(f"That is not a token: it is longer than {MAX_TOKEN} characters.")
            continue
        if not device.send("claude_tok", token):
            raise SetupError("the device could not save the token")
        say("Claude token: checking...")
        state = device.test_token() if online else "untested"

    say(
        "Claude token: works"
        if state == "ok"
        else "Claude token: saved, but not checked, as the device cannot reach Claude yet"
    )
    return True


def run(device: Device, ssid: str | None = None, say: Say = print) -> bool:
    """The whole setup. False if something the device needs is still missing."""
    if device.status().wifi == "unsupported":
        raise SetupError("this device's firmware has no Wi-Fi, so there is nothing to set up")
    networks = [Network(ssid)] if ssid else choose_networks(saved_networks(), say)
    set_up_networks(device, networks, say)

    status = device.status()
    if status.wifi == "joining":  # going back to a network that works
        status = device.wait_for(lambda s: s.wifi == "connected", SETTLE_TIMEOUT)
    has_token = set_up_token(device, say)
    if status.wifi == "connected":
        say(f"\nThe device is on {status.ssid}.")
    else:
        say("\nThe device is not on any network yet.")
    return has_token and status.wifi == "connected"


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog="dot-host setup",
        description="Give the device its Wi-Fi networks and Claude token over USB. Run it again "
        "to add networks.",
    )
    parser.add_argument("-p", "--port", help="serial port (default: found by itself)")
    parser.add_argument("-b", "--baud", type=int, default=115200)
    parser.add_argument("--ssid", help="add this network instead of choosing from a list")
    parser.add_argument(
        "--web", action="store_true", help="use the setup page in your browser (Chrome or Edge)"
    )
    parser.add_argument("--debug", action="store_true", help="show the device's own log")
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> None:
    args = parse_args(argv)
    if args.web:
        from . import setup_page

        return setup_page.main()
    try:
        port = args.port or find_port()
        with serial.Serial(port, args.baud, timeout=1, exclusive=True) as ser:
            release_reset(ser)
            device = Device(ser, print if args.debug else None)
            print(f"Found the device on {port}.")
            device.wait_ready()
            complete = run(device, args.ssid)
    except serial.SerialException as e:
        sys.exit(
            f"Error: {e}\nClose anything else using the port (e.g. `pio device monitor`, "
            "`dot-host`) and retry. If you ran `dot-host install`, pause it with "
            "`systemctl --user stop dot-host` and start it again afterwards."
        )
    except SetupError as e:
        sys.exit(f"Error: {e}")
    except (KeyboardInterrupt, EOFError):
        sys.exit("\nStopped. What was already saved stays on the device.")
    if not complete:
        sys.exit("Setup is not complete; run `dot-host setup` again when ready.")
    print("Done. You can unplug it.")

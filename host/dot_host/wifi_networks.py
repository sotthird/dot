"""The Wi-Fi networks this computer already knows, so ``dot-host setup`` can copy them.

Only NetworkManager (Linux) is read, through ``nmcli``. Elsewhere the list is empty and setup asks
for the network instead. Passwords are read one at a time, only for the networks that were chosen.
"""

import shutil
import subprocess
from dataclasses import dataclass

NMCLI_TIMEOUT = 60.0  # seconds; reading a password can make the system ask for permission
PERSONAL = {"wpa-psk", "sae"}  # one shared password, which is all the device can use


@dataclass(frozen=True)
class Network:
    ssid: str
    uuid: str = ""  # NetworkManager's name for it; empty if the user typed it
    secured: bool = True
    current: bool = False


def _nmcli(*args: str) -> list[str]:
    """nmcli's output lines, unescaped; none if it is missing or fails."""
    if not shutil.which("nmcli"):
        return []
    try:
        done = subprocess.run(
            ["nmcli", "-e", "no", *args],
            capture_output=True,
            text=True,
            timeout=NMCLI_TIMEOUT,
            check=True,
        )
    except (subprocess.SubprocessError, OSError):
        return []
    return done.stdout.split("\n")[:-1]


def _read(uuid: str, field: str, secret: bool = False) -> str:
    show = ("-s",) if secret else ()
    lines = _nmcli(*show, "-g", field, "connection", "show", "uuid", uuid)
    return lines[0] if lines else ""


def saved_networks() -> list[Network]:
    """Saved networks the device could join: the current one first, then the most recently used."""
    rows = []
    for line in _nmcli("-t", "-f", "UUID,TYPE,ACTIVE,TIMESTAMP", "connection", "show"):
        uuid, kind, active, last_used = line.split(":")
        if kind == "802-11-wireless":
            rows.append((active == "yes", int(last_used or 0), uuid))

    networks: dict[str, Network] = {}
    for active_now, _, uuid in sorted(rows, reverse=True):
        ssid = _read(uuid, "802-11-wireless.ssid")
        security = _read(uuid, "802-11-wireless-security.key-mgmt")
        if not ssid or ssid in networks or (security and security not in PERSONAL):
            continue
        if _read(uuid, "802-11-wireless.mode") == "ap":  # this computer's own hotspot
            continue
        networks[ssid] = Network(ssid, uuid, bool(security), active_now)
    return list(networks.values())


def saved_password(network: Network) -> str:
    """The password, or "" if there is none or the system will not give it."""
    if not network.uuid or not network.secured:
        return ""
    return _read(network.uuid, "802-11-wireless-security.psk", secret=True)

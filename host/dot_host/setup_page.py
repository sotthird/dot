"""``dot-host setup --web``: the setup page, plus the Wi-Fi networks this computer has saved.

A browser may not read those, so this serves ``setup/index.html`` to it with their names filled in,
and gives out a password when one is clicked. It listens on this computer only, at an address with a
secret in it, so other users and other websites cannot ask. The page itself talks to the device.
"""

import json
import secrets
import sys
import threading
import time
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from .setup_offer import PortLoan, open_browser
from .wifi_networks import Network, saved_networks, saved_password

PAGE = Path(__file__).parents[2] / "setup" / "index.html"
SLOT = '<script type="application/json" id="computer">null</script>'
POLICY = "default-src 'none';"


def render(page: str, networks: list[Network]) -> str:
    names = [{"id": n.uuid, "ssid": n.ssid, "secured": n.secured} for n in networks]
    # A network can be called anything, including "</script>"
    data = json.dumps(names).replace("<", "\\u003c")
    for wanted in (SLOT, POLICY):
        if page.count(wanted) != 1:
            raise ValueError(f"the setup page has no {wanted}")
    # It may ask this server for a password, and still nothing else
    return page.replace(SLOT, SLOT.replace("null", data)).replace(
        POLICY, f"{POLICY} connect-src 'self';"
    )


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, page: str, networks: list[Network], loan: PortLoan | None = None):
        super().__init__(("127.0.0.1", 0), Handler)
        self.loan = loan
        self.used_at = time.monotonic()
        self.page = render(page, networks).encode()
        self.networks = {n.uuid: n for n in networks}
        self.host = f"127.0.0.1:{self.server_port}"
        self.path = f"/{secrets.token_urlsafe(24)}/"
        self.url = f"http://{self.host}{self.path}"


class Handler(BaseHTTPRequestHandler):
    server: Server

    def log_message(self, format: str, *args: object) -> None:
        pass  # it would print the secret address

    def _answer(self, status: int, body: bytes = b"", kind: str = "text/plain") -> None:
        self.send_response(status)
        self.send_header("Content-Type", f"{kind}; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.end_headers()
        self.wfile.write(body)

    def _asked_for(self, path: str) -> bool:
        # The Host check stops a website that points its own name at this computer
        if self.headers.get("Host") != self.server.host or not secrets.compare_digest(
            self.path.encode(), path.encode()
        ):
            return False
        self.server.used_at = time.monotonic()
        return True

    def do_GET(self) -> None:
        if self._asked_for(self.server.path):
            self._answer(200, self.server.page, "text/html")
        else:
            self._answer(404)

    def do_POST(self) -> None:
        about_port = self.server.loan is not None and self._asked_for(self.server.path + "port")
        if self.headers.get("Origin") != f"http://{self.server.host}" or not (
            about_port or self._asked_for(self.server.path + "password")
        ):
            return self._answer(404)
        length = self.headers.get("Content-Length", "")
        if not length.isdecimal() or int(length) > 200:
            return self._answer(400)
        body = self.rfile.read(int(length)).decode(errors="replace")
        if about_port and self.server.loan:
            if body not in ("take", "give"):
                return self._answer(400)
            if body == "take":
                self.server.loan.take()
            else:
                self.server.loan.give_back()
            return self._answer(200)
        network = self.server.networks.get(body)
        if network is None:
            return self._answer(404)
        self._answer(200, saved_password(network).encode())


class Background:
    """The page for a dot-host that is running: served from when it is opened until it has not been
    used for a while."""

    IDLE = 30 * 60.0

    def __init__(self, loan: PortLoan) -> None:
        self._loan = loan
        self._server: Server | None = None

    def open(self) -> bool:
        try:
            page = PAGE.read_text(encoding="utf-8")
        except OSError:
            print(f"This device is not set up, but the setup page is not at {PAGE}.")
            return True  # trying again will not help
        self.close()
        server = Server(page, saved_networks(), self._loan)
        if not open_browser(server.url):
            server.server_close()
            return False
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self._server = server
        print("This device is not set up yet: opened the setup page in the browser.")
        return True

    def close_if_idle(self) -> None:
        if self._server and time.monotonic() - self._server.used_at > self.IDLE:
            self.close()

    def close(self) -> None:
        if self._server:
            self._server.shutdown()
            self._server.server_close()
            self._server = None


def main() -> None:
    try:
        page = PAGE.read_text(encoding="utf-8")
    except OSError:
        sys.exit(f"Error: the setup page is not at {PAGE}; run this from a copy of the repository.")
    networks = saved_networks()
    with Server(page, networks) as server:
        print(f"This computer has {len(networks)} saved networks the device could use.")
        print(
            f"Opening the setup page. If it is not in Chrome or Edge, open it there:\n{server.url}"
        )
        print("Press Ctrl+C here when you are done.")
        webbrowser.open(server.url)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            print()

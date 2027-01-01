"""``dot-host setup --web``: the setup page, plus the Wi-Fi networks this computer has saved.

A browser may not read those, so this serves ``setup/index.html`` to it with their names filled in,
and gives out a password when one is clicked. It listens on this computer only, at an address with a
secret in it, so other users and other websites cannot ask. The page itself talks to the device.
"""

import json
import secrets
import sys
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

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

    def __init__(self, page: str, networks: list[Network]):
        super().__init__(("127.0.0.1", 0), Handler)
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
        return self.headers.get("Host") == self.server.host and secrets.compare_digest(
            self.path.encode(), path.encode()
        )

    def do_GET(self) -> None:
        if self._asked_for(self.server.path):
            self._answer(200, self.server.page, "text/html")
        else:
            self._answer(404)

    def do_POST(self) -> None:
        origin = self.headers.get("Origin")
        if not self._asked_for(self.server.path + "password") or origin != (
            f"http://{self.server.host}"
        ):
            return self._answer(404)
        length = self.headers.get("Content-Length", "")
        if not length.isdecimal() or int(length) > 200:
            return self._answer(400)
        network = self.server.networks.get(self.rfile.read(int(length)).decode(errors="replace"))
        if network is None:
            return self._answer(404)
        self._answer(200, saved_password(network).encode())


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

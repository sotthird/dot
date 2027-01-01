import http.client
import json
import re
import threading

import pytest

from dot_host import setup_page
from dot_host.wifi_networks import Network

NETWORKS = [
    Network("Home", "u1"),
    Network("</script><b>", "u2"),
    Network("Café", "u3", secured=False),
]


@pytest.fixture
def server(monkeypatch):
    monkeypatch.setattr(setup_page, "saved_password", lambda n: f"pässword of {n.ssid}")
    with setup_page.Server(setup_page.PAGE.read_text(encoding="utf-8"), NETWORKS) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        yield server
        server.shutdown()


def request(server, method, path, body=None, **headers):
    connection = http.client.HTTPConnection("127.0.0.1", server.server_port, timeout=5)
    connection.request(method, path, body, headers)
    reply = connection.getresponse()
    return reply.status, reply.read().decode()


def ask(server, body, **changed):
    headers = {"Origin": f"http://{server.host}"} | changed
    return request(server, "POST", server.path + "password", body, **headers)


def test_page_has_the_names_but_no_password(server):
    status, page = request(server, "GET", server.path)
    assert status == 200 and "pässword" not in page
    data = re.search(r'id="computer">(.*?)</script>', page)
    assert [n["ssid"] for n in json.loads(data.group(1))] == ["Home", "</script><b>", "Café"]
    assert "connect-src 'self'" in page


def test_password_of_the_network_that_was_clicked(server):
    assert ask(server, "u1") == (200, "pässword of Home")


def test_strangers_get_nothing(server):
    assert ask(server, "unknown")[0] == 404
    assert ask(server, "u1", Origin="https://example.com")[0] == 404
    assert ask(server, "u1", Host="example.com")[0] == 404
    assert request(server, "POST", server.path + "password", "u1")[0] == 404  # no Origin
    assert request(server, "POST", "/guess/password", "u1")[0] == 404
    assert request(server, "GET", "/")[0] == 404
    assert request(server, "GET", server.path, Host="example.com")[0] == 404
    assert ask(server, "x" * 201)[0] == 400

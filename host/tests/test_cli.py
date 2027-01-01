"""Waiting for the device, and carrying on after it was unplugged."""

import threading

import pytest
import serial

from dot_host import cli
from dot_host.apps import App
from dot_host.runner import Runner
from dot_host.serial_link import SerialLink, release_reset
from dot_host.setup_offer import PortLoan, SetupOffer


class Fake(App):
    def poll(self):
        return ["X:1\n"]


class FakeLink:
    def __init__(self, fail_after: int):
        self.lost = threading.Event()
        self.sent: list[str] = []
        self.fail_after = fail_after
        self.closed = False

    def listen(self, on_command, on_app, on_status):
        self.on_app = on_app

    def send(self, data):
        if len(self.sent) >= self.fail_after:
            raise serial.SerialException("gone")
        self.sent.append(data)
        if data == "HELLO\n":
            self.on_app("x")

    def close(self):
        self.closed = True


def test_says_hello_again_after_the_device_comes_back(monkeypatch):
    links = [FakeLink(3), FakeLink(3)]
    waiting = list(links)

    def connect(port, baud, loan, on_unplugged):
        if not waiting:
            raise KeyboardInterrupt
        return waiting.pop(0)

    monkeypatch.setattr(cli, "connect", connect)
    monkeypatch.setattr(cli, "POLL_INTERVAL", 0.0)
    monkeypatch.setattr(cli, "create_apps", lambda args: {"x": Fake()})
    cli.main(["--no-setup-page"])
    for link in links:
        assert [line for line in link.sent if line != "CFG:STATUS\n"][:2] == ["HELLO\n", "X:1\n"]
        assert link.closed


def test_feed_stops_when_the_link_is_lost():
    link = FakeLink(99)
    link.lost.set()
    cli.feed(link, Runner({}), SetupOffer(lambda: True))
    assert link.sent == []


def test_connect_waits_and_says_why_once(monkeypatch, capsys):
    ports = iter([[], [], ["a"], ["b", "a"]])
    opened = iter([serial.SerialException("busy"), "link of a"])

    def open_link(port, baud):
        assert port == "a"
        result = next(opened)
        if isinstance(result, Exception):
            raise result
        return result

    monkeypatch.setattr(cli, "device_ports", lambda: next(ports))
    monkeypatch.setattr(cli, "SerialLink", open_link)
    monkeypatch.setattr(cli, "RECONNECT_INTERVAL", 0)
    unplugged = []
    assert cli.connect(None, 115200, PortLoan(), lambda: unplugged.append(1)) == "link of a"
    assert len(unplugged) >= 2
    out = capsys.readouterr().out
    assert out.count("no device found") == 1
    assert "busy" in out and "(not b)" in out


def test_the_link_notices_an_unplug(monkeypatch):
    class Unplugged:
        def read(self, size):
            raise serial.SerialException("device disconnected")

    monkeypatch.setattr(serial, "Serial", lambda *args, **options: Unplugged())
    link = SerialLink("port", 115200)
    assert not link.lost.is_set()
    link.listen(lambda _: None, lambda _: None)
    assert link.lost.wait(5)


def test_opening_the_port_never_passes_through_the_reset_state():
    class Lines:
        def __init__(self):
            self.__dict__.update(dtr=True, rts=True)

        def __setattr__(self, name, value):
            self.__dict__[name] = value
            assert self.dtr or not self.rts

    lines = Lines()
    release_reset(lines)
    assert not lines.dtr and not lines.rts


def test_an_unplug_while_writing_is_a_serial_error(monkeypatch):
    termios = pytest.importorskip("termios")

    class Pulled:
        def write(self, data):
            return len(data)

        def flush(self):
            raise termios.error(5, "Input/output error")

    monkeypatch.setattr(serial, "Serial", lambda *args, **options: Pulled())
    with pytest.raises(serial.SerialException):
        SerialLink("port", 115200).send("HELLO\n")

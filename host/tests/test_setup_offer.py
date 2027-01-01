"""The setup page opens by itself for a device that is not set up, and borrows its port."""

import pytest

from dot_host import cli, setup_offer
from dot_host.setup_offer import ASK_TIMES, LEASE, REPEAT, PortLoan, SetupOffer, nothing_set_up

EMPTY = "CFG:STATUS|off||none||none"
READY = "CFG:STATUS|connected|486f6d65|none||ok"


class Clock:
    now = 1000.0

    def __call__(self):
        return self.now


class Link:
    def __init__(self, offer=None, status=None):
        self.offer, self.status = offer, status
        self.asked = 0
        self.closed = False

    def send(self, data):
        assert data == "CFG:STATUS\n"
        self.asked += 1
        if self.status:
            self.offer.on_status(self.status)

    def close(self):
        self.closed = True


@pytest.fixture
def clock():
    return Clock()


def run(offer, link, clock, seconds=120):
    for _ in range(seconds):
        offer.step(link)
        clock.now += 1


@pytest.mark.parametrize(
    ("line", "empty"),
    [
        (EMPTY, True),
        (READY, False),
        ("CFG:STATUS|joining|486f6d65|none||none", False),
        ("CFG:STATUS|off||none||untested", False),
        ("CFG:STATUS|unsupported||none||unsupported", False),
        ("CFG:STATUS|off", None),
        ("CFG:OK", None),
    ],
)
def test_nothing_set_up(line, empty):
    assert nothing_set_up(line) is empty


def test_opens_once_each_time_an_empty_device_is_plugged_in(clock):
    opened = []
    offer = SetupOffer(lambda: opened.append(clock.now) or True, clock)
    offer.plugged_in()
    link = Link(offer, EMPTY)
    run(offer, link, clock)
    assert len(opened) == 1 and link.asked == 2
    run(offer, link, clock)  # the page gave the port back
    assert len(opened) == 1
    offer.plugged_in()
    run(offer, link, clock)
    assert len(opened) == 2


def test_a_flickering_cable_does_not_open_many(clock):
    opened = []
    offer = SetupOffer(lambda: opened.append(1) or True, clock)
    for _ in range(3):
        offer.plugged_in()
        run(offer, Link(offer, EMPTY), clock, int(REPEAT / 4))
    assert len(opened) == 1


def test_waits_for_a_desktop(clock):
    answers = [False, False, True]
    offer = SetupOffer(lambda: answers.pop(0), clock)
    offer.plugged_in()
    run(offer, Link(offer, EMPTY), clock)
    assert answers == []


@pytest.mark.parametrize(("status", "asked"), [(READY, 1), (None, ASK_TIMES)])
def test_leaves_others_alone(clock, status, asked):
    offer = SetupOffer(lambda: pytest.fail("opened"), clock)
    offer.plugged_in()
    link = Link(offer, status)
    run(offer, link, clock)
    assert link.asked == asked


def test_a_device_that_is_still_starting(clock):
    offer = SetupOffer(lambda: pytest.fail("opened"), clock)
    offer.plugged_in()
    link = Link(offer, EMPTY)
    offer.step(link)
    link.status = READY
    run(offer, link, clock)


def test_the_loan(clock):
    loan = PortLoan(clock)
    link = Link()
    assert loan.hold(link) and not loan.lent
    loan.take()
    assert link.closed and loan.lent
    assert not loan.hold(Link())
    clock.now += LEASE - 1
    loan.take()
    clock.now += LEASE - 1
    assert loan.lent
    clock.now += 2  # the page was closed without a word
    assert not loan.lent
    loan.take()
    loan.give_back()
    assert loan.hold(Link())


def test_connect_waits_for_the_page(monkeypatch, capsys):
    loan = PortLoan()
    loan.take()
    monkeypatch.setattr(cli, "device_ports", lambda: ["a"])
    monkeypatch.setattr(cli, "SerialLink", lambda port, baud: Link())
    monkeypatch.setattr(cli.time, "sleep", lambda seconds: loan.give_back())
    assert isinstance(cli.connect(None, 115200, loan), Link)
    assert "the setup page is using it" in capsys.readouterr().out


def test_the_address_stays_out_of_the_log(monkeypatch):
    calls = []

    class Done:
        stdout = "DISPLAY=:0\n"

    monkeypatch.setattr(setup_offer.sys, "platform", "linux")
    monkeypatch.setattr(setup_offer.shutil, "which", lambda name: name)
    monkeypatch.setattr(
        setup_offer.subprocess, "run", lambda command, **options: calls.append(command) or Done
    )
    assert setup_offer.open_browser("http://secret")
    assert calls[1][0] == "systemd-run" and calls[1][-1] == "http://secret"
    assert any(part.startswith("--description=") for part in calls[1])

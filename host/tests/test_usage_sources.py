"""Where the usage app gets the plan utilization from, and what it does when that fails."""

import email.utils
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

import pytest

from dot_host import claude_usage
from dot_host.apps import usage
from dot_host.apps.usage import (
    BACKOFF_MAX,
    CLAUDE_RETRY,
    RETRY_AFTER_MAX,
    CostsTokens,
    LimitsUnavailable,
    RateLimited,
    UsageApp,
    retry_after,
)

FROM_CLAUDE = {"5h": (28, 295), "7d": (9, 9000)}
FROM_API = {"5h": (30, 290), "7d": (10, 8990)}


@pytest.fixture
def app(tmp_path, monkeypatch):
    """Both ways work; put an exception in `answers` to break one. `asked` lists the calls."""
    app = UsageApp(root=tmp_path, config=tmp_path)
    app.answers = {"claude": FROM_CLAUDE, "api": FROM_API}
    app.asked = []

    def ask(way):
        app.asked.append(way)
        if isinstance(app.answers[way], Exception):
            raise app.answers[way]
        return app.answers[way]

    monkeypatch.setattr(claude_usage, "fetch", lambda config: ask("claude"))
    monkeypatch.setattr(usage, "fetch_limits", lambda token: ask("api"))
    monkeypatch.setattr(usage, "read_token", lambda directory: "t0k")
    return app


def test_claude_code_comes_first(app):
    app._refresh_limits(0.0)
    assert app._limits == FROM_CLAUDE
    assert app.asked == ["claude"]


def test_the_api_takes_over_and_claude_code_gets_a_rest(app):
    app.answers["claude"] = LimitsUnavailable("new wording")
    app._refresh_limits(0.0)
    assert app._limits == FROM_API
    app._refresh_limits(60.0)
    assert app.asked == ["claude", "api", "api"]
    app.answers["claude"] = FROM_CLAUDE
    app._refresh_limits(CLAUDE_RETRY + 1.0)
    assert app._limits == FROM_CLAUDE


def test_when_nothing_works_both_are_tried_every_time(app):
    app.answers = dict.fromkeys(app.answers, LimitsUnavailable("offline"))
    app._refresh_limits(0.0)
    assert app._limits is None
    app._refresh_limits(60.0)
    assert app.asked == ["claude", "api"] * 2


def test_a_claude_code_that_bills_for_it_is_never_asked_again(app):
    app.answers = {"claude": CostsTokens("old"), "api": LimitsUnavailable("offline")}
    for now in (0.0, 60.0, 10_000.0):
        app._refresh_limits(now)
    assert app.asked == ["claude", "api", "api", "api"]


def test_an_unknown_reset_leaves_out_the_week(app):
    app.answers["claude"] = {"5h": (0, -1), "7d": (9, -1)}
    (message,) = app.poll()
    assert message.endswith("|0|9|-1|-1\n")


def test_the_wait_grows_while_nothing_works_and_a_tap_does_not_skip_it(app):
    app.answers = dict.fromkeys(app.answers, LimitsUnavailable("down"))
    tries = []
    for now in range(0, 1500, 10):
        app._last_limits = None  # what a tap does
        before = len(app.asked)
        app._refresh_limits(float(now))
        if len(app.asked) > before:
            tries.append(now)
    gaps = [b - a for a, b in zip(tries, tries[1:], strict=False)]
    assert gaps == [60, 120, 240, BACKOFF_MAX, BACKOFF_MAX, BACKOFF_MAX]

    app.answers["claude"] = FROM_CLAUDE
    app._refresh_limits(2000.0)
    assert app._limits == FROM_CLAUDE
    app._refresh_limits(2060.0)  # and back to once a minute
    assert app.asked[-2:] == ["claude", "claude"]


def test_the_api_is_left_alone_for_as_long_as_it_asks(app):
    app.answers = {"claude": LimitsUnavailable("down"), "api": RateLimited(900, None)}
    for now in range(0, 890, 10):
        app._last_limits = None
        app._refresh_limits(float(now))
    assert app.asked.count("api") == 1
    assert app.asked.count("claude") > 1  # it was not the one to ask for that
    app._refresh_limits(2000.0)
    assert app.asked.count("api") == 2


def test_numbers_that_come_with_a_refusal_are_used_while_waiting(app):
    app.answers = {
        "claude": LimitsUnavailable("down"),
        "api": RateLimited(600, {"5h": (100, 30), "7d": (40, 9000)}),
    }
    app._refresh_limits(0.0)
    app._refresh_limits(360.0)
    assert app._limits == {"5h": (100, 30), "7d": (40, 9000)}
    assert app.asked.count("api") == 1


def test_numbers_are_dropped_once_their_window_has_started_over(app):
    app.answers = {
        "claude": LimitsUnavailable("down"),
        "api": RateLimited(3600, {"5h": (100, 10), "7d": (40, -1)}),
    }
    app._refresh_limits(0.0)
    app._refresh_limits(540.0)
    assert app._limits
    app._refresh_limits(600.0)
    assert app._limits is None
    assert app.asked.count("api") == 1


def test_resets_come_closer_between_answers(app):
    app._limits = {"5h": (100, 30), "7d": (40, -1)}
    app._limits_at = time.monotonic() - 10 * 60 - 1
    app._hold_until = float("inf")
    (message,) = app.poll()
    assert message.endswith("|100|40|20|-1\n")


@pytest.mark.parametrize(
    ("value", "seconds"),
    [(None, 0), ("", 0), ("30", 30), ("-5", 0), ("nan", 0), ("soon", 0), ("9e9", RETRY_AFTER_MAX)],
)
def test_retry_after(value, seconds):
    assert retry_after({} if value is None else {"Retry-After": value}) == seconds


def test_retry_after_as_a_date():
    for gmt in (True, False):
        soon = email.utils.formatdate(time.time() + 60, usegmt=gmt)
        assert 55 < retry_after({"Retry-After": soon}) <= 60
    assert retry_after({"Retry-After": email.utils.formatdate(time.time() - 60)}) == 0


def test_a_429_is_read_for_numbers_and_the_wait(monkeypatch):
    class Handler(BaseHTTPRequestHandler):
        def do_POST(self):
            self.send_response(429)
            self.send_header("Retry-After", "120")
            if self.path == "/used-up":
                for window, used in (("5h", "1.0"), ("7d", "0.4")):
                    self.send_header(f"{usage.RATELIMIT}{window}-utilization", used)
                    self.send_header(f"{usage.RATELIMIT}{window}-reset", str(time.time() + 1800))
            self.end_headers()

        def log_message(self, *args):
            pass

    with HTTPServer(("127.0.0.1", 0), Handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        for path, limits in (
            ("/used-up", {"5h": (100, 30), "7d": (40, 30)}),
            ("/busy", None),
        ):
            monkeypatch.setattr(usage, "API_URL", f"http://127.0.0.1:{server.server_port}{path}")
            with pytest.raises(RateLimited) as refused:
                usage.fetch_limits("token")
            assert (refused.value.retry_after, refused.value.limits) == (120, limits)
        server.shutdown()

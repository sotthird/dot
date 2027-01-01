"""Where the usage app gets the plan utilization from, and what it does when that fails."""

import pytest

from dot_host import claude_usage
from dot_host.apps import usage
from dot_host.apps.usage import CLAUDE_RETRY, CostsTokens, LimitsUnavailable, UsageApp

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

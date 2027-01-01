"""Reading the plan utilization from ``claude -p /usage``."""

import json
import os
import sys
from datetime import UTC, datetime

import pytest

from dot_host import claude_usage
from dot_host.claude_usage import CostsTokens, LimitsUnavailable, parse

real_fetch = claude_usage.fetch  # before conftest replaces it
NOW = datetime(2027, 1, 1, 12, 0, tzinfo=UTC)
ANSWER = """You are currently using your subscription to power your Claude Code usage

Current session: 2% used · 17m of 5h · resets Jan 1, 4:20pm (UTC)
Current week (all models): 11% used · day 6 of 7 · resets Jan 3, 9am (UTC)
Current week (Opus): 99% used · resets Jan 3, 9am (UTC)

Last 24h · 2 requests · 1 session
  55%  Something else
"""


def session(resets: str, now: datetime = NOW) -> tuple[int, int]:
    return parse(f"Current session: 5% used{resets}\nCurrent week: 1% used", now)["5h"]


def test_reads_both_windows():
    assert parse(ANSWER, NOW) == {"5h": (2, 260), "7d": (11, 45 * 60)}


@pytest.mark.parametrize(
    ("resets", "minutes"),
    [
        ("", -1),
        (" · resets 12:30pm (UTC)", 30),
        (" · resets 12am (UTC)", 12 * 60),
        (" · resets 11am (UTC)", 23 * 60),  # no date: the next 11 o'clock
        (" · resets Jan 1, 11:59am (UTC)", 0),  # only just
        (" · resets Jan 1, 5pm (Indian/Reunion)", 60),
    ],
)
def test_reset_times(resets, minutes):
    assert session(resets) == (5, minutes)


def test_a_reset_across_new_year():
    assert session(" · resets Jan 1, 1am (UTC)", datetime(2026, 12, 31, 23, 0, tzinfo=UTC)) == (
        5,
        120,
    )


@pytest.mark.parametrize(
    "text",
    [
        "",
        "Current session: 5% used",
        "Current session: 5% used · resets Foo 3, 9am (UTC)\nCurrent week: 1% used",
        "Current session: 5% used · resets Jan 3, 9am (Nowhere/Land)\nCurrent week: 1% used",
        "Current session: 5% used · resets Jan 41, 9am (UTC)\nCurrent week: 1% used",
    ],
)
def test_wording_it_does_not_know_is_unavailable(text):
    with pytest.raises(LimitsUnavailable):
        parse(text, NOW)


@pytest.fixture
def fake_claude(tmp_path, monkeypatch):
    if os.name != "posix":
        pytest.skip("needs a shebang")

    def make(body: str):
        script = tmp_path / "claude"
        script.write_text(f"#!{sys.executable}\nimport json, os, sys\n{body}\n")
        script.chmod(0o755)
        monkeypatch.setenv("PATH", str(tmp_path))

    return make


def test_fetch_runs_claude_on_the_plan_and_in_utc(fake_claude, monkeypatch):
    monkeypatch.setenv("ANTHROPIC_API_KEY", "x")
    fake_claude(
        "assert sys.argv[1:3] == ['-p', '/usage'] and '--no-session-persistence' in sys.argv\n"
        "assert os.environ['TZ'] == 'UTC' and 'ANTHROPIC_API_KEY' not in os.environ\n"
        f"print(json.dumps({{'result': {ANSWER!r}, 'total_cost_usd': 0}}))"
    )
    limits = real_fetch()
    assert (limits["5h"][0], limits["7d"][0]) == (2, 11)


@pytest.mark.parametrize("body", ["", "print('not json')", "print('[]')", "print('{}')"])
def test_fetch_without_a_usable_answer(fake_claude, body):
    fake_claude(body)
    with pytest.raises(LimitsUnavailable):
        real_fetch()


def test_fetch_gives_up_on_a_claude_that_hangs(fake_claude, monkeypatch):
    monkeypatch.setattr(claude_usage, "TIMEOUT", 0.3)
    fake_claude("import time; time.sleep(30)")
    with pytest.raises(LimitsUnavailable, match="in time"):
        real_fetch()


def test_fetch_notices_when_it_was_billed(fake_claude):
    fake_claude(f"print({json.dumps({'result': 'Hello!', 'total_cost_usd': 0.01})})")
    with pytest.raises(LimitsUnavailable):
        real_fetch()
    fake_claude(f"print({json.dumps(json.dumps({'result': 'Hello!', 'total_cost_usd': 0.01}))})")
    with pytest.raises(CostsTokens):
        real_fetch()


def test_fetch_without_claude(tmp_path, monkeypatch):
    monkeypatch.setenv("PATH", str(tmp_path))
    with pytest.raises(LimitsUnavailable, match="not installed"):
        real_fetch()

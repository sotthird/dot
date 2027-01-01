"""Plan utilization from Claude Code itself: ``claude -p /usage``.

Claude Code answers that on its own, without a model request, and looks after its own login, so
this needs no token from us and costs nothing. The answer is text meant for people: if its wording
changes, parse() says so and the caller falls back to another way.
"""

import json
import os
import re
import shutil
import subprocess
from datetime import UTC, datetime, timedelta, tzinfo
from pathlib import Path
from zoneinfo import ZoneInfo

TIMEOUT = 30  # seconds; it normally takes one to three
COMMAND = (
    "-p",
    "/usage",
    "--output-format",
    "json",
    "--no-session-persistence",  # or every check would leave a transcript
    "--strict-mcp-config",  # no MCP servers,
    "--setting-sources=",  # and none of the user's hooks or plugins
)
# With one of these set, Claude Code would report on an API key and not on the plan
OTHER_LOGINS = ("ANTHROPIC_API_KEY", "ANTHROPIC_AUTH_TOKEN")

_WINDOWS = {
    "5h": re.compile(r"^Current session: (\d+(?:\.\d+)?)% used(.*)$", re.MULTILINE),
    "7d": re.compile(
        r"^Current week(?: \(all models\))?: (\d+(?:\.\d+)?)% used(.*)$", re.MULTILINE
    ),
}
_RESET = re.compile(
    r"resets (?:([A-Z][a-z]{2}) (\d{1,2})(?:,| at) )?(\d{1,2})(?::(\d{2}))?(am|pm)(?: \(([^)]+)\))?"
)
_MONTHS = ("Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")


class LimitsUnavailable(Exception):
    """The plan utilization could not be read this way; the caller tries the next."""


class RateLimited(LimitsUnavailable):
    """Told to wait for `retry_after` seconds, with the utilization in `limits` if it was given."""

    def __init__(self, retry_after: float, limits: dict[str, tuple[int, int]] | None) -> None:
        super().__init__(f"asked to wait {retry_after:.0f} s")
        self.retry_after = retry_after
        self.limits = limits


class CostsTokens(LimitsUnavailable):
    """This Claude Code took ``/usage`` for a prompt, so it must not be asked again."""


def _zone(name: str | None) -> tzinfo:
    if name in (None, "UTC"):  # what fetch() asks for; needs no time zone database
        return UTC
    try:
        return ZoneInfo(str(name))
    except (OSError, ValueError, KeyError) as e:
        raise LimitsUnavailable(f"unknown time zone {name!r}") from e


def _minutes_to_reset(text: str, now: datetime) -> int:
    """From ``resets Jan 3, 1pm (UTC)`` or ``resets 8:20pm (UTC)``; -1 if it does not say."""
    match = _RESET.search(text)
    if not match:
        return -1
    month, day, hour, minute, half, zone = match.groups()
    local = now.astimezone(_zone(zone))
    try:
        at = local.replace(
            hour=int(hour) % 12 + (12 if half == "pm" else 0),
            minute=int(minute or 0),
            second=0,
            microsecond=0,
        )
        if month:
            # No year is given: it is the one that puts the date closest to now
            dates = []
            for year in (local.year - 1, local.year, local.year + 1):
                try:
                    dates.append(
                        at.replace(year=year, month=_MONTHS.index(month) + 1, day=int(day))
                    )
                except ValueError:  # Feb 29
                    if month != "Feb":
                        raise
            at = min(dates, key=lambda date: abs(date - local))
        elif at < local - timedelta(minutes=1):
            at += timedelta(days=1)
    except ValueError as e:
        raise LimitsUnavailable(f"cannot read the reset time in {text!r}") from e
    return max(0, round((at - local).total_seconds() / 60))


def parse(text: str, now: datetime) -> dict[str, tuple[int, int]]:
    """``{"5h": (percent, minutes to reset), "7d": ...}`` from what ``/usage`` prints."""
    limits: dict[str, tuple[int, int]] = {}
    for window, pattern in _WINDOWS.items():
        match = pattern.search(text)
        if not match:
            raise LimitsUnavailable(f"no {window} usage in Claude Code's answer")
        limits[window] = (round(float(match[1])), _minutes_to_reset(match[2], now))
    return limits


def fetch(config: Path | None = None) -> dict[str, tuple[int, int]]:
    """Ask the Claude Code installed here. `config` is its directory, if not the usual one."""
    claude = shutil.which("claude")
    if claude is None:
        raise LimitsUnavailable("Claude Code is not installed here")
    env = {k: v for k, v in os.environ.items() if k not in OTHER_LOGINS}
    env |= {"TZ": "UTC", "DISABLE_AUTOUPDATER": "1"}
    if config:
        env["CLAUDE_CONFIG_DIR"] = str(config)
    try:
        done = subprocess.run(
            [claude, *COMMAND],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            timeout=TIMEOUT,
            env=env,
            cwd=Path.home(),
            check=False,
        )
        answer = json.loads(done.stdout)
        text, cost = answer["result"], answer.get("total_cost_usd") or 0
    except subprocess.TimeoutExpired as e:
        raise LimitsUnavailable("Claude Code did not answer in time") from e
    except (OSError, ValueError, KeyError, TypeError) as e:
        raise LimitsUnavailable("Claude Code gave no usable answer") from e
    if cost > 0:
        raise CostsTokens("this version of Claude Code cannot report usage; update it")
    return parse(str(text), datetime.now(UTC))

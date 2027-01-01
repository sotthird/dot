"""Claude Code token usage: today, the last 5 hours and the last 7 days.

Reads the transcripts Claude Code keeps under ``~/.claude/projects`` (override with
``CLAUDE_CONFIG_DIR``). Every assistant message there carries a ``usage`` block; streamed
chunks repeat the same message id, so each id is counted once. Cache reads are left out of the
totals: they are re-reads of the same context and would swamp the real work.

The percentages and reset times are your real plan utilization, asked for once a minute:

1. from Claude Code itself (see ``claude_usage.py``), which costs nothing; or, if that fails,
2. the way Clawdmeter reads them: the app takes Claude Code's own login token from
   ``<config dir>/.credentials.json`` (it never refreshes it; Claude Code does) and sends one
   1-token request to ``api.anthropic.com``, which answers with
   ``anthropic-ratelimit-unified-5h/7d-*`` headers. The token goes nowhere else and is never
   printed. That request counts against your plan, though only barely.

If neither works (not signed in on this machine, offline) the percentages fall back to
budgets you choose, ``CLAUDE_5H_LIMIT`` and ``CLAUDE_7D_LIMIT`` in tokens, from the environment or
``host/.env``; with neither, the device shows token counts alone.
"""

import json
import os
import time
import urllib.error
import urllib.request
from collections.abc import Iterator
from datetime import UTC, datetime, timedelta
from email.utils import parsedate_to_datetime
from pathlib import Path

from .. import claude_usage
from ..claude_usage import CostsTokens, LimitsUnavailable, RateLimited
from .base import App

SCAN_INTERVAL = 30  # seconds between scans of the transcripts
WINDOW_5H = timedelta(hours=5)
WINDOW_7D = timedelta(days=7)
TOKEN_FIELDS = ("input_tokens", "output_tokens", "cache_creation_input_tokens")

LIMITS_INTERVAL = 60  # seconds between requests for the plan utilization
CLAUDE_RETRY = 300  # seconds to leave Claude Code alone after it failed, if the token works
BACKOFF_MAX = 300  # seconds between tries, at most, while nothing works; the first wait is a minute
RETRY_AFTER_MAX = 3600  # seconds; whatever a server asks for, look again after this
REQUEST_TIMEOUT = 20
API_URL = "https://api.anthropic.com/v1/messages"
API_BODY = {
    "model": "claude-haiku-4-5-20251001",
    "max_tokens": 1,
    "messages": [{"role": "user", "content": "hi"}],
}
RATELIMIT = "anthropic-ratelimit-unified-"


def config_dir() -> Path:
    base = os.getenv("CLAUDE_CONFIG_DIR")
    return Path(base) if base else Path.home() / ".claude"


def read_token(directory: Path) -> str | None:
    """Claude Code's OAuth access token from ``.credentials.json``, if there is one here."""
    try:
        data = json.loads((directory / ".credentials.json").read_text())
        token = (data.get("claudeAiOauth") or data).get("accessToken")
    except (OSError, ValueError, AttributeError):
        return None
    return token if isinstance(token, str) and token else None


def parse_limits(headers, now: float) -> dict[str, tuple[int, int]]:
    """``{"5h": (percent, minutes to reset), "7d": ...}`` from the rate-limit response headers.

    Raises LimitsUnavailable when the account has no 5-hour/7-day windows (e.g. Enterprise).
    """
    limits: dict[str, tuple[int, int]] = {}
    for window in ("5h", "7d"):
        try:
            used = float(headers[f"{RATELIMIT}{window}-utilization"])
            reset = float(headers[f"{RATELIMIT}{window}-reset"])
        except (KeyError, TypeError, ValueError):
            raise LimitsUnavailable(f"no {window} rate-limit headers") from None
        limits[window] = (round(used * 100), max(0, round((reset - now) / 60)))
    return limits


def retry_after(headers) -> float:
    """Seconds to wait from a ``Retry-After`` header; 0 without a usable one."""
    value = str(headers.get("Retry-After") or "").strip()
    try:
        seconds = float(value)
    except ValueError:
        try:
            when = parsedate_to_datetime(value)
            seconds = when.replace(tzinfo=when.tzinfo or UTC).timestamp() - time.time()
        except (TypeError, ValueError):
            return 0.0
    return min(seconds, RETRY_AFTER_MAX) if seconds > 0 else 0.0  # also for nan


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    """urllib would send the token on to wherever a redirect points; fail instead."""

    def redirect_request(self, *args, **kwargs):
        return None


_opener = urllib.request.build_opener(_NoRedirect)


def fetch_limits(token: str) -> dict[str, tuple[int, int]]:
    """Ask the API for the plan utilization with a minimal request."""
    request = urllib.request.Request(
        API_URL,
        data=json.dumps(API_BODY).encode(),
        headers={
            "Authorization": f"Bearer {token}",
            "anthropic-version": "2023-06-01",
            "anthropic-beta": "oauth-2025-04-20",
            "Content-Type": "application/json",
            "User-Agent": "claude-code/2.1.5",
        },
    )
    try:
        with _opener.open(request, timeout=REQUEST_TIMEOUT) as response:
            return parse_limits(response.headers, time.time())
    except urllib.error.HTTPError as e:
        if e.code in (401, 403):
            raise LimitsUnavailable(
                "the login token is expired; use Claude Code to renew it"
            ) from e
        # A refusal because the plan is used up still says by how much
        try:
            limits = parse_limits(e.headers, time.time())
        except LimitsUnavailable:
            limits = None
        wait = retry_after(e.headers)
        if wait or limits:
            raise RateLimited(wait, limits) from e
        raise LimitsUnavailable(f"HTTP {e.code}") from e
    except (urllib.error.URLError, OSError) as e:
        raise LimitsUnavailable(str(e)) from e


def parse_time(stamp: str) -> datetime | None:
    try:
        parsed = datetime.fromisoformat(stamp.replace("Z", "+00:00"))
    except (ValueError, AttributeError):
        return None
    return parsed if parsed.tzinfo else parsed.replace(tzinfo=UTC)


def read_entries(path: Path) -> Iterator[tuple[str, datetime, int]]:
    """``(message id, time, tokens)`` for each assistant message in one transcript."""
    try:
        with path.open(encoding="utf-8", errors="replace") as f:
            for line in f:
                if '"usage"' not in line:  # cheap filter before parsing
                    continue
                try:
                    entry = json.loads(line)
                    message = entry["message"]
                    usage = message["usage"]
                    msg_id = message.get("id") or entry.get("requestId")
                except (ValueError, KeyError, TypeError):
                    continue
                when = parse_time(entry.get("timestamp", ""))
                if entry.get("type") != "assistant" or not msg_id or when is None:
                    continue
                tokens = sum(int(usage.get(field) or 0) for field in TOKEN_FIELDS)
                yield str(msg_id), when, tokens
    except OSError:
        return


def totals(entries: dict[str, tuple[datetime, int]], now: datetime) -> tuple[int, int, int, int]:
    """``(today, last 5h, last 7d, messages today)``; "today" is the local calendar day."""
    midnight = now.astimezone().replace(hour=0, minute=0, second=0, microsecond=0)
    today = five_hours = week = messages = 0
    for when, tokens in entries.values():
        if now - when <= WINDOW_7D:
            week += tokens
        if now - when <= WINDOW_5H:
            five_hours += tokens
        if when >= midnight:
            today += tokens
            messages += 1
    return today, five_hours, week, messages


def format_tokens(count: int) -> str:
    if count >= 1_000_000:
        return f"{count / 1_000_000:.1f}M"
    if count >= 1_000:
        return f"{count / 1_000:.1f}k"
    return str(count)


def limit_from_env(name: str) -> int:
    """A token budget from the environment; 0 (no budget) if unset or not a positive number."""
    try:
        return max(0, int(os.getenv(name, "0").replace("_", "").replace(",", "")))
    except ValueError:
        return 0


def percent_field(tokens: int, limit: int) -> str:
    """Whole percent of the budget used (may exceed 100), or ``-1`` without a budget."""
    return str(round(tokens / limit * 100)) if limit > 0 else "-1"


def week_number(reset: float) -> int:
    """Goes up each time the 7-day window starts over; ``reset`` is when it next does (epoch).

    The device's own fetch computes the same number: usage_week_number() in usage_math.h.
    """
    return int(reset + 1000) // (7 * 24 * 3600)


def summary_message(
    today: int,
    five_hours: int,
    seven_days: int,
    messages: int,
    pct_5h: str = "-1",
    pct_7d: str = "-1",
    reset_5h: int = -1,
    reset_7d: int = -1,
    week: int = -1,
) -> str:
    """``US:S|<today>|<5h>|<7d>|<messages today>|<5h %>|<7d %>|<5h reset min>|<7d reset min>``.

    The token counts are already abbreviated. A percentage or reset time of ``-1`` is unknown.
    The number of the week (see week_number()) follows as ``|<week>`` if it is known.
    """
    known_week = f"|{week}" if week >= 0 else ""
    return (
        f"US:S|{format_tokens(today)}|{format_tokens(five_hours)}|{format_tokens(seven_days)}|"
        f"{messages}|{pct_5h}|{pct_7d}|{reset_5h}|{reset_7d}{known_week}\n"
    )


class UsageApp(App):
    def __init__(self, root: Path | None = None, config: Path | None = None) -> None:
        self._config_dir = config or config_dir()
        self._root = root or self._config_dir / "projects"
        self._clock = lambda: datetime.now(UTC)
        self._files: dict[Path, tuple[float, int, dict[str, tuple[datetime, int]]]] = {}
        self._last_scan: float | None = None
        self._limit_5h = 0
        self._limit_7d = 0
        self._limits: dict[str, tuple[int, int]] | None = None
        self._last_limits: float | None = None
        self._claude_after = 0.0  # when to ask Claude Code again; infinity for never
        self._api_after = 0.0  # when the API may be asked again
        self._limits_at = 0.0  # when the utilization was read
        self._held: dict[str, tuple[int, int]] | None = None  # what the API said as it refused
        self._failures = 0  # in a row, of every way
        self._hold_until = 0.0  # nothing is asked before this, not even for a tap
        self._source = ""
        self._refresh = False  # set from the serial thread, acted on by poll()

    def start(self) -> None:
        try:
            from dotenv import load_dotenv

            load_dotenv()  # CLAUDE_5H_LIMIT / CLAUDE_7D_LIMIT, from host/.env, if python-dotenv is there
        except ImportError:
            pass
        self._limit_5h = limit_from_env("CLAUDE_5H_LIMIT")
        self._limit_7d = limit_from_env("CLAUDE_7D_LIMIT")
        if not self._root.is_dir():
            print(f"Usage: no Claude Code transcripts at {self._root}")

    def on_activate(self) -> None:
        self._last_scan = None

    def on_command(self, cmd: str) -> None:
        if cmd == "usage_refresh":
            print(">>> Command: usage_refresh")
            self._refresh = True

    def _scan(self) -> dict[str, tuple[datetime, int]]:
        """Merge every recent transcript, re-reading only the files that changed."""
        cutoff = time.time() - WINDOW_7D.total_seconds()
        seen: dict[Path, tuple[float, int, dict[str, tuple[datetime, int]]]] = {}
        merged: dict[str, tuple[datetime, int]] = {}
        for path in self._root.glob("**/*.jsonl"):
            try:
                stat = path.stat()
            except OSError:
                continue
            if stat.st_mtime < cutoff:
                continue
            cached = self._files.get(path)
            if cached and cached[0] == stat.st_mtime and cached[1] == stat.st_size:
                entries = cached[2]
            else:
                entries = {i: (when, tokens) for i, when, tokens in read_entries(path)}
            seen[path] = (stat.st_mtime, stat.st_size, entries)
            for msg_id, value in entries.items():
                # a message can appear in several files (resumed sessions): keep the largest
                if msg_id not in merged or value[1] > merged[msg_id][1]:
                    merged[msg_id] = value
        self._files = seen
        return merged

    def _refresh_limits(self, now: float) -> None:
        """Ask for the plan utilization at most once a minute, keeping the last answer. Less and
        less often while nothing works."""
        if now < self._hold_until:
            return
        if self._last_limits is not None and now - self._last_limits < LIMITS_INTERVAL:
            return
        self._last_limits = now
        limits = self._ask_claude(now) or self._ask_api(now)
        if limits:
            self._limits, self._limits_at, self._failures = limits, now, 0
        elif self._held and now < self._api_after and not self._window_over(now):
            return  # the last numbers stand until the API may be asked again
        else:
            self._limits = None
            self._hold_until = now + min(LIMITS_INTERVAL * 2**self._failures, BACKOFF_MAX)
            self._failures = min(self._failures + 1, 10)
            if self._claude_after != float("inf"):
                self._claude_after = 0.0  # nothing else works: try it every time

    def _window_over(self, now: float) -> bool:
        """Whether a window has started over since its utilization was read."""
        age = now - self._limits_at
        return any(0 <= reset * 60 <= age for _, reset in (self._limits or {}).values())

    def _ask_claude(self, now: float) -> dict[str, tuple[int, int]] | None:
        if now < self._claude_after:
            return None
        custom = self._config_dir if self._config_dir != Path.home() / ".claude" else None
        try:
            limits = claude_usage.fetch(custom)
        except LimitsUnavailable as e:
            self._claude_after = float("inf") if isinstance(e, CostsTokens) else now + CLAUDE_RETRY
            print(f"Usage: not from Claude Code: {e}")
            return None
        self._note_source("Claude Code")
        return limits

    def _ask_api(self, now: float) -> dict[str, tuple[int, int]] | None:
        if now < self._api_after:
            return None
        self._held = None
        token = read_token(self._config_dir)
        if token is None:
            print(f"Usage: no login token in {self._config_dir}")
            return None
        try:
            limits = fetch_limits(token)
        except RateLimited as e:
            print(f"Usage: the API {e}")
            self._api_after = now + e.retry_after
            self._held = e.limits
            if e.limits is None:
                return None
            limits = e.limits
        except LimitsUnavailable as e:
            print(f"Usage: not from the API: {e}")
            return None
        self._note_source("the API, with Claude Code's login token")
        return limits

    def _note_source(self, source: str) -> None:
        if source != self._source:
            self._source = source
            print(f"Usage: plan utilization from {source}")

    def poll(self) -> list[str | bytes]:
        now = time.monotonic()
        if self._refresh:  # a tap: ask again now, for the counts and the utilization
            self._refresh = False
            self._last_scan = self._last_limits = None
        if self._last_scan is not None and now - self._last_scan < SCAN_INTERVAL:
            return []
        self._last_scan = now
        self._refresh_limits(now)
        today, five_hours, week, messages = totals(self._scan(), self._clock())
        if self._limits:
            (pct_5h, reset_5h), (pct_7d, reset_7d) = self._limits["5h"], self._limits["7d"]
            age = int((now - self._limits_at) // 60)
            reset_5h, reset_7d = (r if r < 0 else max(0, r - age) for r in (reset_5h, reset_7d))
            percents = (str(pct_5h), str(pct_7d), reset_5h, reset_7d)
            number = week_number(time.time() + reset_7d * 60) if reset_7d >= 0 else -1
        else:
            percents = (
                percent_field(five_hours, self._limit_5h),
                percent_field(week, self._limit_7d),
                -1,
                -1,
            )
            number = -1
        msg = summary_message(today, five_hours, week, messages, *percents, week=number)
        print(f"Usage: {msg.strip().removeprefix('US:S|')}")
        return [msg]

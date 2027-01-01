import pytest

from dot_host import claude_usage


@pytest.fixture(autouse=True)
def no_real_claude(monkeypatch):
    """Tests must not ask the Claude Code of whoever runs them."""

    def fetch(config=None):
        raise claude_usage.LimitsUnavailable("not in tests")

    monkeypatch.setattr(claude_usage, "fetch", fetch)

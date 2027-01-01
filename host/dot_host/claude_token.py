"""Make a long-lived Claude token with ``claude setup-token`` and pick it out of its output."""

import os
import re
import shlex
import shutil

PREFIX = "sk-ant-oat01-"
FULL_LENGTH = 108  # what Claude Code makes today
MIN_LENGTH = 80  # a shorter find is a piece of one
_ESCAPES = re.compile(r"\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b\[[0-?]*[ -/]*[@-~]|\x1b[@-Z\\-_]")
_CURSOR_RIGHT = re.compile(r"\x1b\[\d*C")
_TOKEN = re.compile(re.escape(PREFIX) + r"[\w-]+", re.ASCII)
_REST = re.compile(r"\s*([\w-]+)\s*", re.ASCII)


def find_token(output: str) -> str | None:
    """The last token in what a terminal program printed, joined up if it was wrapped."""
    text = _ESCAPES.sub("", _CURSOR_RIGHT.sub(" ", output))
    lines = re.split(r"[\r\n]+", text)
    found = None
    for i, line in enumerate(lines):
        match = _TOKEN.search(line)
        if not match:
            continue
        token = match.group()
        if not line[match.end() :].strip():
            # Cut off by the edge of the terminal, if it is short: the next lines hold the rest
            for more in lines[i + 1 :]:
                rest = _REST.fullmatch(more)
                if len(token) >= FULL_LENGTH or not rest:
                    break
                token += rest.group(1)
        if len(token) >= MIN_LENGTH:
            found = token
    return found


def can_create() -> bool:
    return os.name == "posix" and shutil.which("claude") is not None


def create() -> str | None:
    """Run ``claude setup-token`` in this terminal and return the token it made, if any."""
    import pty  # not on Windows

    output = bytearray()

    def read(fd: int) -> bytes:
        data = os.read(fd, 1024)
        output.extend(data)
        return data

    # A new pty has no size; give it this terminal's, so the program draws itself properly
    size = shutil.get_terminal_size()
    command = shlex.join(["claude", "setup-token"])
    pty.spawn(["sh", "-c", f"stty rows {size.lines} cols {size.columns}; exec {command}"], read)
    return find_token(output.decode(errors="replace"))

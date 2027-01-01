"""USB serial link to the device.

The protocol is newline-terminated text. The host sends lines starting with an app's
prefix (``CI:``, ``CPU:``, ``EQ:``, ``SPOTIFY:``) and binary image payloads announced by an
``IMG:`` header; the device answers with ``CMD:<name>`` lines when its UI is touched.
The device also says which app is on screen with ``APP:<name>``, when the user swipes to
another one and in reply to the host's ``HELLO``.
"""

import threading
from collections.abc import Callable
from typing import Protocol

import serial
from serial.tools import list_ports

USB_ID = (0x303A, 0x1001)  # the ESP32-S3's built-in USB serial port
WRITE_TIMEOUT = 10  # seconds; a device that takes nothing for this long is gone


try:
    from termios import error as TermiosError  # not an OSError, and pyserial lets it through
except ImportError:  # Windows
    TermiosError = OSError  # type: ignore[misc,assignment]


class Writable(Protocol):
    def write(self, data: bytes, /) -> object: ...
    def flush(self) -> None: ...


def write(ser: Writable, data: bytes) -> None:
    """Send `data`. Whatever goes wrong, such as an unplug, is a SerialException."""
    try:
        ser.write(data)
        ser.flush()
    except (OSError, TermiosError) as e:
        raise serial.SerialException(str(e)) from e


def discard_input(ser: serial.Serial) -> None:
    try:
        ser.reset_input_buffer()
    except (OSError, TermiosError) as e:
        raise serial.SerialException(str(e)) from e


def device_ports() -> list[str]:
    return [p.device for p in list_ports.comports() if (p.vid, p.pid) == USB_ID]


def release_reset(ser: serial.Serial) -> None:
    """Opening the port raises both lines. RTS has to go first: RTS without DTR resets the board."""
    ser.rts = False
    ser.dtr = False


class SerialLink:
    def __init__(self, port: str, baud: int):
        self._ser = serial.Serial(
            port, baud, timeout=1, write_timeout=WRITE_TIMEOUT, exclusive=True
        )
        self.lost = threading.Event()  # set once the device is unplugged
        release_reset(self._ser)

    def send(self, data: str | bytes) -> None:
        write(self._ser, data.encode() if isinstance(data, str) else data)

    def listen(
        self,
        on_command: Callable[[str], None],
        on_app: Callable[[str], None],
        on_status: Callable[[str], None] = lambda line: None,
    ) -> None:
        """From a background thread, call on_command(name) for every ``CMD:<name>`` line and
        on_app(name) for every ``APP:<name>`` line, and on_status(line) with ``CFG:STATUS|...``."""

        def reader() -> None:
            buf = b""
            while True:
                try:
                    chunk = self._ser.read(64)
                except (serial.SerialException, OSError, TypeError):  # TypeError: closed meanwhile
                    self.lost.set()
                    return
                if not chunk:
                    continue
                buf += chunk
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    text = line.decode(errors="replace").strip()
                    if text.startswith("CMD:"):
                        on_command(text[4:])
                    elif text.startswith("APP:"):
                        on_app(text[4:])
                    elif "CFG:STATUS|" in text:  # the device's log can run into the start
                        on_status(text[text.index("CFG:STATUS|") :])

        threading.Thread(target=reader, daemon=True).start()

    def close(self) -> None:
        self._ser.close()

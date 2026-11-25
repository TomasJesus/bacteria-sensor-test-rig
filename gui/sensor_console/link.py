"""The interface shared by the real serial link and the fake device.

The window only talks to a DeviceLink, so it never knows which one it has.
"""

import json

from PySide6.QtCore import QObject, Signal

from .protocol import MAX_LINE


class DeviceLink(QObject):
    """Base class. Subclasses call _handle_line() for every received line."""

    opened = Signal(str)          # description, e.g. "COM5"
    closed = Signal(str)          # reason
    text_line = Signal(str)       # a non-JSON line (boot noise, help text, ...)
    message = Signal(dict, str)   # a JSON message and its raw line
    warning = Signal(str)         # problems with received data (bad JSON, too long, ...)

    def open(self) -> None:
        raise NotImplementedError

    def close(self) -> None:
        raise NotImplementedError

    def send(self, cmd: str) -> None:
        """Send one command; a newline is added."""
        raise NotImplementedError

    def is_open(self) -> bool:
        raise NotImplementedError

    def description(self) -> str:
        raise NotImplementedError

    # ---- shared by subclasses ----

    def _handle_line(self, line: str) -> None:
        if len(line) > MAX_LINE:
            self.warning.emit(f"line longer than {MAX_LINE} bytes dropped")
            return
        if not line.startswith("{"):
            self.text_line.emit(line)
            return
        try:
            msg = json.loads(line)
        except ValueError:
            self.warning.emit(f"bad JSON: {line}")
            return
        if not isinstance(msg, dict) or not isinstance(msg.get("t"), str):
            self.warning.emit(f"JSON without a string 't': {line}")
            return
        self.message.emit(msg, line)

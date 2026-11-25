"""Real device over USB serial (pyserial).

A background thread reads bytes and splits them into lines. Lines reach the window through
Qt signals, so widgets are only touched from the GUI thread.
"""

import threading

import serial
from serial.tools import list_ports
from PySide6.QtCore import Signal

from .link import DeviceLink
from .protocol import BAUD, MAX_LINE


def available_ports() -> list[tuple[str, str]]:
    """(device, description) for every serial port, e.g. ("COM5", "USB-SERIAL CH340 (COM5)")."""
    return [(p.device, p.description or p.device) for p in sorted(list_ports.comports())]


class SerialLink(DeviceLink):
    # Internal signals: emitted from the reader thread, delivered in the GUI thread.
    _rx = Signal(str)
    _lost = Signal(str)
    _warn = Signal(str)

    def __init__(self, port: str):
        super().__init__()
        self._port = port
        self._ser: serial.Serial | None = None
        self._thread: threading.Thread | None = None
        self._stop = threading.Event()
        self._write_lock = threading.Lock()
        self._rx.connect(self._handle_line)
        self._lost.connect(self._on_lost)
        self._warn.connect(self.warning)

    def description(self) -> str:
        return self._port

    def is_open(self) -> bool:
        return self._ser is not None

    def open(self) -> None:
        try:
            # Opening the port resets the D1 mini; the window waits for "hello".
            self._ser = serial.Serial(self._port, BAUD, timeout=0.1)
        except (serial.SerialException, OSError) as e:
            self._ser = None
            self.closed.emit(f"could not open {self._port}: {e}")
            return
        self._stop.clear()
        self._thread = threading.Thread(target=self._reader, name="serial-reader", daemon=True)
        self._thread.start()
        self.opened.emit(self._port)

    def close(self) -> None:
        self._shutdown()
        self.closed.emit("disconnected")

    def send(self, cmd: str) -> None:
        if self._ser is None:
            return
        try:
            with self._write_lock:
                self._ser.write((cmd + "\n").encode("ascii", errors="replace"))
        except (serial.SerialException, OSError) as e:
            self._on_lost(f"write failed: {e}")

    # ---- internals ----

    def _shutdown(self) -> None:
        self._stop.set()
        if self._thread is not None and self._thread is not threading.current_thread():
            self._thread.join(timeout=1.0)
        self._thread = None
        if self._ser is not None:
            try:
                self._ser.close()
            except (serial.SerialException, OSError):
                pass
        self._ser = None

    def _on_lost(self, reason: str) -> None:
        if self._ser is None:
            return
        self._shutdown()
        self.closed.emit(reason)

    def _reader(self) -> None:
        ser = self._ser
        buf = bytearray()
        while not self._stop.is_set() and ser is not None:
            try:
                data = ser.read(ser.in_waiting or 1)
            except (serial.SerialException, OSError, TypeError, AttributeError) as e:
                if not self._stop.is_set():
                    self._lost.emit(f"connection lost: {e}")
                return
            if not data:
                continue
            buf += data
            while True:
                i = buf.find(b"\n")
                if i < 0:
                    break
                raw = bytes(buf[:i])
                del buf[: i + 1]
                # Lenient decoding: ESP8266 boot noise is not valid ASCII.
                self._rx.emit(raw.decode("ascii", errors="replace").rstrip("\r"))
            if len(buf) > MAX_LINE:  # no newline for too long: drop it
                buf.clear()
                self._warn.emit(f"line longer than {MAX_LINE} bytes dropped")

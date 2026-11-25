"""Session log file: everything the device sent and the GUI did, for later analysis.

One file per program start, named log_YYMMDD_hhmmss.txt (start time). One line per event:

    <PC date and time> TAB <sample label> TAB <kind> TAB <text>

Kinds: RX (a line from the device, JSON or text, unchanged), TX (a command sent), LABEL (the
sample label was set), NOTE (a note typed by the user), INFO (connect, disconnect, start),
WARN (a receive problem, e.g. bad JSON). Every RX JSON line is the firmware's message exactly
as received, so the file can be parsed with any JSON library (split on tabs, the 4th column).

The calibration is in the file as RX lines: the GUI reads the stored table ("k") after every
connect, and a new calibration sends its points while it runs.

Display/record only: nothing here computes or judges sensor data.
"""

import datetime
import pathlib

from .protocol import PROTO_VERSION, SAMPLE_LABELS

DEFAULT_DIR = pathlib.Path(__file__).resolve().parent.parent / "logs"  # gui/logs


class SessionLog:
    def __init__(self, folder: pathlib.Path | str | None = None):
        self.folder = pathlib.Path(folder) if folder else DEFAULT_DIR
        self.label = "unlabelled"
        self.path: pathlib.Path | None = None
        self.error: str | None = None
        self._f = None
        start = datetime.datetime.now()
        try:
            self.folder.mkdir(parents=True, exist_ok=True)
            self.path = self.folder / start.strftime("log_%y%m%d_%H%M%S.txt")
            self._f = open(self.path, "a", encoding="utf-8", newline="\n")
        except OSError as e:
            self.error = str(e)
            self._f = None
            return
        labels = ", ".join(f"{key} = {text}" for key, text in SAMPLE_LABELS)
        for line in (
            "# Bacteria sensor test console: session log",
            f"# started {start.strftime('%Y-%m-%d %H:%M:%S')}, GUI protocol {PROTO_VERSION}",
            "# columns (tab separated): pc_time, sample_label, kind, text",
            "# kinds: RX line from the device (JSON unchanged), TX command sent, LABEL sample label set,",
            "#        NOTE user note, INFO connection events, WARN receive problems",
            f"# labels: unlabelled, {labels}",
        ):
            self._f.write(line + "\n")
        self._f.flush()

    @property
    def ok(self) -> bool:
        return self._f is not None

    def write(self, kind: str, text: str) -> None:
        if self._f is None:
            return
        stamp = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
        clean = text.replace("\t", " ").replace("\r", " ").replace("\n", " ")
        try:
            self._f.write(f"{stamp}\t{self.label}\t{kind}\t{clean}\n")
            self._f.flush()  # keep everything if the program or PC crashes
        except OSError as e:
            self.error = str(e)
            self._f = None

    def set_label(self, label: str) -> None:
        self.label = label
        self.write("LABEL", label)

    def close(self) -> None:
        if self._f is not None:
            self.write("INFO", "log closed")
            self._f.close()
            self._f = None

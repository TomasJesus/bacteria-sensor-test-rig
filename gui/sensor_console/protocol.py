"""Constants from docs/PROTOCOL.md. No logic lives here.

If the protocol changes, update docs/PROTOCOL.md first, then this file.
"""

from dataclasses import dataclass

PROTO_VERSION = 6
BAUD = 115200
MAX_LINE = 1536  # firmware -> PC line limit in bytes

HELLO_TIMEOUT_S = 3.0  # send "v" if no hello after this
STREAM_STALE_S = 2.0   # bars marked stale if streaming and no reading for this long


@dataclass(frozen=True)
class Channel:
    name: str    # "F1"
    label: str   # "415 nm"
    color: str   # bar colour, approximate colour of the wavelength


# Protocol order (index = position in every "ch" / "sat" array).
CHANNELS = (
    Channel("F1", "415 nm", "#6B00FF"),
    Channel("F2", "445 nm", "#001AFF"),
    Channel("F3", "480 nm", "#00CCFF"),
    Channel("F4", "515 nm", "#12FF00"),
    Channel("F5", "555 nm", "#A3FF00"),
    Channel("F6", "590 nm", "#FFD800"),
    Channel("F7", "630 nm", "#FF3B00"),
    Channel("F8", "680 nm", "#E00000"),
    Channel("Clear", "unfiltered", "#B4B4B4"),
    Channel("NIR", "910 nm", "#7A0000"),
)
NUM_CH = len(CHANNELS)
CH_CLEAR = 8
CH_NIR = 9

# Order of bars on screen: F1..F8, NIR (spectrum), then Clear after a divider.
SPECTRUM_ORDER = (0, 1, 2, 3, 4, 5, 6, 7, CH_NIR)
SEPARATE_ORDER = (CH_CLEAR,)

PHASES = ("dark1", "blue", "dark2", "amber")

# Message types (field "t").
T_HELLO = "hello"
T_STATE = "state"
T_READING = "reading"
T_TEST = "test"
T_DETECT = "detect"
T_CAL = "cal"
T_CALPT = "calpt"
T_ERROR = "error"

# Columns of the "test" message, in the order the GUI shows them.
TEST_COLUMNS = ("dark1", "blue", "dark2", "amber", "diff_blue", "diff_amber", "net_blue", "net_amber",
                "rise_blue", "rise_amber", "spread_blue", "spread_amber")

# Keys of the "votes" object of a "detect" message, in display order.
VOTE_NAMES = ("clear", "algae", "cyano", "near", "invalid")

# Columns of the calibration point details table (fields of a "calpt" message).
CALPT_COLUMNS = ("blank", "sd")

# Calibration grid (docs/PROTOCOL.md section 2.8). The "cal" summary also sends these; its
# values win if they differ.
CAL_GAINS = ("0.5x", "1x", "2x", "4x", "8x", "16x", "32x", "64x", "128x", "256x", "512x")
CAL_DUTIES = (10, 20, 30, 40, 50, 60, 70, 80, 90, 100)

# "status" of a "calpt" message -> letter used in the "cal" grid strings.
CALPT_STATUS_LETTER = {"ok": "o", "saturated": "s", "ambient_light": "a", "weak": "w",
                       "unstable": "u", "none": "-"}

# Status letters of the "cal" grid -> (name, cell colour, text colour).
CAL_STATUS = {
    "o": ("ok", "#2e7d32", "#ffffff"),
    "s": ("saturated", "#c62828", "#ffffff"),
    "a": ("ambient light", "#6a1b9a", "#ffffff"),
    "w": ("weak", "#9e9e9e", "#202020"),
    "u": ("unstable", "#ef6c00", "#ffffff"),
    "-": ("not measured", "#424242", "#bdbdbd"),
}


class Cmd:
    """Command strings (docs/PROTOCOL.md section 3)."""

    BLUE = "b"
    AMBER = "a"
    OFF = "o"
    CYCLE = "c"
    DUTY_UP = "+"
    DUTY_DOWN = "-"
    READ = "r"
    STREAM = "m"
    GAIN_DOWN = "g"
    GAIN_UP = "G"
    I2C_SCAN = "s"
    TEST = "t"
    AUTO_TEST = "T"
    ABORT = "x"
    CALIBRATE = "z"
    CLEAR_CAL = "Z"
    CAL_TABLE = "k"
    HELP = "?"
    HELLO = "v"

    @staticmethod
    def duty_blue(pct: int) -> str:
        return f"pb{int(pct)}"

    @staticmethod
    def duty_amber(pct: int) -> str:
        return f"pa{int(pct)}"


# Commands the firmware accepts while busy (section 3.5).
ALLOWED_WHILE_BUSY = frozenset({Cmd.HELP, Cmd.HELLO, Cmd.ABORT, Cmd.AUTO_TEST})

# Detection banner: state -> (background colour, text colour).
DETECT_COLORS = {
    "no_data": ("#5f6368", "#ffffff"),
    "clear": ("#2e7d32", "#ffffff"),
    "algae": ("#00796b", "#ffffff"),
    "cyano": ("#ad1457", "#ffffff"),
    "uncertain": ("#ffb300", "#202020"),
    "confirm": ("#ef6c00", "#ffffff"),
}

# What the user says is in the box (GUI only, written to the session log, never sent to the
# firmware): (key used in the log, button text). Chlorella is a green alga: it has chlorophyll
# but no phycocyanin, so it should not give an amber signal.
SAMPLE_LABELS = (
    ("clean", "Clean water"),
    ("spirulina_low", "Spirulina (low)"),
    ("spirulina_high", "Spirulina (high)"),
    ("chlorella_low", "Chlorella (low)"),
    ("chlorella_high", "Chlorella (high)"),
)
STALE_COLORS = ("#9e9e9e", "#202020")

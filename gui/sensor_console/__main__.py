"""Entry point.

    python -m sensor_console            real device (pick the port in the window)
    python -m sensor_console --fake     simulated device, no hardware needed
    python -m sensor_console --port COM5
    python -m sensor_console --log-dir D:/logs   where the session log goes (default gui/logs)
"""

import argparse
import sys

from PySide6.QtWidgets import QApplication

from .main_window import MainWindow


def main() -> int:
    parser = argparse.ArgumentParser(prog="sensor_console", description="Bacteria sensor bench test console")
    parser.add_argument("--fake", action="store_true", help="use the simulated device and connect at once")
    parser.add_argument("--port", help="preselect this serial port, e.g. COM5 (does not connect)")
    parser.add_argument("--log-dir", help="folder for the session log file (default: gui/logs)")
    args, qt_args = parser.parse_known_args()

    app = QApplication([sys.argv[0], *qt_args])
    app.setStyle("Fusion")  # same look on Windows and macOS
    window = MainWindow(start_fake=args.fake, port=args.port, log_dir=args.log_dir)
    window.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())

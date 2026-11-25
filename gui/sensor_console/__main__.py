"""Entry point: python -m sensor_console [--fake]

Placeholder. The window, serial link and fake device are not written yet (docs/PLAN.md, section 6).
"""

import sys


def main() -> int:
    fake = "--fake" in sys.argv[1:]
    print(f"sensor_console placeholder (fake={fake}). GUI not implemented yet.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

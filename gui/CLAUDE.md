# gui/

## Commands (run in this folder, Windows paths; on macOS/Linux use `.venv/bin/python`)
- Setup: `python -m venv .venv` then `.venv\Scripts\python -m pip install -r requirements.txt`.
- Run: `.venv\Scripts\python -m sensor_console --fake` (simulated device, safe to run any time).
- Real device: `.venv\Scripts\python -m sensor_console`. Opens a COM port, so only when asked.
- Session logs go to `gui/logs/log_YYMMDD_hhmmss.txt` (one per program start). For your own
  headless checks pass `--log-dir <scratchpad>` so no test logs land in the repo.
- List ports (does not open them): `.venv\Scripts\python -m serial.tools.list_ports -v`.

## Layout (package `sensor_console/`, see docs/PLAN.md section 6)
- `__main__.py`: entry point, `--fake`, `--port`.
- `protocol.py`: constants from docs/PROTOCOL.md (channels + bar colours, commands, banner colours).
- `link.py`: `DeviceLink` base class (signals + shared line/JSON handling).
- `serial_link.py`: real port, reader thread. `fake_device.py`: simulated firmware.
- `channel_bars.py`: custom-painted bars. `cal_view.py`: Calibration tab (status grid per LED,
  point details). `session_log.py`: the log file (raw RX lines, TX, labels, notes).
  `main_window.py`: everything else in the window, including the sample label buttons.
- The fake device's calibration runs on a fast clock (~15 s, 2 runs per step); the real one
  takes ~17 minutes. Its test picks a random canned sample; cyano / uncertain ones run the confirmation
  sweep with canned per-run results and a canned final answer.

## Checking without a screen
- Run the window headless with `QT_QPA_PLATFORM=offscreen` (set `QT_QPA_FONTDIR=C:\Windows\Fonts`
  or text renders as boxes), drive it with `QTimer.singleShot` steps and save `window.grab()` PNGs.
  Keep such scripts in the scratchpad, not in the repo.

## Rules
- All protocol names, channel names, wavelengths and command strings live in `protocol.py`.
- `serial_link` and `fake_device` share one interface. The window must not know which it has.
- Serial reading happens off the GUI thread and reaches widgets only via Qt signals.
- Decode serial bytes with `errors="replace"`. Bad JSON goes to the log, never crashes.
- Allowed display transforms: scale to a fraction of `fs`, clipping, log scale, colours, stale
  timers. Nothing that derives new values from readings (no averaging, diffs, thresholds).
- The session log writes received lines unchanged (no reformatting of JSON). Sample labels are
  the user's statement for later analysis; they never go to the firmware.
- `fake_device` imitates the firmware's behaviour (state, busy refusals, errors) with canned or
  random data. It does not reimplement the detection rule.
- New dependencies go in `requirements.txt`.

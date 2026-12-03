# Boat companion app (Semester Project 3)

Desktop app (web technology, runs locally) for the autonomous water-sampling boat: plan a
route on a map, upload it, arm / start / emergency-stop the boat, watch live telemetry while in
Bluetooth range, calibrate and diagnose the bacteria sensor, and review a run afterwards.

This is a proof of concept for a student project, not a product. Clarity, safety, reliability
on the day of the demo and honesty about limits matter more than features, range or scale.

## How it fits together

```
 Browser (Firefox / Zen first, Chrome, Edge)          the UI: plain web, no hardware APIs
        │  HTTP + WebSocket to http://localhost:<port>
        ▼
 Python backend (FastAPI)                             runs on the user's laptop
   ├─ boat_link: Bluetooth LE to the boat (bleak)     ← the ONLY code that talks to the boat
   ├─ sim: simulated boat, same interface             ← development, tests, demos
   ├─ routes / runs / logs: files on disk
   └─ serves the built frontend
        │  Bluetooth LE (range is not a goal)
        ▼
 Boat (ESP32): autonomous navigation, SD-card log, BacteriaSensor library
```

- One way to run it: the **desktop executable** (PyInstaller bundle; large is fine). It starts
  the backend and opens the app in the default browser. Two processes (backend + browser) is
  fine. There is no server deployment.
- It is still built as a web app (Vite frontend, HTTP / WebSocket backend) because the UI is
  JavaScript; it only ever talks to `localhost`.
- Firefox has no Web Bluetooth (Mozilla does not plan it), which is why Bluetooth lives in the
  backend and the frontend stays plain web. This makes the UI work in every browser.
- The map uses online OpenStreetMap tiles. There are no offline maps in this version: without
  internet (e.g. at the lake) the map background may be missing; the route, boat position and
  samples must still be drawn and the app must keep working.

## Parts

- `backend/` – Python 3.11+, FastAPI + uvicorn, `bleak` for Bluetooth LE. REST for routes,
  runs and logs; one WebSocket that pushes live data to the frontend; session log files.
  `--sim` uses the simulated boat instead of Bluetooth.
- `frontend/` – JavaScript (TypeScript allowed), built with Vite into static files that the
  backend serves. Pages:
  - **Mission:** OSM map (Leaflet), draw / edit / delete waypoints (no land / water check),
    save / load routes, upload the route, **Arm**, **Start**, **Disarm**, live position and
    track. The **E-STOP** button is visible on every page (see Safety).
  - **Telemetry:** live boat state (arm state, mode, position, heading, speed, battery, link
    quality, errors, latest sensor data) with clear "stale / out of range" marking; log.
  - **Sensor:** calibration and diagnosis. Shows the sensor part of the telemetry stream (like
    the bench test console of the bacteria sensor rig: one bar per AS7341 channel, latest
    result and per-run details, calibration status and grid) plus buttons: LED test (blue /
    amber / off), single reading, test run, calibration with progress, gain / test power. The
    boat refuses these when they are not safe (e.g. while on a mission); show refusals. The
    boat side of every item already exists in the BacteriaSensor library (section 5).
  - **Runs:** download a run's data from the boat after the mission, confirm it is complete,
    review it (route, track, samples on the map), import an SD-card log file, export.
    Stretch: bacteria map overlay (see Open decisions).
- `backend/boat_link/` – the only code that talks to the boat. Interface: `connect`,
  `disconnect`, `send(message)`, events `message`, `connected`, `disconnected`, `error`.
  Implementations: `ble` (real boat) and `sim`.
- `backend/sim/` – simulated boat with the same messages and the same safety behaviour: boots
  disarmed, follows an uploaded route after arm + start, keeps going when the link drops,
  stops on E-stop, goes out of range now and then, answers sensor requests with canned data.
- `desktop/` – packaging of the executable.
- `docs/` – `PLAN.md` (design, decisions, milestones), `PROTOCOL.md` (app ↔ boat contract),
  `PROJECT.md` (background of the wider boat project, copied from the boat repo).

## Commands (fill in as they are created)
- Backend dev: `cd backend && .venv\Scripts\python -m app --sim` (simulated boat).
- Frontend dev: `cd frontend && npm run dev` (proxies API / WebSocket to the backend).
- Tests: `cd backend && .venv\Scripts\python -m pytest`, `cd frontend && npm test`.
- Desktop build: see `desktop/README.md`.

## Rules

### Safety (a real boat moves)
- Expected boat behaviour, which the app and the simulator must match:
  - The boat boots **disarmed** and never moves while disarmed.
  - The app **arms** it; **start** only works when armed; a route can only be replaced when
    the boat is disarmed (or not on a mission: as PROTOCOL.md defines it).
  - **Losing Bluetooth does not stop an armed boat**: it keeps going on its own and logs to its
    SD card. Only an explicit **E-stop** command (or the boat's own switch) stops it.
- **E-STOP** is visible on every page while connected, one click, no confirmation dialog, and
  never hidden by a dialog or a page change. The app re-sends it until the boat confirms it,
  and shows clearly whether it was confirmed. While the link is down it shows that the E-stop
  cannot reach the boat.
- **Arm** and **Start** need an explicit user action with a confirmation step showing what will
  happen (route, number of waypoints). Never arm or start automatically, never from a timer,
  never on reconnect.
- The app shows the boat's real arm state as the boat reports it, never what the app last sent.
- Never connect to the real boat, scan for or pair Bluetooth devices, or send arm / start /
  E-stop or any other command to hardware from a script or test without asking first. Tests
  use the simulator.

### Contract with the boat
- `docs/PROTOCOL.md` is the contract between this app and the boat firmware. **It is not
  decided yet.** Do not invent a wire format quietly: propose it in PROTOCOL.md, mark it as a
  proposal, and ask before building on it. Once agreed: change PROTOCOL.md first, then both
  sides; the protocol has a `proto` version, bumped on breaking changes.
- Transport: Bluetooth LE only (no Wi-Fi). Proposed shape: one "UART-style" service (a write
  characteristic app → boat, a notify characteristic boat → app) carrying newline-terminated
  JSON messages with a type field `t`.
- Every command gets an answer (accepted / refused + reason); safety commands are idempotent
  and carry an id so a re-sent E-stop is harmless.
- BLE packets are small (~20–240 bytes): keep messages compact. Long data (a route, a run's
  data, a log file) goes in numbered chunks with a total count and checksum; the receiver
  confirms. A route is never "half sent", and a run download is only marked complete when
  every chunk and the checksum match.
- Telemetry: about 1–2 messages per second while connected (position, state, battery, latest
  sensor data). Raw sensor channels are sent when there is a new reading, not on every message.
- Starting point for the sensor messages: the bacteria sensor bench protocol (sensor repo,
  `docs/PROTOCOL.md`, protocol 6: `reading`, `test`, `detect`, `cal`, `calpt`, `state`). Reuse its
  message shapes where they fit instead of designing new ones.
- Units in names or documented once: WGS84 decimal degrees (`lat`, `lon`), metres, seconds,
  percent; UTC times (ISO 8601 in logs, ms in messages).

### The app displays, the boat decides
- The app never computes, filters or judges sensor data. Detection ("cyanobacteria / none /
  uncertain") happens on the boat (BacteriaSensor library). The app shows what the boat says.
- Allowed display transforms: scaling, units, colours, map styling, stale-data timers, placing
  the boat's results at the boat's GPS positions. An interpolated surface (heat map) between
  sample points is a visualisation only: label it as such, never present it as measurements.

### Browsers
- **Firefox / Zen is the main target** (the developer uses Zen); Chrome and Edge must work too.
  Test every feature in Firefox first.
- No browser hardware APIs (Web Bluetooth, Web Serial, WebUSB, WebHID): they do not exist in
  Firefox. All hardware access goes through the backend.

### Maps
- OpenStreetMap tiles, used interactively, with "© OpenStreetMap contributors" shown.
- Respect the OpenStreetMap tile usage policy: never bulk-download or prefetch tiles.
- No offline map feature in this version. The app must keep working without tiles.

### Simulator first
- Every feature must also work against the simulated boat (`--sim`). Build it there first.
- The simulator imitates the boat's behaviour (states, arm / start / E-stop rules, refusals,
  link loss, timing) with canned or random data. It does not reimplement the boat's navigation
  or the detection algorithm.
- You cannot see the hardware. The user tests against the real boat and reports back.

### Logs and data
- Every session writes a log file (`logs/log_YYMMDD_hhmmss.txt` or similar): every message from
  and to the boat, unchanged, with a PC timestamp, plus link events, user notes and sample
  labels. Flushed per line. These logs are evidence for the report.
- Routes are saved as GeoJSON files so they can be reloaded and re-sent.
- The boat's SD card is the complete record of a run; the app's live log is a partial copy.
  Run data downloaded from the boat (or imported from the SD card) is stored per run.
- Export: route as GeoJSON / GPX, telemetry and sample results as CSV.

### Code
- Readable for students: small modules, type hints in Python, JSDoc / TypeScript types in JS,
  comments that explain why. No clever abstractions without a reason.
- Python: one venv (`backend/.venv`), dependencies pinned in `requirements.txt`.
  JS: `package-lock.json` committed. All JS dependencies bundled by Vite (no CDN at run time).
- Bluetooth I/O never blocks the event loop (async in FastAPI, events in the frontend). Bad or
  unknown messages go to the log and never crash the app. Reconnects are automatic and visible.
- Automated tests for: protocol encode / decode, chunking and completeness checks, the safety
  state machine (disarmed at boot, arm before start, E-stop re-send), the simulator.

### Working with me
- Docs: `docs/PLAN.md` is the plan. Read it before larger tasks; keep it up to date when a
  decision is made. `docs/PROJECT.md` is background: do not edit it unless asked.
- Be honest about limits: this is a proof of concept.
- Ask before changing anything outside this folder.
- Never push to GitHub (commit only when asked). I push.

## Open decisions (decide, then record in docs/PLAN.md)
1. **Protocol** (see Rules → Contract): messages for route upload, arm / disarm / start /
   E-stop, telemetry, sensor commands and data, run download, errors.
2. **Boat-side limits while armed and out of range** (e.g. geofence around the route, maximum
   mission time, return / stop at the last waypoint), since the app cannot reach the boat then.
3. **What the boat sends for the Sensor page:** the boat library (BacteriaSensor.h, section 5)
   provides it all: status snapshot, live AS7341 readings (single reads and every phase of a
   test / calibration), per-run details, LED test, manual reading, gain / test power, the
   calibration grid and point details. Still to decide: which of these the boat forwards in
   telemetry vs. on request, and their message shapes.
4. **Run data format** for download / SD import (compact CSV lines vs. JSON).
5. **Stretch: bacteria map overlay** on the Runs page: sample points coloured by the boat's
   answer (cyanobacteria / none / uncertain) and sized by signal, with route and track;
   optional interpolated layer, labelled as visualisation.

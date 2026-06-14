# VLC IP-Camera Watchdog — Design

**Date:** 2026-06-07
**Plugin:** obs-http-control

## Problem

On a VLC source, OBS does **not** reconnect to an RTSP stream after the camera
powers off and back on (known, historical OBS/VLC behaviour). The source's
internal state is **not** reliable for detecting the drop. Today the user fixes
it by manually removing and re-adding the source.

## Goal

A watchdog that auto-discovers network VLC sources, detects when their camera
host goes down and comes back (via host probing, **not** OBS source state), and
programmatically restarts only the affected source on the down→up edge — so the
camera re-attaches with no manual intervention.

## Principles

- **Auto-discovery.** Enumerate VLC sources at runtime. No hand-configured IP or
  source lists.
- **Filter by URL.** For each VLC source, read the playlist URLs:
  - Network URL with a host (`rtsp://`, `http://`, `https://`, `rtmp://`, …) →
    **watch**.
  - Local file path (`C:\…\music.mp3`, `file://…`, no network host) → **ignore**.
    (The user's local-media music VLC source must never be touched.)
- **Detect via host probe**, not via source state.
- **Restart only on the rising edge** (confirmed down → confirmed up). Never
  restart a source whose host was always up; never restart in a loop while the
  host is still down.

## Architecture

New module `src/watchdog.cpp` / `src/watchdog.hpp`, reusing existing
infrastructure (config section, logging, UI-thread marshalling via
`obs_queue_task`). Added to `CMakeLists.txt` `target_sources`.

### Public interface

```cpp
void watchdog_start(bool enabled, int interval_sec);        // on FINISHED_LOADING
void watchdog_reconfigure(bool enabled, int interval_sec);  // after Settings dialog accept
void watchdog_set_enabled(bool enabled);                    // runtime kill-switch (HTTP /watchdog/on|off)
void watchdog_stop();                                       // on obs_module_unload
```

`watchdog_set_enabled` applies the change live and persists `WatchdogEnabled` to
config; all four are expected to run on the UI thread (HTTP handlers marshal via
`obs_queue_task`).

### Components

1. **Timer (UI thread).** A `QTimer` parented to the OBS main window,
   lambda-connected (no new moc class). Starts on
   `OBS_FRONTEND_EVENT_FINISHED_LOADING`. Interval = `WatchdogIntervalSec`
   (default 5 s). Disabled entirely when `WatchdogEnabled` is false.

2. **Enumeration + URL extraction (UI thread, in the tick).**
   - `obs_enum_sources`; for each source with id exactly `"vlc_source"`:
     - `obs_source_get_settings`, get the `"playlist"` `obs_data_array`.
     - For each item, read `"value"` (the path/URL).
   - Parse each value: extract scheme + host + port.
     - Network scheme with a host → record `(source_name, host, port)`.
       Default port 554 for `rtsp`, else scheme default; explicit `:port` in the
       URL wins.
     - No network host (drive-letter path, UNC, `file://`, bare filename) →
       skip.
   - Refcount discipline: the `obs_enum_sources` callback receives a **borrowed**
     reference — do **not** release it. The `obs_source_get_settings` result
     **is** released. `obs_get_source_by_name` (used later for restart) **is**
     released.
   - De-duplicate to a unique host list (a host may back several sources).
   - Hand the target set to the worker thread; return immediately.

3. **Probe worker (background thread).** Persistent thread, condvar-signalled by
   the tick. If a previous round is still in flight, the tick skips (no pile-up).
   For each unique host: TCP `connect()` to `host:port`, ~1.5 s timeout
   (non-blocking socket + `select`). Result = reachable / not.
   - **State per host:** `reachable` (last confirmed) + a consecutive-reading
     counter.
   - **Anti-flap:** a new reading must repeat **2** consecutive times before it
     flips the confirmed state. A single dropped probe does not trigger anything.
   - On a confirmed **down → up** transition: queue an `OBS_TASK_UI` carrying the
     host; on the UI thread, for every source whose host matches **and is not
     suspended** (see Anti-loop), look it up by name,
     `obs_source_update(src, settings)` with its current settings (forces media
     reopen), release.
   - The UI never blocks on the network — all `connect()`/`select()` happens on
     the worker.

4. **Restart (UI thread).** `obs_source_update(src, src_settings)` re-runs the
   VLC source's `update` callback, which rebuilds the media list from the
   playlist — the programmatic equivalent of remove-and-re-add. (`vlcs_update`,
   `vlc-video-source.c`.)

### Anti-loop guard (per-source)

Distinct from anti-flap: anti-flap filters **detection** noise; anti-loop
prevents obsessive restarts of a genuinely-broken camera mid-broadcast.

- **Per-source restart accounting.** Keyed by source name, keep a sliding window
  of recent restart timestamps (`std::chrono::steady_clock`, a small `deque`).
  On each restart, push "now" and drop entries older than
  `ANTI_LOOP_WINDOW_SEC`.
- **Suspend.** If a source is restarted more than `ANTI_LOOP_MAX_RESTARTS`
  (default **3**) times within `ANTI_LOOP_WINDOW_SEC` (default **60 s**),
  **suspend the watchdog on that source only**: stop restarting it, leave it as
  is, and emit **one** `LOG_WARNING`
  (`"watchdog sospeso su <source>: troppi restart, possibile problema
  persistente"`). Suspension is **per-source**, never global — other cameras stay
  watched.
- **Re-arm.** A suspended source becomes watchable again when its host has been
  **continuously reachable** (no confirmed down) for `ANTI_LOOP_REARM_CALM_SEC`
  (default **300 s** ≈ a few minutes), or on OBS restart / `watchdog_reconfigure`
  (which resets watchdog state). Probing of a suspended source's host continues
  (cheap) so the calm timer can advance — only the **restart action** is
  withheld.
- Suspension state and the restart window live in the UI-thread-owned source map
  (same place the restart decision executes), so no extra locking.

### Threading & lifecycle

- Timer fires on the Qt/OBS UI thread → enumeration and all `obs_source_*` calls
  that read/restart sources run on the UI thread (matching the rest of the
  plugin).
- Network probing runs only on the worker thread.
- `watchdog_stop()` stops the timer, signals the worker to exit, and joins it.
- `watchdog_reconfigure()` updates the interval / enabled flag and restarts the
  timer (and worker if needed) without leaking.

## Config / UI

Config section `HttpControl` (existing):
- `WatchdogEnabled` — bool, default **true**.
- `WatchdogIntervalSec` — int, default **5**.

Anti-loop constants are compile-time (not exposed in the dialog, to keep the UI
simple): `ANTI_LOOP_MAX_RESTARTS` = 3, `ANTI_LOOP_WINDOW_SEC` = 60,
`ANTI_LOOP_REARM_CALM_SEC` = 300, `ANTI_FLAP_CONSECUTIVE` = 2.

Defaults registered in `obs_module_load` alongside the existing keys. The
Settings dialog (`HttpControlSettingsDialog`) gains a checkbox ("Enable camera
watchdog") and a spinbox ("Watchdog interval (s)", range e.g. 1–300). On accept,
the values are persisted and `watchdog_reconfigure` is called. New locale strings
in `data/locale/en-US.ini`.

### Kill-switch (runtime)

- **Dialog toggle is hot.** Toggling "Enable camera watchdog" takes effect
  **immediately** via `watchdog_reconfigure` — no OBS restart. Enabling starts
  the timer; disabling stops the timer (and the source/host state is reset, so a
  later re-enable starts clean).
- **HTTP endpoints** (token-protected, added to the existing `kRoutes[]` table):
  - `POST /watchdog/on` → enable the watchdog.
  - `POST /watchdog/off` → disable it.

  Like every state-changing command, the handler marshals to the UI thread
  (`obs_queue_task(OBS_TASK_UI, …)`) and calls `watchdog_set_enabled(bool)`, which
  applies the change live **and** persists `WatchdogEnabled` to config so it
  survives a restart. Routed before the `start`/`stop` rules so the
  optional-token regex can't swallow `/watchdog/...` (same ordering rationale as
  `record/start`). Auto-documented in `/help` and `/help.html` for free.

### Adaptive probing — deferred (deliberate)

The first version uses a **fixed** interval for all hosts. A non-blocking TCP
connect that closes immediately is cheap even across several hosts every few
seconds, so per-host adaptive cadence (slow when healthy, fast on a down host)
is intentionally **out of scope** for v1 — noted here so it reads as a choice,
not an omission. Easy to add later without touching the public interface.

## Logging

- One `LOG_WARNING` when a host is **confirmed down**, naming the affected
  source(s).
- One `LOG_INFO` when a host comes back and a source is **restarted**, naming the
  source.
- One `LOG_WARNING` (once) when a source is **suspended** by the anti-loop guard.
- One event = one line. No per-tick logging.

## Out of scope

- Watchdog on Media Source or other source types (network VLC sources only).
- Notifying Home Assistant of camera drops (possible future extension: expose
  camera state in `/status`).

## Testing

1. Build clean, zero warnings (VS-bundled CMake 4.2.3, `windows-x64` preset).
2. With OBS open and an RTSP VLC source live, power off the camera (or unplug its
   network). Confirm a single `LOG_WARNING` (down) after the anti-flap window.
3. Power the camera back on. Confirm a `LOG_INFO` restart line and that the
   source re-attaches with no manual action.
4. Confirm the **local-media music** VLC source is never probed or restarted
   (its URL has no network host → filtered out).
5. **Anti-loop:** force >3 restarts within 60 s on one camera (rapid down/up
   cycling) → confirm a single "watchdog sospeso" `LOG_WARNING`, that the source
   stops being restarted, and that other cameras keep working.
6. **Kill-switch:** toggle "Enable camera watchdog" in the dialog and confirm it
   takes effect with no OBS restart; `curl -X POST -H "X-Auth-Token: {T}"
   http://HOST:5002/watchdog/off` (and `/on`) toggles it remotely.

## Notes

- TCP-connect probe chosen over ICMP: no new dependency (`ws2_32` already linked,
  `_WIN32_WINNT=0x0601` already set), no ICMP privileges, and it tests the actual
  RTSP endpoint rather than just the IP stack.

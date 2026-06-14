# OBS ↔ Home Assistant integration — Design

**Date:** 2026-06-14
**Status:** Approved (brainstorming) — pending spec review
**Author:** Andrea + Claude

## Goal

Expose OBS Studio (driven by the existing `obs-http-control` C++ plugin) in Home
Assistant as **native entities** — switches, a select, and sensors with live
state — instead of the current "blind `rest_command` + one status sensor" setup.
Additionally surface **whole-PC** CPU/RAM/GPU usage of the OBS machine (the real
system values, *not* OBS's internal encoder/render stats).

## Scope decisions (from brainstorming)

| Decision | Choice |
|---|---|
| Integration style | **Custom HA integration** (Python `custom_components/`), not YAML templates, not MQTT |
| System metrics source | **Extend the plugin** with a new `GET /system` endpoint (no extra agent) |
| GPU metric | **Utilization % only, vendor-agnostic** via Windows PDH "GPU Engine" counter (no NVML) |
| Distribution | **HACS** (custom repository) |
| Code location | **Same repo**, integration at `custom_components/obs_http_control/` (HACS root layout) |
| Default poll interval | **10 s** (configurable via options flow) |
| Watchdog switch | **Out of scope for v1** (`/status` does not report watchdog state) |

## Two deliverables, one spec

### Repo layout

```
ObsHttpPlugin/
├─ src/                          # existing C++ plugin (+ new h_system handler)
├─ custom_components/
│  └─ obs_http_control/          # NEW Home Assistant integration
│     ├─ __init__.py
│     ├─ manifest.json
│     ├─ const.py
│     ├─ config_flow.py
│     ├─ coordinator.py
│     ├─ entity.py               # shared base (DeviceInfo, availability)
│     ├─ switch.py
│     ├─ select.py
│     ├─ sensor.py
│     ├─ binary_sensor.py
│     ├─ strings.json
│     └─ translations/{en,it}.json
├─ hacs.json                     # NEW (HACS metadata, repo root)
└─ tests/ha/                     # NEW pytest suite for the integration
```

---

## Deliverable 1 — Plugin `GET /system`

A new read-only endpoint added to the **existing dispatch table** in
`src/commands.cpp`, so it is automatically routed *and* documented in
`/help` and `/help.html`.

### Route entry

```cpp
{Method::GET, "system", h_system, true,
 "Uso risorse del PC (CPU/RAM/GPU) in JSON", ""},
```

`open = true`: read-only, no token, consistent with `/status` and `/scenes`.

### Response JSON

```json
{
  "cpu_percent": 23.5,
  "gpu_percent": 41.0,
  "ram_percent": 58,
  "ram_used_mb": 18742,
  "ram_total_mb": 32605,
  "gpu_available": true
}
```

### Implementation (Windows, `#ifdef _WIN32`)

- **CPU%** — PDH counter `\Processor(_Total)\% Processor Time`.
- **GPU%** — PDH wildcard `\GPU Engine(*engtype_3D)\Utilization Percentage`;
  sum across returned instances, clamp to `0..100`. If the counter path yields
  no instances (no/unsupported GPU), set `gpu_available=false` and
  `gpu_percent=0`.
- **RAM** — `GlobalMemoryStatusEx`: `dwMemoryLoad` → `ram_percent`;
  `ullTotalPhys`/`ullAvailPhys` → `ram_total_mb` / `ram_used_mb`.

PDH `%`-style counters require **two samples**. The handler is stateless: per
request it opens a PDH query, calls `PdhCollectQueryData`, sleeps ~100 ms,
collects again, then formats. Acceptable latency at a 10 s poll cadence. JSON is
built with `obs_data_t` (no external libs), matching `/status`.

Non-Windows builds: compile a stub that returns `gpu_available=false` and zeros
(the plugin targets Windows per the project toolchain, so this is just to keep
other platforms compiling).

### Plugin verification

No C++ unit harness exists. Verify manually:

```powershell
curl.exe http://<host>:5002/system
```

Assert: all fields present; `cpu_percent`/`gpu_percent`/`ram_percent` within
`0..100`; `ram_used_mb <= ram_total_mb`. Optional: a tiny range-sanity check.

---

## Deliverable 2 — Home Assistant integration

Domain: **`obs_http_control`**. One **device** per OBS instance
(`identifiers = {(DOMAIN, "<host>:<port>")}`, name `OBS (<host>)`) grouping all
entities.

### Entities

| Entity id | Platform | State source | Action |
|---|---|---|---|
| `switch.obs_streaming` | switch | `/status`.streaming | POST `/start` · `/stop` |
| `switch.obs_recording` | switch | `/status`.recording | POST `/record/start` · `/record/stop` |
| `select.obs_scene` | select | options ← `/scenes`.scenes[].name; current ← `/status`.current_scene | POST `/scene?name=<urlencoded>` |
| `binary_sensor.obs_studio_mode` | binary_sensor | `/status`.studio_mode | — |
| `binary_sensor.obs_replay_buffer` | binary_sensor | `/status`.replay_buffer_active | — |
| `sensor.obs_stream_duration` | sensor (s, measurement) | `/status`.stream_duration_sec | — |
| `sensor.obs_record_duration` | sensor (s, measurement) | `/status`.record_duration_sec | — |
| `sensor.obs_cpu` | sensor (%, measurement) | `/system`.cpu_percent | — |
| `sensor.obs_gpu` | sensor (%, measurement) | `/system`.gpu_percent | — |
| `sensor.obs_ram` | sensor (%, measurement) | `/system`.ram_percent | — |
| `sensor.obs_ram_used` | sensor (MB, measurement) | `/system`.ram_used_mb | — |

Scene is represented by the `select` only — no redundant scene sensor (YAGNI).

### Components

- **`config_flow.py`** — UI setup step collecting `host`, `port` (default 5002),
  `token`. Validates by calling `/status`; aborts on duplicate
  `host:port` (`unique_id`). **Options flow** exposes the poll interval
  (default 10 s).
- **`coordinator.py`** — `DataUpdateCoordinator` that, each cycle, fetches
  `/status`, `/scenes`, and `/system` **concurrently** via HA's shared aiohttp
  session (`async_get_clientsession`). Merges into one data dict consumed by all
  entities. Any fetch failing (OBS down / network) → `UpdateFailed` → entities
  become *unavailable*. Commands (POST) send the `X-Auth-Token` header and, on
  non-2xx (e.g. 403 wrong token), raise `HomeAssistantError` surfaced in the UI;
  on success they request an immediate coordinator refresh.
- **`entity.py`** — shared `CoordinatorEntity` base providing `DeviceInfo` and
  availability.
- **`manifest.json`** — `domain: obs_http_control`, `iot_class: local_polling`,
  `config_flow: true`, `integration_type: device`, no external Python deps
  (uses HA's bundled aiohttp), versioned for HACS.
- **Translations** — `strings.json` + `translations/en.json` + `translations/it.json`.

### HACS

`hacs.json` at repo root (`name`, default integration content type). Integration
at `custom_components/obs_http_control/` (HACS default layout). Installable as a
custom repository; updates via HACS using `manifest.json` `version`.

### Integration testing (TDD layer)

Use `pytest-homeassistant-custom-component`:

- **config_flow** — happy path creates entry; unreachable host shows
  `cannot_connect`; duplicate aborts.
- **coordinator** — parses mocked `/status` + `/scenes` + `/system` into the
  expected data dict; a failing fetch raises `UpdateFailed`.
- **switch** — `is_on` reflects mocked status; `turn_on`/`turn_off` POST the
  correct URL with the token header.
- **select** — options/current from mocked data; `select_option` POSTs
  `/scene?name=` URL-encoded.
- **sensors/binary_sensors** — values map from mocked `/status` and `/system`.

## Data flow

```
HA coordinator ──(every 10s, concurrent GET)──> /status  /scenes  /system
      │                                              │
      └── merged data dict ──> switch / select / sensor / binary_sensor entities
HA user action ──(POST + X-Auth-Token)──> /start /stop /record/* /scene  ──> refresh
```

## Error handling summary

| Condition | Behavior |
|---|---|
| OBS unreachable / timeout | Coordinator `UpdateFailed` → all entities *unavailable* |
| Wrong token on a command | POST returns 403 → `HomeAssistantError` shown to user; state unchanged |
| `/system` GPU counter absent | `gpu_available=false`, `gpu_percent=0`; sensor reads 0 |
| Scene set to unknown name | Plugin logs a warning, returns OK; select reverts on next refresh |

## Out of scope (v1)

- Watchdog on/off switch (needs watchdog state added to `/status` first).
- Replay buffer / virtual camera control (no endpoints today).
- NVML-based GPU detail (VRAM/temperature).
- Per-core CPU, temperatures, disk/network metrics.

## Open follow-ups (future)

- Add watchdog state to `/status`, then a `switch.obs_watchdog`.
- Optionally poll `/scenes` less frequently than `/status`/`/system`.

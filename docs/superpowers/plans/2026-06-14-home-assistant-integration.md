# OBS ↔ Home Assistant Integration Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Expose OBS (via the `obs-http-control` plugin) in Home Assistant as native entities (streaming/recording switches, scene select, status + whole-PC CPU/RAM/GPU sensors), adding a `GET /system` endpoint to the C++ plugin and a HACS-installable Python integration.

**Architecture:** Two deliverables in one repo. (1) The plugin gains a read-only `GET /system` endpoint returning whole-PC CPU/RAM/GPU via Windows PDH counters + `GlobalMemoryStatusEx`. (2) A `custom_components/obs_http_control/` integration polls `/status`, `/scenes`, `/system` through one `DataUpdateCoordinator` and surfaces entities grouped under a single device.

**Tech Stack:** C++17 (libobs, cpp-httplib, Win32 PDH); Python (Home Assistant custom integration, aiohttp); pytest-homeassistant-custom-component; HACS.

---

## File Structure

**Plugin (C++) — modified:**
- `src/commands.cpp` — add system-metrics helper + `h_system` handler + route entry (no new files, no CMake change; PDH linked via `#pragma comment(lib, "pdh.lib")`).

**Integration (Python) — new, under `custom_components/obs_http_control/`:**
- `manifest.json` — integration metadata (HACS-versioned).
- `const.py` — `DOMAIN`, defaults.
- `api.py` — `ObsApiClient` (thin async wrapper over the endpoints) + `ObsApiError`.
- `coordinator.py` — `ObsDataUpdateCoordinator` (concurrent fetch + merge).
- `__init__.py` — setup/unload, `ObsConfigEntry` type, platform forwarding.
- `entity.py` — `ObsEntity` base (DeviceInfo, availability).
- `switch.py` — streaming + recording.
- `select.py` — scene.
- `sensor.py` — durations + cpu/gpu/ram/ram_used.
- `binary_sensor.py` — studio_mode + replay_buffer.
- `config_flow.py` — config + options flow.
- `strings.json`, `translations/en.json`, `translations/it.json`.

**Repo root — new:**
- `hacs.json` — HACS metadata.
- `.gitignore` — ignore build/venv artifacts.
- `tests/ha/` — pytest suite + `conftest.py`.

---

## Task 0: Initialize git + .gitignore

The plan relies on frequent commits; this repo is not yet a git repo.

**Files:**
- Create: `.gitignore`

- [ ] **Step 1: Create `.gitignore`**

```gitignore
# Build outputs
build_x64/
build_macos/
build_x86_64/
.deps/
dist/

# Python / tests
.venv/
__pycache__/
*.pyc
.pytest_cache/
```

- [ ] **Step 2: Init repo and first commit**

```powershell
git init
git add .gitignore docs README.md src data cmake CMakeLists.txt CMakePresets.json pack.ps1
git commit -m "chore: initialize git repository with .gitignore"
```

Expected: a commit is created; `git status` shows `build_x64/`, `.deps/`, `dist/` ignored.

---

## Task 1: Plugin — system-metrics helper

Add a Windows metrics helper inside `src/commands.cpp` (kept in this file to avoid a CMakeLists edit, which would trigger a CMake reconfigure — known fragile on this machine).

**Files:**
- Modify: `src/commands.cpp` (top includes + new helper before the `namespace {` block at line ~382)

- [ ] **Step 1: Add PDH includes after the existing includes block**

After the existing `#include` lines (around line 28, after `#include <vector>`), add:

```cpp
#ifdef _WIN32
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#pragma comment(lib, "pdh.lib")
#endif
```

- [ ] **Step 2: Add the metrics struct + collector** before the `// =====` "Pagine statiche" section (around line 322)

```cpp
// =====================================================================
// Metriche di sistema dell'INTERO PC (non quelle interne di OBS).
// CPU% e GPU% via PDH (contatori inglesi -> indipendenti dalla lingua di
// Windows); RAM via GlobalMemoryStatusEx. I contatori "%" PDH richiedono due
// campioni: una sola query con ~100ms tra i due CollectQueryData.
// =====================================================================
struct SystemMetrics {
	double    cpu_percent   = 0.0;
	double    gpu_percent   = 0.0;
	int       ram_percent   = 0;
	long long ram_used_mb   = 0;
	long long ram_total_mb  = 0;
	bool      gpu_available = false;
};

#ifdef _WIN32
static SystemMetrics get_system_metrics()
{
	SystemMetrics m;

	MEMORYSTATUSEX ms{};
	ms.dwLength = sizeof(ms);
	if (GlobalMemoryStatusEx(&ms)) {
		m.ram_percent  = (int)ms.dwMemoryLoad;
		m.ram_total_mb = (long long)(ms.ullTotalPhys / (1024ull * 1024ull));
		m.ram_used_mb  = (long long)((ms.ullTotalPhys - ms.ullAvailPhys) /
					     (1024ull * 1024ull));
	}

	PDH_HQUERY query = nullptr;
	if (PdhOpenQuery(nullptr, 0, &query) != ERROR_SUCCESS)
		return m;

	PDH_HCOUNTER cpu = nullptr, gpu = nullptr;
	bool have_cpu = PdhAddEnglishCounterW(
		query, L"\\Processor(_Total)\\% Processor Time", 0, &cpu) ==
		ERROR_SUCCESS;
	bool have_gpu = PdhAddEnglishCounterW(
		query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0,
		&gpu) == ERROR_SUCCESS;

	PdhCollectQueryData(query);
	Sleep(100);
	PdhCollectQueryData(query);

	if (have_cpu) {
		PDH_FMT_COUNTERVALUE v{};
		if (PdhGetFormattedCounterValue(cpu, PDH_FMT_DOUBLE, nullptr,
						&v) == ERROR_SUCCESS) {
			m.cpu_percent = v.doubleValue;
			if (m.cpu_percent < 0.0) m.cpu_percent = 0.0;
			if (m.cpu_percent > 100.0) m.cpu_percent = 100.0;
		}
	}

	if (have_gpu) {
		DWORD size = 0, count = 0;
		PDH_STATUS st = PdhGetFormattedCounterArrayW(
			gpu, PDH_FMT_DOUBLE, &size, &count, nullptr);
		if (st == PDH_MORE_DATA && size > 0) {
			std::vector<BYTE> buf(size);
			auto *items =
				reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(
					buf.data());
			if (PdhGetFormattedCounterArrayW(gpu, PDH_FMT_DOUBLE,
							 &size, &count,
							 items) == ERROR_SUCCESS) {
				m.gpu_available = true;
				double total = 0.0;
				for (DWORD i = 0; i < count; ++i)
					if (items[i].FmtValue.CStatus ==
					    PDH_CSTATUS_VALID_DATA)
						total += items[i].FmtValue.doubleValue;
				if (total < 0.0) total = 0.0;
				if (total > 100.0) total = 100.0;
				m.gpu_percent = total;
			}
		}
	}

	PdhCloseQuery(query);
	return m;
}
#else
static SystemMetrics get_system_metrics() { return SystemMetrics{}; }
#endif
```

- [ ] **Step 3: Commit**

```powershell
git add src/commands.cpp
git commit -m "feat(plugin): add whole-PC system metrics collector (PDH + GlobalMemoryStatusEx)"
```

---

## Task 2: Plugin — `h_system` handler + route

**Files:**
- Modify: `src/commands.cpp` (add handler near other `h_*` handlers ~line 320; add route to `kRoutes[]` ~line 426)

- [ ] **Step 1: Add the handler** right after `h_scene_set` (around line 320, before the static-pages section)

```cpp
static void h_system(const httplib::Request &, httplib::Response &res)
{
	SystemMetrics m = get_system_metrics();

	obs_data_t *d = obs_data_create();
	obs_data_set_double(d, "cpu_percent", m.cpu_percent);
	obs_data_set_double(d, "gpu_percent", m.gpu_percent);
	obs_data_set_int(d, "ram_percent", m.ram_percent);
	obs_data_set_int(d, "ram_used_mb", m.ram_used_mb);
	obs_data_set_int(d, "ram_total_mb", m.ram_total_mb);
	obs_data_set_bool(d, "gpu_available", m.gpu_available);

	res.set_content(obs_data_get_json(d), "application/json");
	obs_data_release(d);
}
```

- [ ] **Step 2: Register the route** in `kRoutes[]`, right after the `status` and `scenes` GET entries (after line 429, before the `help` entry)

```cpp
	{Method::GET, "system", h_system, true,
	 "Uso risorse del PC: CPU/RAM/GPU in JSON", ""},
```

- [ ] **Step 3: Build with the VS-bundled CMake** (avoids the PATH CMake that breaks reconfigure)

```powershell
$cmake = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake --build build_x64 --config RelWithDebInfo
```

Expected: build succeeds; `build_x64\RelWithDebInfo\obs-http-control.dll` is updated. No reconfigure runs (CMakeLists unchanged).

- [ ] **Step 4: Commit**

```powershell
git add src/commands.cpp
git commit -m "feat(plugin): add GET /system endpoint (CPU/RAM/GPU)"
```

---

## Task 3: Plugin — deploy + verify `/system`

This requires restarting OBS (manual). The agent prepares the package; the human deploys and reports the curl output.

**Files:** none (uses `pack.ps1`)

- [ ] **Step 1: Package the plugin**

```powershell
powershell -ExecutionPolicy Bypass -File .\pack.ps1
```

Expected: `dist\obs-http-control.zip` created.

- [ ] **Step 2: (Human) Deploy + restart OBS**

Unzip into `C:\ProgramData\obs-studio\plugins\` (overwrite), then restart OBS.

- [ ] **Step 3: Verify the endpoint**

```powershell
curl.exe http://10.0.0.40:5002/system
```

Expected: JSON with `cpu_percent`, `gpu_percent`, `ram_percent`, `ram_used_mb`, `ram_total_mb`, `gpu_available`. Assert manually: each `*_percent` is 0–100; `ram_used_mb <= ram_total_mb`; `gpu_available` is `true` on a normal GPU PC.

- [ ] **Step 4: Confirm it self-documented**

```powershell
curl.exe http://10.0.0.40:5002/help
```

Expected: the `commands` array now includes `{"method":"GET","path":"/system", ...}`.

---

## Task 4: Integration — test environment + skeleton

**Files:**
- Create: `custom_components/obs_http_control/const.py`
- Create: `custom_components/obs_http_control/manifest.json`
- Create: `hacs.json`
- Create: `tests/ha/conftest.py`
- Create: `pytest.ini`

- [ ] **Step 1: Create the venv and install test deps**

```powershell
py -3 -m venv .venv
.venv\Scripts\python -m pip install --upgrade pip
.venv\Scripts\python -m pip install homeassistant pytest-homeassistant-custom-component pytest-asyncio
```

Expected: install completes. (Note: this is a project-local venv only.)

- [ ] **Step 2: `const.py`**

```python
"""Constants for the OBS HTTP Control integration."""

DOMAIN = "obs_http_control"
DEFAULT_PORT = 5002
DEFAULT_SCAN_INTERVAL = 10
```

- [ ] **Step 3: `manifest.json`**

```json
{
  "domain": "obs_http_control",
  "name": "OBS HTTP Control",
  "version": "0.1.0",
  "codeowners": ["@andreacrescentini"],
  "config_flow": true,
  "documentation": "https://github.com/andreacrescentini/ObsHttpPlugin",
  "integration_type": "device",
  "iot_class": "local_polling",
  "issue_tracker": "https://github.com/andreacrescentini/ObsHttpPlugin/issues",
  "requirements": []
}
```

- [ ] **Step 4: `hacs.json`** (repo root)

```json
{
  "name": "OBS HTTP Control",
  "content_in_root": false,
  "render_readme": true,
  "homeassistant": "2024.12.0"
}
```

- [ ] **Step 5: `pytest.ini`** (repo root)

```ini
[pytest]
asyncio_mode = auto
testpaths = tests/ha
```

- [ ] **Step 6: `tests/ha/conftest.py`**

```python
"""Shared test fixtures."""
import pytest

pytest_plugins = "pytest_homeassistant_custom_component"


@pytest.fixture(autouse=True)
def auto_enable_custom_integrations(enable_custom_integrations):
    """Load custom_components/ during tests."""
    yield
```

- [ ] **Step 7: Commit**

```powershell
git add custom_components/obs_http_control/const.py custom_components/obs_http_control/manifest.json hacs.json pytest.ini tests/ha/conftest.py
git commit -m "chore(ha): scaffold integration + test environment"
```

---

## Task 5: Integration — API client (`api.py`)

**Files:**
- Create: `custom_components/obs_http_control/api.py`
- Test: `tests/ha/test_api.py`

- [ ] **Step 1: Write the failing test**

```python
"""Tests for ObsApiClient."""
import re

import aiohttp
import pytest
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from custom_components.obs_http_control.api import ObsApiClient, ObsApiError


async def test_get_status(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/status", json={"streaming": True})
    client = ObsApiClient(async_get_clientsession(hass), "h", 5002, "")
    assert await client.get_status() == {"streaming": True}


async def test_set_scene_encodes_name_and_sends_token(hass, aioclient_mock):
    aioclient_mock.post(re.compile(r".*/scene.*"))
    client = ObsApiClient(async_get_clientsession(hass), "h", 5002, "tok")
    await client.set_scene("Scena Live")
    method, url, _data, headers = aioclient_mock.mock_calls[0]
    assert method == "POST"
    assert "name=Scena%20Live" in str(url)
    assert headers["X-Auth-Token"] == "tok"


async def test_error_wrapped(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/status", exc=aiohttp.ClientError())
    client = ObsApiClient(async_get_clientsession(hass), "h", 5002, "")
    with pytest.raises(ObsApiError):
        await client.get_status()
```

- [ ] **Step 2: Run it to verify it fails**

Run: `.venv\Scripts\python -m pytest tests/ha/test_api.py -v`
Expected: FAIL (ModuleNotFoundError: api).

- [ ] **Step 3: Implement `api.py`**

```python
"""Thin async client over the obs-http-control HTTP endpoints."""
from __future__ import annotations

from urllib.parse import quote

import aiohttp


class ObsApiError(Exception):
    """Raised when the plugin is unreachable or returns an error status."""


class ObsApiClient:
    """Async wrapper over the plugin's endpoints."""

    def __init__(
        self,
        session: aiohttp.ClientSession,
        host: str,
        port: int,
        token: str,
    ) -> None:
        self._session = session
        self._base = f"http://{host}:{port}"
        self._token = token

    async def _get_json(self, path: str) -> dict:
        try:
            async with self._session.get(f"{self._base}{path}") as resp:
                resp.raise_for_status()
                return await resp.json(content_type=None)
        except aiohttp.ClientError as err:
            raise ObsApiError(f"GET {path} failed: {err}") from err

    async def _post(self, path: str) -> None:
        headers = {"X-Auth-Token": self._token} if self._token else {}
        try:
            async with self._session.post(
                f"{self._base}{path}", headers=headers
            ) as resp:
                resp.raise_for_status()
        except aiohttp.ClientError as err:
            raise ObsApiError(f"POST {path} failed: {err}") from err

    async def get_status(self) -> dict:
        return await self._get_json("/status")

    async def get_scenes(self) -> dict:
        return await self._get_json("/scenes")

    async def get_system(self) -> dict:
        return await self._get_json("/system")

    async def start_stream(self) -> None:
        await self._post("/start")

    async def stop_stream(self) -> None:
        await self._post("/stop")

    async def start_record(self) -> None:
        await self._post("/record/start")

    async def stop_record(self) -> None:
        await self._post("/record/stop")

    async def set_scene(self, name: str) -> None:
        await self._post(f"/scene?name={quote(name)}")
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `.venv\Scripts\python -m pytest tests/ha/test_api.py -v`
Expected: 3 passed.

- [ ] **Step 5: Commit**

```powershell
git add custom_components/obs_http_control/api.py tests/ha/test_api.py
git commit -m "feat(ha): add ObsApiClient with tests"
```

---

## Task 6: Integration — coordinator (`coordinator.py`)

**Files:**
- Create: `custom_components/obs_http_control/coordinator.py`
- Test: `tests/ha/test_coordinator.py`

- [ ] **Step 1: Write the failing test**

```python
"""Tests for the data update coordinator."""
import aiohttp
import pytest
from homeassistant.helpers.aiohttp_client import async_get_clientsession
from homeassistant.helpers.update_coordinator import UpdateFailed

from custom_components.obs_http_control.api import ObsApiClient
from custom_components.obs_http_control.coordinator import (
    ObsDataUpdateCoordinator,
)


def _client(hass):
    return ObsApiClient(async_get_clientsession(hass), "h", 5002, "")


async def test_merges_three_endpoints(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/status", json={"streaming": True})
    aioclient_mock.get(
        "http://h:5002/scenes",
        json={"scenes": [{"name": "A"}], "current_scene": "A"},
    )
    aioclient_mock.get("http://h:5002/system", json={"cpu_percent": 10})

    coord = ObsDataUpdateCoordinator(hass, _client(hass), 10)
    data = await coord._async_update_data()

    assert data["status"]["streaming"] is True
    assert data["scenes"]["current_scene"] == "A"
    assert data["system"]["cpu_percent"] == 10


async def test_update_failed_on_error(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/status", exc=aiohttp.ClientError())
    aioclient_mock.get("http://h:5002/scenes", json={})
    aioclient_mock.get("http://h:5002/system", json={})

    coord = ObsDataUpdateCoordinator(hass, _client(hass), 10)
    with pytest.raises(UpdateFailed):
        await coord._async_update_data()
```

- [ ] **Step 2: Run it to verify it fails**

Run: `.venv\Scripts\python -m pytest tests/ha/test_coordinator.py -v`
Expected: FAIL (ModuleNotFoundError: coordinator).

- [ ] **Step 3: Implement `coordinator.py`**

```python
"""Polling coordinator for the OBS HTTP Control integration."""
from __future__ import annotations

import asyncio
from datetime import timedelta
import logging

from homeassistant.core import HomeAssistant
from homeassistant.helpers.update_coordinator import (
    DataUpdateCoordinator,
    UpdateFailed,
)

from .api import ObsApiClient, ObsApiError
from .const import DOMAIN

_LOGGER = logging.getLogger(__name__)


class ObsDataUpdateCoordinator(DataUpdateCoordinator[dict]):
    """Fetch /status, /scenes and /system every cycle and merge them."""

    def __init__(
        self,
        hass: HomeAssistant,
        client: ObsApiClient,
        scan_interval: int,
    ) -> None:
        super().__init__(
            hass,
            _LOGGER,
            name=DOMAIN,
            update_interval=timedelta(seconds=scan_interval),
        )
        self.client = client

    async def _async_update_data(self) -> dict:
        try:
            status, scenes, system = await asyncio.gather(
                self.client.get_status(),
                self.client.get_scenes(),
                self.client.get_system(),
            )
        except ObsApiError as err:
            raise UpdateFailed(str(err)) from err
        return {"status": status, "scenes": scenes, "system": system}
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `.venv\Scripts\python -m pytest tests/ha/test_coordinator.py -v`
Expected: 2 passed.

- [ ] **Step 5: Commit**

```powershell
git add custom_components/obs_http_control/coordinator.py tests/ha/test_coordinator.py
git commit -m "feat(ha): add coordinator with tests"
```

---

## Task 7: Integration — setup + base entity

**Files:**
- Create: `custom_components/obs_http_control/__init__.py`
- Create: `custom_components/obs_http_control/entity.py`

(No standalone test; exercised by Task 9's full-setup tests.)

- [ ] **Step 1: Implement `__init__.py`**

```python
"""The OBS HTTP Control integration."""
from __future__ import annotations

from homeassistant.config_entries import ConfigEntry
from homeassistant.const import (
    CONF_HOST,
    CONF_PORT,
    CONF_SCAN_INTERVAL,
    CONF_TOKEN,
    Platform,
)
from homeassistant.core import HomeAssistant
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from .api import ObsApiClient
from .const import DEFAULT_SCAN_INTERVAL
from .coordinator import ObsDataUpdateCoordinator

PLATFORMS = [
    Platform.SWITCH,
    Platform.SELECT,
    Platform.SENSOR,
    Platform.BINARY_SENSOR,
]

type ObsConfigEntry = ConfigEntry[ObsDataUpdateCoordinator]


async def async_setup_entry(hass: HomeAssistant, entry: ObsConfigEntry) -> bool:
    """Set up from a config entry."""
    session = async_get_clientsession(hass)
    client = ObsApiClient(
        session,
        entry.data[CONF_HOST],
        entry.data[CONF_PORT],
        entry.data.get(CONF_TOKEN, ""),
    )
    scan_interval = entry.options.get(CONF_SCAN_INTERVAL, DEFAULT_SCAN_INTERVAL)
    coordinator = ObsDataUpdateCoordinator(hass, client, scan_interval)
    await coordinator.async_config_entry_first_refresh()

    entry.runtime_data = coordinator
    await hass.config_entries.async_forward_entry_setups(entry, PLATFORMS)
    entry.async_on_unload(entry.add_update_listener(_async_update_listener))
    return True


async def async_unload_entry(hass: HomeAssistant, entry: ObsConfigEntry) -> bool:
    """Unload a config entry."""
    return await hass.config_entries.async_unload_platforms(entry, PLATFORMS)


async def _async_update_listener(
    hass: HomeAssistant, entry: ObsConfigEntry
) -> None:
    """Reload when options change."""
    await hass.config_entries.async_reload(entry.entry_id)
```

- [ ] **Step 2: Implement `entity.py`**

```python
"""Base entity for OBS HTTP Control."""
from __future__ import annotations

from homeassistant.config_entries import ConfigEntry
from homeassistant.const import CONF_HOST, CONF_PORT
from homeassistant.helpers.device_info import DeviceInfo
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from .const import DOMAIN
from .coordinator import ObsDataUpdateCoordinator


class ObsEntity(CoordinatorEntity[ObsDataUpdateCoordinator]):
    """Shared device info + naming for all OBS entities."""

    _attr_has_entity_name = True

    def __init__(
        self,
        coordinator: ObsDataUpdateCoordinator,
        entry: ConfigEntry,
        key: str,
    ) -> None:
        super().__init__(coordinator)
        host = entry.data[CONF_HOST]
        port = entry.data[CONF_PORT]
        self._attr_unique_id = f"{entry.entry_id}_{key}"
        self._attr_device_info = DeviceInfo(
            identifiers={(DOMAIN, f"{host}:{port}")},
            name=f"OBS ({host})",
            manufacturer="obs-http-control",
            configuration_url=f"http://{host}:{port}/",
        )
```

- [ ] **Step 3: Commit**

```powershell
git add custom_components/obs_http_control/__init__.py custom_components/obs_http_control/entity.py
git commit -m "feat(ha): add entry setup and base entity"
```

---

## Task 8: Integration — config flow (`config_flow.py`)

**Files:**
- Create: `custom_components/obs_http_control/config_flow.py`
- Test: `tests/ha/test_config_flow.py`

- [ ] **Step 1: Write the failing test**

```python
"""Tests for the config flow."""
import aiohttp
from homeassistant import config_entries
from homeassistant.data_entry_flow import FlowResultType

from custom_components.obs_http_control.const import DOMAIN


async def test_user_flow_success(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/status", json={"streaming": False})
    result = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": config_entries.SOURCE_USER}
    )
    assert result["type"] == FlowResultType.FORM

    result2 = await hass.config_entries.flow.async_configure(
        result["flow_id"],
        {"host": "h", "port": 5002, "token": "tok"},
    )
    assert result2["type"] == FlowResultType.CREATE_ENTRY
    assert result2["data"]["host"] == "h"
    assert result2["data"]["token"] == "tok"


async def test_user_flow_cannot_connect(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/status", exc=aiohttp.ClientError())
    result = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": config_entries.SOURCE_USER}
    )
    result2 = await hass.config_entries.flow.async_configure(
        result["flow_id"],
        {"host": "h", "port": 5002, "token": ""},
    )
    assert result2["type"] == FlowResultType.FORM
    assert result2["errors"] == {"base": "cannot_connect"}
```

- [ ] **Step 2: Run it to verify it fails**

Run: `.venv\Scripts\python -m pytest tests/ha/test_config_flow.py -v`
Expected: FAIL (config flow not found / ModuleNotFoundError).

- [ ] **Step 3: Implement `config_flow.py`**

```python
"""Config and options flow for OBS HTTP Control."""
from __future__ import annotations

from typing import Any

import voluptuous as vol

from homeassistant.config_entries import (
    ConfigEntry,
    ConfigFlow,
    ConfigFlowResult,
    OptionsFlow,
)
from homeassistant.const import (
    CONF_HOST,
    CONF_PORT,
    CONF_SCAN_INTERVAL,
    CONF_TOKEN,
)
from homeassistant.core import callback
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from .api import ObsApiClient, ObsApiError
from .const import DEFAULT_PORT, DEFAULT_SCAN_INTERVAL, DOMAIN


class ObsConfigFlow(ConfigFlow, domain=DOMAIN):
    """Handle the initial setup flow."""

    VERSION = 1

    async def async_step_user(
        self, user_input: dict[str, Any] | None = None
    ) -> ConfigFlowResult:
        errors: dict[str, str] = {}
        if user_input is not None:
            host = user_input[CONF_HOST]
            port = user_input[CONF_PORT]
            await self.async_set_unique_id(f"{host}:{port}")
            self._abort_if_unique_id_configured()

            client = ObsApiClient(
                async_get_clientsession(self.hass),
                host,
                port,
                user_input.get(CONF_TOKEN, ""),
            )
            try:
                await client.get_status()
            except ObsApiError:
                errors["base"] = "cannot_connect"
            else:
                return self.async_create_entry(
                    title=f"OBS ({host})", data=user_input
                )

        schema = vol.Schema(
            {
                vol.Required(CONF_HOST): str,
                vol.Required(CONF_PORT, default=DEFAULT_PORT): int,
                vol.Optional(CONF_TOKEN, default=""): str,
            }
        )
        return self.async_show_form(
            step_id="user", data_schema=schema, errors=errors
        )

    @staticmethod
    @callback
    def async_get_options_flow(config_entry: ConfigEntry) -> OptionsFlow:
        return ObsOptionsFlow()


class ObsOptionsFlow(OptionsFlow):
    """Handle the options (poll interval) flow."""

    async def async_step_init(
        self, user_input: dict[str, Any] | None = None
    ) -> ConfigFlowResult:
        if user_input is not None:
            return self.async_create_entry(title="", data=user_input)

        current = self.config_entry.options.get(
            CONF_SCAN_INTERVAL, DEFAULT_SCAN_INTERVAL
        )
        schema = vol.Schema(
            {vol.Optional(CONF_SCAN_INTERVAL, default=current): int}
        )
        return self.async_show_form(step_id="init", data_schema=schema)
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `.venv\Scripts\python -m pytest tests/ha/test_config_flow.py -v`
Expected: 2 passed.

- [ ] **Step 5: Commit**

```powershell
git add custom_components/obs_http_control/config_flow.py tests/ha/test_config_flow.py
git commit -m "feat(ha): add config + options flow with tests"
```

---

## Task 9: Integration — switch platform (`switch.py`)

**Files:**
- Create: `custom_components/obs_http_control/switch.py`
- Test: `tests/ha/test_switch.py`

- [ ] **Step 1: Write the failing test** (also establishes the shared full-setup helper)

```python
"""Tests for the switch platform."""
import re

from homeassistant.helpers import entity_registry as er
from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components.obs_http_control.const import DOMAIN

STATUS = {
    "streaming": False,
    "recording": False,
    "replay_buffer_active": False,
    "studio_mode": False,
    "current_scene": "A",
    "stream_duration_sec": 0,
    "record_duration_sec": 0,
}
SCENES = {"scenes": [{"name": "A"}, {"name": "B"}], "current_scene": "A"}
SYSTEM = {
    "cpu_percent": 12.0,
    "gpu_percent": 30.0,
    "ram_percent": 50,
    "ram_used_mb": 8000,
    "ram_total_mb": 16000,
    "gpu_available": True,
}


async def setup_obs(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/status", json=STATUS)
    aioclient_mock.get("http://h:5002/scenes", json=SCENES)
    aioclient_mock.get("http://h:5002/system", json=SYSTEM)
    entry = MockConfigEntry(
        domain=DOMAIN, data={"host": "h", "port": 5002, "token": "tok"}
    )
    entry.add_to_hass(hass)
    await hass.config_entries.async_setup(entry.entry_id)
    await hass.async_block_till_done()
    return entry


async def test_streaming_switch_state(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)
    entity_id = ent_reg.async_get_entity_id(
        "switch", DOMAIN, f"{entry.entry_id}_streaming"
    )
    assert hass.states.get(entity_id).state == "off"


async def test_streaming_switch_turn_on_posts_start(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    aioclient_mock.post(re.compile(r".*/start.*"))
    ent_reg = er.async_get(hass)
    entity_id = ent_reg.async_get_entity_id(
        "switch", DOMAIN, f"{entry.entry_id}_streaming"
    )
    await hass.services.async_call(
        "switch", "turn_on", {"entity_id": entity_id}, blocking=True
    )
    assert any(
        c[0] == "POST" and str(c[1]).endswith("/start")
        for c in aioclient_mock.mock_calls
    )
```

- [ ] **Step 2: Run it to verify it fails**

Run: `.venv\Scripts\python -m pytest tests/ha/test_switch.py -v`
Expected: FAIL (switch platform not found).

- [ ] **Step 3: Implement `switch.py`**

```python
"""Switch platform: streaming and recording control."""
from __future__ import annotations

from typing import Any

from homeassistant.components.switch import SwitchEntity
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import ObsConfigEntry
from .api import ObsApiError
from .entity import ObsEntity


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ObsConfigEntry,
    async_add_entities: AddEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data
    async_add_entities(
        [
            ObsStreamingSwitch(coordinator, entry),
            ObsRecordingSwitch(coordinator, entry),
        ]
    )


class ObsStreamingSwitch(ObsEntity, SwitchEntity):
    """Start/stop streaming."""

    _attr_translation_key = "streaming"

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "streaming")

    @property
    def is_on(self) -> bool:
        return bool(self.coordinator.data["status"].get("streaming"))

    async def async_turn_on(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.start_stream()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()

    async def async_turn_off(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.stop_stream()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()


class ObsRecordingSwitch(ObsEntity, SwitchEntity):
    """Start/stop recording."""

    _attr_translation_key = "recording"

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "recording")

    @property
    def is_on(self) -> bool:
        return bool(self.coordinator.data["status"].get("recording"))

    async def async_turn_on(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.start_record()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()

    async def async_turn_off(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.stop_record()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `.venv\Scripts\python -m pytest tests/ha/test_switch.py -v`
Expected: 2 passed.

- [ ] **Step 5: Commit**

```powershell
git add custom_components/obs_http_control/switch.py tests/ha/test_switch.py
git commit -m "feat(ha): add streaming/recording switches with tests"
```

---

## Task 10: Integration — select platform (`select.py`)

**Files:**
- Create: `custom_components/obs_http_control/select.py`
- Test: `tests/ha/test_select.py`

- [ ] **Step 1: Write the failing test**

```python
"""Tests for the scene select platform."""
import re

from homeassistant.helpers import entity_registry as er

from custom_components.obs_http_control.const import DOMAIN
from tests.ha.test_switch import setup_obs


async def test_scene_options_and_current(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)
    entity_id = ent_reg.async_get_entity_id(
        "select", DOMAIN, f"{entry.entry_id}_scene"
    )
    state = hass.states.get(entity_id)
    assert state.state == "A"
    assert state.attributes["options"] == ["A", "B"]


async def test_select_scene_posts_encoded(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    aioclient_mock.post(re.compile(r".*/scene.*"))
    ent_reg = er.async_get(hass)
    entity_id = ent_reg.async_get_entity_id(
        "select", DOMAIN, f"{entry.entry_id}_scene"
    )
    await hass.services.async_call(
        "select",
        "select_option",
        {"entity_id": entity_id, "option": "B"},
        blocking=True,
    )
    assert any(
        c[0] == "POST" and "name=B" in str(c[1])
        for c in aioclient_mock.mock_calls
    )
```

- [ ] **Step 2: Run it to verify it fails**

Run: `.venv\Scripts\python -m pytest tests/ha/test_select.py -v`
Expected: FAIL (select platform not found).

- [ ] **Step 3: Implement `select.py`**

```python
"""Select platform: the active OBS scene."""
from __future__ import annotations

from homeassistant.components.select import SelectEntity
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import ObsConfigEntry
from .api import ObsApiError
from .entity import ObsEntity


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ObsConfigEntry,
    async_add_entities: AddEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data
    async_add_entities([ObsSceneSelect(coordinator, entry)])


class ObsSceneSelect(ObsEntity, SelectEntity):
    """Select / switch the current scene."""

    _attr_translation_key = "scene"

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "scene")

    @property
    def options(self) -> list[str]:
        scenes = self.coordinator.data["scenes"].get("scenes", [])
        return [s["name"] for s in scenes]

    @property
    def current_option(self) -> str | None:
        return self.coordinator.data["status"].get("current_scene") or None

    async def async_select_option(self, option: str) -> None:
        try:
            await self.coordinator.client.set_scene(option)
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `.venv\Scripts\python -m pytest tests/ha/test_select.py -v`
Expected: 2 passed.

- [ ] **Step 5: Commit**

```powershell
git add custom_components/obs_http_control/select.py tests/ha/test_select.py
git commit -m "feat(ha): add scene select with tests"
```

---

## Task 11: Integration — sensor platform (`sensor.py`)

**Files:**
- Create: `custom_components/obs_http_control/sensor.py`
- Test: `tests/ha/test_sensor.py`

- [ ] **Step 1: Write the failing test**

```python
"""Tests for the sensor platform."""
from homeassistant.helpers import entity_registry as er

from custom_components.obs_http_control.const import DOMAIN
from tests.ha.test_switch import setup_obs


async def test_system_sensors(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)

    cpu_id = ent_reg.async_get_entity_id("sensor", DOMAIN, f"{entry.entry_id}_cpu")
    ram_used_id = ent_reg.async_get_entity_id(
        "sensor", DOMAIN, f"{entry.entry_id}_ram_used"
    )

    assert hass.states.get(cpu_id).state == "12.0"
    assert hass.states.get(ram_used_id).state == "8000"


async def test_duration_sensor(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)
    dur_id = ent_reg.async_get_entity_id(
        "sensor", DOMAIN, f"{entry.entry_id}_stream_duration"
    )
    assert hass.states.get(dur_id).state == "0"
```

- [ ] **Step 2: Run it to verify it fails**

Run: `.venv\Scripts\python -m pytest tests/ha/test_sensor.py -v`
Expected: FAIL (sensor platform not found).

- [ ] **Step 3: Implement `sensor.py`**

```python
"""Sensor platform: stream/record durations and whole-PC metrics."""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass

from homeassistant.components.sensor import (
    SensorDeviceClass,
    SensorEntity,
    SensorEntityDescription,
    SensorStateClass,
)
from homeassistant.const import PERCENTAGE, UnitOfInformation, UnitOfTime
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import ObsConfigEntry
from .entity import ObsEntity


@dataclass(frozen=True, kw_only=True)
class ObsSensorDescription(SensorEntityDescription):
    """Sensor description with a value extractor."""

    value_fn: Callable[[dict], float | int | None]


SENSORS: tuple[ObsSensorDescription, ...] = (
    ObsSensorDescription(
        key="stream_duration",
        translation_key="stream_duration",
        device_class=SensorDeviceClass.DURATION,
        native_unit_of_measurement=UnitOfTime.SECONDS,
        state_class=SensorStateClass.MEASUREMENT,
        value_fn=lambda d: d["status"].get("stream_duration_sec"),
    ),
    ObsSensorDescription(
        key="record_duration",
        translation_key="record_duration",
        device_class=SensorDeviceClass.DURATION,
        native_unit_of_measurement=UnitOfTime.SECONDS,
        state_class=SensorStateClass.MEASUREMENT,
        value_fn=lambda d: d["status"].get("record_duration_sec"),
    ),
    ObsSensorDescription(
        key="cpu",
        translation_key="cpu",
        native_unit_of_measurement=PERCENTAGE,
        state_class=SensorStateClass.MEASUREMENT,
        value_fn=lambda d: d["system"].get("cpu_percent"),
    ),
    ObsSensorDescription(
        key="gpu",
        translation_key="gpu",
        native_unit_of_measurement=PERCENTAGE,
        state_class=SensorStateClass.MEASUREMENT,
        value_fn=lambda d: d["system"].get("gpu_percent"),
    ),
    ObsSensorDescription(
        key="ram",
        translation_key="ram",
        native_unit_of_measurement=PERCENTAGE,
        state_class=SensorStateClass.MEASUREMENT,
        value_fn=lambda d: d["system"].get("ram_percent"),
    ),
    ObsSensorDescription(
        key="ram_used",
        translation_key="ram_used",
        device_class=SensorDeviceClass.DATA_SIZE,
        native_unit_of_measurement=UnitOfInformation.MEGABYTES,
        state_class=SensorStateClass.MEASUREMENT,
        value_fn=lambda d: d["system"].get("ram_used_mb"),
    ),
)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ObsConfigEntry,
    async_add_entities: AddEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data
    async_add_entities(ObsSensor(coordinator, entry, d) for d in SENSORS)


class ObsSensor(ObsEntity, SensorEntity):
    """A single OBS sensor."""

    entity_description: ObsSensorDescription

    def __init__(self, coordinator, entry, description) -> None:
        super().__init__(coordinator, entry, description.key)
        self.entity_description = description

    @property
    def native_value(self) -> float | int | None:
        return self.entity_description.value_fn(self.coordinator.data)
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `.venv\Scripts\python -m pytest tests/ha/test_sensor.py -v`
Expected: 2 passed.

- [ ] **Step 5: Commit**

```powershell
git add custom_components/obs_http_control/sensor.py tests/ha/test_sensor.py
git commit -m "feat(ha): add duration + system sensors with tests"
```

---

## Task 12: Integration — binary_sensor platform (`binary_sensor.py`)

**Files:**
- Create: `custom_components/obs_http_control/binary_sensor.py`
- Test: `tests/ha/test_binary_sensor.py`

- [ ] **Step 1: Write the failing test**

```python
"""Tests for the binary sensor platform."""
from homeassistant.helpers import entity_registry as er

from custom_components.obs_http_control.const import DOMAIN
from tests.ha.test_switch import setup_obs


async def test_binary_sensors(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)

    studio_id = ent_reg.async_get_entity_id(
        "binary_sensor", DOMAIN, f"{entry.entry_id}_studio_mode"
    )
    replay_id = ent_reg.async_get_entity_id(
        "binary_sensor", DOMAIN, f"{entry.entry_id}_replay_buffer"
    )

    assert hass.states.get(studio_id).state == "off"
    assert hass.states.get(replay_id).state == "off"
```

- [ ] **Step 2: Run it to verify it fails**

Run: `.venv\Scripts\python -m pytest tests/ha/test_binary_sensor.py -v`
Expected: FAIL (binary_sensor platform not found).

- [ ] **Step 3: Implement `binary_sensor.py`**

```python
"""Binary sensor platform: studio mode and replay buffer state."""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass

from homeassistant.components.binary_sensor import (
    BinarySensorEntity,
    BinarySensorEntityDescription,
)
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import ObsConfigEntry
from .entity import ObsEntity


@dataclass(frozen=True, kw_only=True)
class ObsBinaryDescription(BinarySensorEntityDescription):
    """Binary sensor description with a value extractor."""

    value_fn: Callable[[dict], bool]


BINARY_SENSORS: tuple[ObsBinaryDescription, ...] = (
    ObsBinaryDescription(
        key="studio_mode",
        translation_key="studio_mode",
        value_fn=lambda d: bool(d["status"].get("studio_mode")),
    ),
    ObsBinaryDescription(
        key="replay_buffer",
        translation_key="replay_buffer",
        value_fn=lambda d: bool(d["status"].get("replay_buffer_active")),
    ),
)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ObsConfigEntry,
    async_add_entities: AddEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data
    async_add_entities(
        ObsBinarySensor(coordinator, entry, d) for d in BINARY_SENSORS
    )


class ObsBinarySensor(ObsEntity, BinarySensorEntity):
    """A single OBS binary sensor."""

    entity_description: ObsBinaryDescription

    def __init__(self, coordinator, entry, description) -> None:
        super().__init__(coordinator, entry, description.key)
        self.entity_description = description

    @property
    def is_on(self) -> bool:
        return self.entity_description.value_fn(self.coordinator.data)
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `.venv\Scripts\python -m pytest tests/ha/test_binary_sensor.py -v`
Expected: 1 passed.

- [ ] **Step 5: Commit**

```powershell
git add custom_components/obs_http_control/binary_sensor.py tests/ha/test_binary_sensor.py
git commit -m "feat(ha): add studio/replay binary sensors with tests"
```

---

## Task 13: Integration — translations

**Files:**
- Create: `custom_components/obs_http_control/strings.json`
- Create: `custom_components/obs_http_control/translations/en.json`
- Create: `custom_components/obs_http_control/translations/it.json`

- [ ] **Step 1: Create `strings.json`** (and copy identical content to `translations/en.json`)

```json
{
  "config": {
    "step": {
      "user": {
        "title": "OBS HTTP Control",
        "data": {
          "host": "Host",
          "port": "Port",
          "token": "Token"
        }
      }
    },
    "error": {
      "cannot_connect": "Failed to connect to OBS"
    },
    "abort": {
      "already_configured": "This OBS instance is already configured"
    }
  },
  "options": {
    "step": {
      "init": {
        "data": {
          "scan_interval": "Polling interval (seconds)"
        }
      }
    }
  },
  "entity": {
    "switch": {
      "streaming": {"name": "Streaming"},
      "recording": {"name": "Recording"}
    },
    "select": {
      "scene": {"name": "Scene"}
    },
    "sensor": {
      "stream_duration": {"name": "Stream duration"},
      "record_duration": {"name": "Record duration"},
      "cpu": {"name": "CPU usage"},
      "gpu": {"name": "GPU usage"},
      "ram": {"name": "RAM usage"},
      "ram_used": {"name": "RAM used"}
    },
    "binary_sensor": {
      "studio_mode": {"name": "Studio mode"},
      "replay_buffer": {"name": "Replay buffer"}
    }
  }
}
```

- [ ] **Step 2: Create `translations/it.json`**

```json
{
  "config": {
    "step": {
      "user": {
        "title": "OBS HTTP Control",
        "data": {
          "host": "Host",
          "port": "Porta",
          "token": "Token"
        }
      }
    },
    "error": {
      "cannot_connect": "Impossibile connettersi a OBS"
    },
    "abort": {
      "already_configured": "Questa istanza OBS è già configurata"
    }
  },
  "options": {
    "step": {
      "init": {
        "data": {
          "scan_interval": "Intervallo di polling (secondi)"
        }
      }
    }
  },
  "entity": {
    "switch": {
      "streaming": {"name": "Streaming"},
      "recording": {"name": "Registrazione"}
    },
    "select": {
      "scene": {"name": "Scena"}
    },
    "sensor": {
      "stream_duration": {"name": "Durata streaming"},
      "record_duration": {"name": "Durata registrazione"},
      "cpu": {"name": "Uso CPU"},
      "gpu": {"name": "Uso GPU"},
      "ram": {"name": "Uso RAM"},
      "ram_used": {"name": "RAM usata"}
    },
    "binary_sensor": {
      "studio_mode": {"name": "Studio mode"},
      "replay_buffer": {"name": "Replay buffer"}
    }
  }
}
```

- [ ] **Step 3: Commit**

```powershell
git add custom_components/obs_http_control/strings.json custom_components/obs_http_control/translations
git commit -m "feat(ha): add en/it translations"
```

---

## Task 14: Full test suite + README

**Files:**
- Modify: `README.md` (replace the old `rest_command` HA section with a custom-integration section)

- [ ] **Step 1: Run the entire integration suite**

Run: `.venv\Scripts\python -m pytest tests/ha -v`
Expected: all tests pass (api 3, coordinator 2, config_flow 2, switch 2, select 2, sensor 2, binary_sensor 1).

- [ ] **Step 2: Update the README HA section**

Replace the existing `## Home Assistant (`rest_command`)` section (lines ~200–254) with:

```markdown
## Home Assistant (custom integration)

A native Home Assistant integration lives in `custom_components/obs_http_control/`.

**Install (HACS):** add this repo as a custom repository (type *Integration*),
install **OBS HTTP Control**, restart HA. **Manual:** copy
`custom_components/obs_http_control/` into your HA `config/custom_components/`
and restart.

**Setup:** Settings → Devices & Services → Add Integration → *OBS HTTP Control*.
Enter host (e.g. `10.0.0.40`), port (`5002`), and the token. Poll interval is
adjustable later via the integration's *Configure* (default 10 s).

**Entities** (grouped under one device): `switch` streaming/recording,
`select` scene, `binary_sensor` studio mode / replay buffer, and `sensor`s for
stream/record duration plus whole-PC CPU/GPU/RAM (via the plugin's `/system`
endpoint).

> The legacy `rest_command` recipe still works for token-in-path automations,
> but the integration above is the recommended path.
```

- [ ] **Step 3: Commit**

```powershell
git add README.md
git commit -m "docs: document the Home Assistant custom integration"
```

---

## Self-Review (completed during planning)

**Spec coverage:** `/system` endpoint → Tasks 1–3. All entities in the spec table → Tasks 9–12. Config flow + options + 10 s default → Task 8. Coordinator concurrent fetch + `UpdateFailed` → Task 6. Token header on commands + `HomeAssistantError` on failure → Tasks 5, 9, 10. HACS + same-repo layout → Tasks 4, 14. Translations en/it → Task 13. Watchdog explicitly out of scope (not implemented) — matches spec.

**Type consistency:** Coordinator data shape `{"status","scenes","system"}` is consumed identically across switch/select/sensor/binary_sensor. `ObsApiClient` method names (`start_stream`/`stop_stream`/`start_record`/`stop_record`/`set_scene`/`get_status`/`get_scenes`/`get_system`) match their call sites. `ObsEntity.__init__(coordinator, entry, key)` signature matches every subclass call.

**Placeholders:** none — every step has concrete code/commands.

"""Tests for the data update coordinator."""
import aiohttp
import pytest
from homeassistant.helpers.aiohttp_client import async_get_clientsession
from homeassistant.helpers.update_coordinator import UpdateFailed

from custom_components.obs_web_remote.api import ObsApiClient
from custom_components.obs_web_remote.coordinator import (
    ObsDataUpdateCoordinator,
    plugin_version_ok,
)


def _client(hass):
    return ObsApiClient(async_get_clientsession(hass), "h", 5002, "")


async def test_merges_three_endpoints(hass, aioclient_mock):
    aioclient_mock.get(
        "http://h:5002/status", json={"streaming": True, "version": "0.11.0"}
    )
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


async def test_update_failed_when_status_down(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/status", exc=aiohttp.ClientError())
    aioclient_mock.get("http://h:5002/scenes", json={})
    aioclient_mock.get("http://h:5002/system", json={})

    coord = ObsDataUpdateCoordinator(hass, _client(hass), 10)
    with pytest.raises(UpdateFailed):
        await coord._async_update_data()


async def test_system_failure_is_tolerated(hass, aioclient_mock):
    # An old plugin without /system must NOT take every entity unavailable.
    aioclient_mock.get(
        "http://h:5002/status", json={"streaming": False, "version": "0.11.0"}
    )
    aioclient_mock.get("http://h:5002/scenes", json={"scenes": []})
    aioclient_mock.get("http://h:5002/system", exc=aiohttp.ClientError())

    coord = ObsDataUpdateCoordinator(hass, _client(hass), 10)
    data = await coord._async_update_data()

    assert data["status"]["streaming"] is False
    assert data["system"] == {}


def test_plugin_version_ok():
    assert plugin_version_ok("0.11.0") is True
    assert plugin_version_ok("0.12.3") is True
    assert plugin_version_ok("0.10.0") is False
    assert plugin_version_ok("0.1.0") is False
    assert plugin_version_ok(None) is False
    assert plugin_version_ok("garbage") is False

"""Tests for ObsApiClient."""
import re

import aiohttp
import pytest
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from custom_components.obs_web_remote.api import ObsApiClient, ObsApiError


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


async def test_replay_endpoints(hass, aioclient_mock):
    aioclient_mock.post(re.compile(r".*/replay/.*"))
    client = ObsApiClient(async_get_clientsession(hass), "h", 5002, "tok")
    await client.start_replay()
    await client.stop_replay()
    await client.save_replay()
    paths = [str(c[1]) for c in aioclient_mock.mock_calls]
    assert any(p.endswith("/replay/start") for p in paths)
    assert any(p.endswith("/replay/stop") for p in paths)
    assert any(p.endswith("/replay/save") for p in paths)


async def test_check_auth_true(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/auth/check", json={"ok": True})
    client = ObsApiClient(async_get_clientsession(hass), "h", 5002, "tok")
    assert await client.check_auth() is True


async def test_check_auth_false_on_403(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/auth/check", status=403)
    client = ObsApiClient(async_get_clientsession(hass), "h", 5002, "bad")
    assert await client.check_auth() is False


async def test_check_auth_raises_on_network(hass, aioclient_mock):
    aioclient_mock.get("http://h:5002/auth/check", exc=aiohttp.ClientError())
    client = ObsApiClient(async_get_clientsession(hass), "h", 5002, "tok")
    with pytest.raises(ObsApiError):
        await client.check_auth()

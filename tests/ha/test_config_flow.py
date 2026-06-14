"""Tests for the config flow."""
import aiohttp
from homeassistant import config_entries
from homeassistant.data_entry_flow import FlowResultType
from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components.obs_web_remote.const import DOMAIN


async def test_user_flow_success(hass, aioclient_mock):
    aioclient_mock.get(
        "http://h:5002/status", json={"streaming": False, "version": "0.11.0"}
    )
    aioclient_mock.get("http://h:5002/auth/check", json={"ok": True})
    result = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": config_entries.SOURCE_USER}
    )
    assert result["type"] == FlowResultType.FORM

    result2 = await hass.config_entries.flow.async_configure(
        result["flow_id"],
        {"host": "h", "port": 5002, "token": "tok"},
    )
    assert result2["type"] == FlowResultType.CREATE_ENTRY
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


async def test_user_flow_plugin_outdated(hass, aioclient_mock):
    aioclient_mock.get(
        "http://h:5002/status", json={"streaming": False, "version": "0.1.0"}
    )
    result = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": config_entries.SOURCE_USER}
    )
    result2 = await hass.config_entries.flow.async_configure(
        result["flow_id"],
        {"host": "h", "port": 5002, "token": "tok"},
    )
    assert result2["type"] == FlowResultType.FORM
    assert result2["errors"] == {"base": "plugin_outdated"}


async def test_user_flow_invalid_auth(hass, aioclient_mock):
    # Reachable + version OK, but the token is rejected by /auth/check.
    aioclient_mock.get(
        "http://h:5002/status", json={"streaming": False, "version": "0.11.0"}
    )
    aioclient_mock.get("http://h:5002/auth/check", status=403)
    result = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": config_entries.SOURCE_USER}
    )
    result2 = await hass.config_entries.flow.async_configure(
        result["flow_id"],
        {"host": "h", "port": 5002, "token": "wrong"},
    )
    assert result2["type"] == FlowResultType.FORM
    assert result2["errors"] == {"base": "invalid_auth"}


async def test_reconfigure_updates_token(hass, aioclient_mock):
    entry = MockConfigEntry(
        domain=DOMAIN,
        unique_id="h:5002",
        data={"host": "h", "port": 5002, "token": "old"},
    )
    entry.add_to_hass(hass)

    aioclient_mock.get(
        "http://h:5002/status", json={"streaming": False, "version": "0.11.0"}
    )
    aioclient_mock.get("http://h:5002/scenes", json={"scenes": []})
    aioclient_mock.get("http://h:5002/system", json={})
    aioclient_mock.get("http://h:5002/auth/check", json={"ok": True})

    result = await hass.config_entries.flow.async_init(
        DOMAIN,
        context={
            "source": config_entries.SOURCE_RECONFIGURE,
            "entry_id": entry.entry_id,
        },
    )
    assert result["type"] == FlowResultType.FORM
    assert result["step_id"] == "reconfigure"

    result2 = await hass.config_entries.flow.async_configure(
        result["flow_id"], {"token": "new"}
    )
    await hass.async_block_till_done()
    assert result2["type"] == FlowResultType.ABORT
    assert result2["reason"] == "reconfigure_successful"
    assert entry.data["token"] == "new"

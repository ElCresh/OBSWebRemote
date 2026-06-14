"""Tests for the config flow."""
import aiohttp
from homeassistant import config_entries
from homeassistant.data_entry_flow import FlowResultType

from custom_components.obs_web_remote.const import DOMAIN


async def test_user_flow_success(hass, aioclient_mock):
    aioclient_mock.get(
        "http://h:5002/status", json={"streaming": False, "version": "0.10.0"}
    )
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


async def test_user_flow_plugin_outdated(hass, aioclient_mock):
    # Reachable, but the plugin reports a version older than MIN_PLUGIN_VERSION.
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

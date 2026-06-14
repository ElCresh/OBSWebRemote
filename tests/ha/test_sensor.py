"""Tests for the sensor platform."""
from homeassistant.helpers import entity_registry as er

from custom_components.obs_web_remote.const import DOMAIN
from tests.ha.test_switch import setup_obs


async def test_system_sensors(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)

    cpu_id = ent_reg.async_get_entity_id("sensor", DOMAIN, f"{entry.entry_id}_cpu")
    ram_used_id = ent_reg.async_get_entity_id(
        "sensor", DOMAIN, f"{entry.entry_id}_ram_used"
    )

    # Compare numerically: display precision may format as "12.0"/"12.00".
    assert float(hass.states.get(cpu_id).state) == 12.0
    assert float(hass.states.get(ram_used_id).state) == 8000


async def test_duration_sensor(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)
    dur_id = ent_reg.async_get_entity_id(
        "sensor", DOMAIN, f"{entry.entry_id}_stream_duration"
    )
    assert hass.states.get(dur_id).state == "0"


async def test_plugin_version_sensor(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)
    pv_id = ent_reg.async_get_entity_id(
        "sensor", DOMAIN, f"{entry.entry_id}_plugin_version"
    )
    assert hass.states.get(pv_id).state == "0.11.0"

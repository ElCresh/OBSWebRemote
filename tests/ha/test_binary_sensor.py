"""Tests for the binary sensor platform."""
from homeassistant.helpers import entity_registry as er

from custom_components.obs_web_remote.const import DOMAIN
from tests.ha.test_switch import setup_obs


async def test_studio_mode_binary_sensor(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    ent_reg = er.async_get(hass)

    studio_id = ent_reg.async_get_entity_id(
        "binary_sensor", DOMAIN, f"{entry.entry_id}_studio_mode"
    )
    assert hass.states.get(studio_id).state == "off"

    # Replay buffer is now a switch, not a binary_sensor.
    assert (
        ent_reg.async_get_entity_id(
            "binary_sensor", DOMAIN, f"{entry.entry_id}_replay_buffer"
        )
        is None
    )

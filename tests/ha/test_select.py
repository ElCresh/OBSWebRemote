"""Tests for the scene select platform."""
import re

from homeassistant.helpers import entity_registry as er

from custom_components.obs_web_remote.const import DOMAIN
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

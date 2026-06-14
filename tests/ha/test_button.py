"""Tests for the button platform."""
import re

from homeassistant.helpers import entity_registry as er

from custom_components.obs_web_remote.const import DOMAIN
from tests.ha.test_switch import setup_obs


async def test_replay_save_button_posts_replay_save(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    aioclient_mock.post(re.compile(r".*/replay/save.*"))
    ent_reg = er.async_get(hass)
    entity_id = ent_reg.async_get_entity_id(
        "button", DOMAIN, f"{entry.entry_id}_replay_save"
    )
    assert entity_id is not None
    await hass.services.async_call(
        "button", "press", {"entity_id": entity_id}, blocking=True
    )
    assert any(
        c[0] == "POST" and str(c[1]).endswith("/replay/save")
        for c in aioclient_mock.mock_calls
    )

"""Tests for the switch platform."""
import re

from homeassistant.helpers import entity_registry as er
from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components.obs_web_remote.const import DOMAIN

STATUS = {
    "streaming": False,
    "recording": False,
    "replay_buffer_active": False,
    "studio_mode": False,
    "current_scene": "A",
    "stream_duration_sec": 0,
    "record_duration_sec": 0,
    "version": "0.11.0",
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


async def test_replay_switch_turn_on_posts_replay_start(hass, aioclient_mock):
    entry = await setup_obs(hass, aioclient_mock)
    aioclient_mock.post(re.compile(r".*/replay/start.*"))
    ent_reg = er.async_get(hass)
    entity_id = ent_reg.async_get_entity_id(
        "switch", DOMAIN, f"{entry.entry_id}_replay_buffer"
    )
    assert hass.states.get(entity_id).state == "off"
    await hass.services.async_call(
        "switch", "turn_on", {"entity_id": entity_id}, blocking=True
    )
    assert any(
        c[0] == "POST" and str(c[1]).endswith("/replay/start")
        for c in aioclient_mock.mock_calls
    )

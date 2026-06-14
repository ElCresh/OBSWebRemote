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

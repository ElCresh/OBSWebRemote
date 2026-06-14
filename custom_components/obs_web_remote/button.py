"""Button platform: save the replay buffer clip."""
from __future__ import annotations

from homeassistant.components.button import ButtonEntity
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
    async_add_entities([ObsReplaySaveButton(coordinator, entry)])


class ObsReplaySaveButton(ObsEntity, ButtonEntity):
    """Save the current replay buffer to a file."""

    _attr_translation_key = "replay_save"

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "replay_save")

    async def async_press(self) -> None:
        try:
            await self.coordinator.client.save_replay()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err

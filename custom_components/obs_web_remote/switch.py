"""Switch platform: streaming and recording control."""
from __future__ import annotations

from typing import Any

from homeassistant.components.switch import SwitchEntity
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
    async_add_entities(
        [
            ObsStreamingSwitch(coordinator, entry),
            ObsRecordingSwitch(coordinator, entry),
            ObsReplaySwitch(coordinator, entry),
        ]
    )


class ObsStreamingSwitch(ObsEntity, SwitchEntity):
    """Start/stop streaming."""

    _attr_translation_key = "streaming"

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "streaming")

    @property
    def is_on(self) -> bool:
        return bool(self.coordinator.data["status"].get("streaming"))

    async def async_turn_on(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.start_stream()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()

    async def async_turn_off(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.stop_stream()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()


class ObsRecordingSwitch(ObsEntity, SwitchEntity):
    """Start/stop recording."""

    _attr_translation_key = "recording"

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "recording")

    @property
    def is_on(self) -> bool:
        return bool(self.coordinator.data["status"].get("recording"))

    async def async_turn_on(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.start_record()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()

    async def async_turn_off(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.stop_record()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()


class ObsReplaySwitch(ObsEntity, SwitchEntity):
    """Start/stop the replay buffer."""

    _attr_translation_key = "replay_buffer"

    def __init__(self, coordinator, entry) -> None:
        super().__init__(coordinator, entry, "replay_buffer")

    @property
    def is_on(self) -> bool:
        return bool(self.coordinator.data["status"].get("replay_buffer_active"))

    async def async_turn_on(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.start_replay()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()

    async def async_turn_off(self, **kwargs: Any) -> None:
        try:
            await self.coordinator.client.stop_replay()
        except ObsApiError as err:
            raise HomeAssistantError(str(err)) from err
        await self.coordinator.async_request_refresh()

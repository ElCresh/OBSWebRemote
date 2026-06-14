"""Binary sensor platform: studio mode and replay buffer state."""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass

from homeassistant.components.binary_sensor import (
    BinarySensorEntity,
    BinarySensorEntityDescription,
)
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import ObsConfigEntry
from .entity import ObsEntity


@dataclass(frozen=True, kw_only=True)
class ObsBinaryDescription(BinarySensorEntityDescription):
    """Binary sensor description with a value extractor."""

    value_fn: Callable[[dict], bool]


BINARY_SENSORS: tuple[ObsBinaryDescription, ...] = (
    ObsBinaryDescription(
        key="studio_mode",
        translation_key="studio_mode",
        value_fn=lambda d: bool(d["status"].get("studio_mode")),
    ),
)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ObsConfigEntry,
    async_add_entities: AddEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data
    async_add_entities(
        ObsBinarySensor(coordinator, entry, d) for d in BINARY_SENSORS
    )


class ObsBinarySensor(ObsEntity, BinarySensorEntity):
    """A single OBS binary sensor."""

    entity_description: ObsBinaryDescription

    def __init__(self, coordinator, entry, description) -> None:
        super().__init__(coordinator, entry, description.key)
        self.entity_description = description

    @property
    def is_on(self) -> bool:
        return self.entity_description.value_fn(self.coordinator.data)

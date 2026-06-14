"""Sensor platform: stream/record durations and whole-PC metrics."""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass

from homeassistant.components.sensor import (
    SensorDeviceClass,
    SensorEntity,
    SensorEntityDescription,
    SensorStateClass,
)
from homeassistant.const import (
    PERCENTAGE,
    EntityCategory,
    UnitOfInformation,
    UnitOfTime,
)
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from . import ObsConfigEntry
from .entity import ObsEntity


@dataclass(frozen=True, kw_only=True)
class ObsSensorDescription(SensorEntityDescription):
    """Sensor description with a value extractor."""

    value_fn: Callable[[dict], float | int | str | None]


SENSORS: tuple[ObsSensorDescription, ...] = (
    ObsSensorDescription(
        key="stream_duration",
        translation_key="stream_duration",
        device_class=SensorDeviceClass.DURATION,
        native_unit_of_measurement=UnitOfTime.SECONDS,
        state_class=SensorStateClass.MEASUREMENT,
        value_fn=lambda d: d["status"].get("stream_duration_sec"),
    ),
    ObsSensorDescription(
        key="record_duration",
        translation_key="record_duration",
        device_class=SensorDeviceClass.DURATION,
        native_unit_of_measurement=UnitOfTime.SECONDS,
        state_class=SensorStateClass.MEASUREMENT,
        value_fn=lambda d: d["status"].get("record_duration_sec"),
    ),
    ObsSensorDescription(
        key="cpu",
        translation_key="cpu",
        native_unit_of_measurement=PERCENTAGE,
        state_class=SensorStateClass.MEASUREMENT,
        suggested_display_precision=2,
        value_fn=lambda d: d["system"].get("cpu_percent"),
    ),
    ObsSensorDescription(
        key="gpu",
        translation_key="gpu",
        native_unit_of_measurement=PERCENTAGE,
        state_class=SensorStateClass.MEASUREMENT,
        suggested_display_precision=2,
        value_fn=lambda d: d["system"].get("gpu_percent"),
    ),
    ObsSensorDescription(
        key="ram",
        translation_key="ram",
        native_unit_of_measurement=PERCENTAGE,
        state_class=SensorStateClass.MEASUREMENT,
        suggested_display_precision=2,
        value_fn=lambda d: d["system"].get("ram_percent"),
    ),
    ObsSensorDescription(
        key="ram_used",
        translation_key="ram_used",
        device_class=SensorDeviceClass.DATA_SIZE,
        native_unit_of_measurement=UnitOfInformation.MEGABYTES,
        state_class=SensorStateClass.MEASUREMENT,
        suggested_display_precision=0,
        value_fn=lambda d: d["system"].get("ram_used_mb"),
    ),
    ObsSensorDescription(
        key="plugin_version",
        translation_key="plugin_version",
        entity_category=EntityCategory.DIAGNOSTIC,
        value_fn=lambda d: d["status"].get("version"),
    ),
)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ObsConfigEntry,
    async_add_entities: AddEntitiesCallback,
) -> None:
    coordinator = entry.runtime_data
    async_add_entities(ObsSensor(coordinator, entry, d) for d in SENSORS)


class ObsSensor(ObsEntity, SensorEntity):
    """A single OBS sensor."""

    entity_description: ObsSensorDescription

    def __init__(self, coordinator, entry, description) -> None:
        super().__init__(coordinator, entry, description.key)
        self.entity_description = description

    @property
    def native_value(self) -> float | int | None:
        return self.entity_description.value_fn(self.coordinator.data)

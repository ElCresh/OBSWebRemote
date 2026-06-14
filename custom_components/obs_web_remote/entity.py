"""Base entity for OBS WebRemote."""
from __future__ import annotations

from homeassistant.config_entries import ConfigEntry
from homeassistant.const import CONF_HOST, CONF_PORT
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from .const import DOMAIN
from .coordinator import ObsDataUpdateCoordinator


class ObsEntity(CoordinatorEntity[ObsDataUpdateCoordinator]):
    """Shared device info + naming for all OBS entities."""

    _attr_has_entity_name = True

    def __init__(
        self,
        coordinator: ObsDataUpdateCoordinator,
        entry: ConfigEntry,
        key: str,
    ) -> None:
        super().__init__(coordinator)
        host = entry.data[CONF_HOST]
        port = entry.data[CONF_PORT]
        self._attr_unique_id = f"{entry.entry_id}_{key}"
        version = None
        if coordinator.data:
            version = coordinator.data.get("status", {}).get("version")
        self._attr_device_info = DeviceInfo(
            identifiers={(DOMAIN, f"{host}:{port}")},
            name=f"OBS WebRemote ({host})",
            manufacturer="OBS WebRemote",
            sw_version=version,
            configuration_url=f"http://{host}:{port}/",
        )

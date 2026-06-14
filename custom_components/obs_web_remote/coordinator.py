"""Polling coordinator for the OBS WebRemote integration."""
from __future__ import annotations

import asyncio
from datetime import timedelta
import logging

from awesomeversion import AwesomeVersion, AwesomeVersionException

from homeassistant.core import HomeAssistant
from homeassistant.helpers import issue_registry as ir
from homeassistant.helpers.update_coordinator import (
    DataUpdateCoordinator,
    UpdateFailed,
)

from .api import ObsApiClient, ObsApiError
from .const import DOMAIN, MIN_PLUGIN_VERSION

_LOGGER = logging.getLogger(__name__)

OUTDATED_ISSUE_ID = "plugin_outdated"


def plugin_version_ok(version: str | None) -> bool:
    """Return True if the reported plugin version meets MIN_PLUGIN_VERSION."""
    if not version:
        return False
    try:
        return AwesomeVersion(version) >= AwesomeVersion(MIN_PLUGIN_VERSION)
    except AwesomeVersionException:
        return False


class ObsDataUpdateCoordinator(DataUpdateCoordinator[dict]):
    """Fetch /status, /scenes and (best-effort) /system every cycle."""

    def __init__(
        self,
        hass: HomeAssistant,
        client: ObsApiClient,
        scan_interval: int,
    ) -> None:
        super().__init__(
            hass,
            _LOGGER,
            name=DOMAIN,
            update_interval=timedelta(seconds=scan_interval),
        )
        self.client = client

    async def _async_update_data(self) -> dict:
        # /status and /scenes are required.
        try:
            status, scenes = await asyncio.gather(
                self.client.get_status(),
                self.client.get_scenes(),
            )
        except ObsApiError as err:
            raise UpdateFailed(str(err)) from err

        # /system is best-effort: an old plugin without it must not take every
        # entity unavailable — only the system sensors degrade to unknown.
        try:
            system = await self.client.get_system()
        except ObsApiError:
            system = {}

        self._review_plugin_version(status.get("version"))
        return {"status": status, "scenes": scenes, "system": system}

    def _review_plugin_version(self, version: str | None) -> None:
        """Raise/clear a repair issue based on the reported plugin version."""
        if plugin_version_ok(version):
            ir.async_delete_issue(self.hass, DOMAIN, OUTDATED_ISSUE_ID)
            return
        _LOGGER.warning(
            "OBS WebRemote plugin version %s is older than required %s; "
            "update the OBS plugin",
            version,
            MIN_PLUGIN_VERSION,
        )
        ir.async_create_issue(
            self.hass,
            DOMAIN,
            OUTDATED_ISSUE_ID,
            is_fixable=False,
            severity=ir.IssueSeverity.WARNING,
            translation_key="plugin_outdated",
            translation_placeholders={
                "version": version or "unknown",
                "min_version": MIN_PLUGIN_VERSION,
            },
        )

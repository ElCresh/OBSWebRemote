"""Config and options flow for OBS WebRemote."""
from __future__ import annotations

from typing import Any

import voluptuous as vol

from homeassistant.config_entries import (
    ConfigEntry,
    ConfigFlow,
    ConfigFlowResult,
    OptionsFlow,
)
from homeassistant.const import (
    CONF_HOST,
    CONF_PORT,
    CONF_SCAN_INTERVAL,
    CONF_TOKEN,
)
from homeassistant.core import callback
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from .api import ObsApiClient, ObsApiError
from .const import DEFAULT_PORT, DEFAULT_SCAN_INTERVAL, DOMAIN
from .coordinator import plugin_version_ok


class ObsConfigFlow(ConfigFlow, domain=DOMAIN):
    """Handle the initial setup flow."""

    VERSION = 1

    async def _validate(self, host, port, token) -> str | None:
        """Return an error key, or None if host/port/token are all valid."""
        client = ObsApiClient(
            async_get_clientsession(self.hass), host, port, token
        )
        try:
            status = await client.get_status()
        except ObsApiError:
            return "cannot_connect"
        if not plugin_version_ok(status.get("version")):
            return "plugin_outdated"
        try:
            if not await client.check_auth():
                return "invalid_auth"
        except ObsApiError:
            return "cannot_connect"
        return None

    async def async_step_user(
        self, user_input: dict[str, Any] | None = None
    ) -> ConfigFlowResult:
        errors: dict[str, str] = {}
        if user_input is not None:
            host = user_input[CONF_HOST]
            port = user_input[CONF_PORT]
            await self.async_set_unique_id(f"{host}:{port}")
            self._abort_if_unique_id_configured()

            error = await self._validate(host, port, user_input.get(CONF_TOKEN, ""))
            if error:
                errors["base"] = error
            else:
                return self.async_create_entry(
                    title=f"OBS WebRemote ({host})", data=user_input
                )

        schema = vol.Schema(
            {
                vol.Required(CONF_HOST): str,
                vol.Required(CONF_PORT, default=DEFAULT_PORT): int,
                vol.Optional(CONF_TOKEN, default=""): str,
            }
        )
        return self.async_show_form(
            step_id="user", data_schema=schema, errors=errors
        )

    async def async_step_reconfigure(
        self, user_input: dict[str, Any] | None = None
    ) -> ConfigFlowResult:
        entry = self._get_reconfigure_entry()
        errors: dict[str, str] = {}
        if user_input is not None:
            error = await self._validate(
                entry.data[CONF_HOST],
                entry.data[CONF_PORT],
                user_input[CONF_TOKEN],
            )
            if error:
                errors["base"] = error
            else:
                return self.async_update_reload_and_abort(
                    entry, data_updates={CONF_TOKEN: user_input[CONF_TOKEN]}
                )

        schema = vol.Schema(
            {vol.Required(CONF_TOKEN, default=entry.data.get(CONF_TOKEN, "")): str}
        )
        return self.async_show_form(
            step_id="reconfigure", data_schema=schema, errors=errors
        )

    @staticmethod
    @callback
    def async_get_options_flow(config_entry: ConfigEntry) -> OptionsFlow:
        return ObsOptionsFlow()


class ObsOptionsFlow(OptionsFlow):
    """Handle the options (poll interval) flow."""

    async def async_step_init(
        self, user_input: dict[str, Any] | None = None
    ) -> ConfigFlowResult:
        if user_input is not None:
            return self.async_create_entry(title="", data=user_input)

        current = self.config_entry.options.get(
            CONF_SCAN_INTERVAL, DEFAULT_SCAN_INTERVAL
        )
        schema = vol.Schema(
            {vol.Optional(CONF_SCAN_INTERVAL, default=current): int}
        )
        return self.async_show_form(step_id="init", data_schema=schema)

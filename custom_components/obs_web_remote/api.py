"""Thin async client over the obs-http-control HTTP endpoints."""
from __future__ import annotations

from urllib.parse import quote

import aiohttp


class ObsApiError(Exception):
    """Raised when the plugin is unreachable or returns an error status."""


class ObsApiClient:
    """Async wrapper over the plugin's endpoints."""

    def __init__(
        self,
        session: aiohttp.ClientSession,
        host: str,
        port: int,
        token: str,
    ) -> None:
        self._session = session
        self._base = f"http://{host}:{port}"
        self._token = token

    async def _get_json(self, path: str) -> dict:
        try:
            async with self._session.get(f"{self._base}{path}") as resp:
                resp.raise_for_status()
                return await resp.json(content_type=None)
        except aiohttp.ClientError as err:
            raise ObsApiError(f"GET {path} failed: {err}") from err

    async def _post(self, path: str) -> None:
        headers = {"X-Auth-Token": self._token} if self._token else {}
        try:
            async with self._session.post(
                f"{self._base}{path}", headers=headers
            ) as resp:
                resp.raise_for_status()
        except aiohttp.ClientError as err:
            raise ObsApiError(f"POST {path} failed: {err}") from err

    async def get_status(self) -> dict:
        return await self._get_json("/status")

    async def get_scenes(self) -> dict:
        return await self._get_json("/scenes")

    async def get_system(self) -> dict:
        return await self._get_json("/system")

    async def check_auth(self) -> bool:
        """True if the token is accepted, False on 401/403, ObsApiError on network."""
        headers = {"X-Auth-Token": self._token} if self._token else {}
        try:
            async with self._session.get(
                f"{self._base}/auth/check", headers=headers
            ) as resp:
                if resp.status in (401, 403):
                    return False
                resp.raise_for_status()
                return True
        except aiohttp.ClientResponseError as err:
            if err.status in (401, 403):
                return False
            raise ObsApiError(f"auth check failed: {err}") from err
        except aiohttp.ClientError as err:
            raise ObsApiError(f"auth check failed: {err}") from err

    async def start_stream(self) -> None:
        await self._post("/start")

    async def stop_stream(self) -> None:
        await self._post("/stop")

    async def start_record(self) -> None:
        await self._post("/record/start")

    async def stop_record(self) -> None:
        await self._post("/record/stop")

    async def start_replay(self) -> None:
        await self._post("/replay/start")

    async def stop_replay(self) -> None:
        await self._post("/replay/stop")

    async def save_replay(self) -> None:
        await self._post("/replay/save")

    async def set_scene(self, name: str) -> None:
        await self._post(f"/scene?name={quote(name)}")

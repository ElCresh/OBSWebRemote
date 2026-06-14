"""Shared test fixtures."""
import pytest

pytest_plugins = "pytest_homeassistant_custom_component"

# Pre-start pycares' global channel-shutdown daemon thread before any test
# snapshots running threads. aiodns (pulled in by HA's async_get_clientsession)
# starts this daemon lazily on first use; without pre-starting it, whichever
# test runs first trips HA's strict verify_cleanup check, which flags this
# benign global daemon as a "lingering thread".
try:
    import pycares

    pycares._shutdown_manager.start()
except Exception:  # pragma: no cover - defensive: pycares internals may change
    pass


@pytest.fixture(autouse=True)
def auto_enable_custom_integrations(enable_custom_integrations):
    """Load custom_components/ during tests."""
    yield

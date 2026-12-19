"""Imports every asset module so the registry is fully populated."""
import assets_home, assets_kb, assets_office, assets_shop, assets_ind, assets_ctrl, assets_generic  # noqa: F401
import registry

ASSETS, ORDER = registry.ASSETS, registry.ORDER

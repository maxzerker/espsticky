"""Automation controls for paired Sticky displays."""

from homeassistant.components.button import ButtonEntity
from homeassistant.core import callback
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.dispatcher import async_dispatcher_connect

from . import DEVICE_PAIRED, TELEMETRY_UPDATED, sticky_device_details


async def async_setup_entry(hass, entry, async_add_entities):
    bridge = entry.runtime_data

    @callback
    def async_add_sticky(device_id):
        async_add_entities([StickyBeepButton(bridge, device_id)])

    entry.async_on_unload(
        async_dispatcher_connect(hass, DEVICE_PAIRED.format(entry_id=entry.entry_id), async_add_sticky)
    )
    for device_id in bridge.devices:
        async_add_sticky(device_id)


class StickyBeepButton(ButtonEntity):
    """Play a short beep at the display's next sync."""

    _attr_has_entity_name = True
    _attr_translation_key = "beep"
    _attr_icon = "mdi:volume-high"

    def __init__(self, bridge, device_id):
        self._bridge = bridge
        self._device_id = device_id
        self._attr_unique_id = f"{device_id}_beep"
        self._attr_device_info = DeviceInfo(**sticky_device_details(device_id))

    @property
    def available(self):
        return self._device_id in self._bridge.command_devices

    async def async_added_to_hass(self):
        await super().async_added_to_hass()
        signal = TELEMETRY_UPDATED.format(entry_id=self._bridge.entry.entry_id, device_id=self._device_id)
        self.async_on_remove(async_dispatcher_connect(self.hass, signal, self.async_write_ha_state))

    async def async_press(self):
        self._bridge.async_queue_beep(self._device_id)

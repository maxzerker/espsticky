"""Diagnostics reported by paired Sticky displays."""

from homeassistant.components.sensor import (
    RestoreSensor,
    SensorDeviceClass,
    SensorEntityDescription,
    SensorStateClass,
)
from homeassistant.const import PERCENTAGE, SIGNAL_STRENGTH_DECIBELS_MILLIWATT, EntityCategory
from homeassistant.core import callback
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.dispatcher import async_dispatcher_connect

from . import DEVICE_PAIRED, TELEMETRY_UPDATED, sticky_device_details

SENSORS = (
    SensorEntityDescription(
        key="battery_level",
        translation_key="battery_level",
        device_class=SensorDeviceClass.BATTERY,
        native_unit_of_measurement=PERCENTAGE,
        state_class=SensorStateClass.MEASUREMENT,
    ),
    SensorEntityDescription(
        key="wifi_rssi",
        translation_key="wifi_rssi",
        device_class=SensorDeviceClass.SIGNAL_STRENGTH,
        native_unit_of_measurement=SIGNAL_STRENGTH_DECIBELS_MILLIWATT,
        state_class=SensorStateClass.MEASUREMENT,
        entity_category=EntityCategory.DIAGNOSTIC,
    ),
    SensorEntityDescription(
        key="wifi_ssid",
        translation_key="wifi_ssid",
        icon="mdi:wifi",
        entity_category=EntityCategory.DIAGNOSTIC,
    ),
    SensorEntityDescription(
        key="ip_address",
        translation_key="ip_address",
        icon="mdi:ip-network",
        entity_category=EntityCategory.DIAGNOSTIC,
    ),
    SensorEntityDescription(
        key="last_contact",
        translation_key="last_contact",
        device_class=SensorDeviceClass.TIMESTAMP,
        entity_category=EntityCategory.DIAGNOSTIC,
    ),
)


async def async_setup_entry(hass, entry, async_add_entities):
    bridge = entry.runtime_data

    @callback
    def async_add_sticky(device_id):
        async_add_entities(StickyTelemetrySensor(bridge, device_id, description) for description in SENSORS)

    entry.async_on_unload(
        async_dispatcher_connect(hass, DEVICE_PAIRED.format(entry_id=entry.entry_id), async_add_sticky)
    )
    for device_id in bridge.devices:
        async_add_sticky(device_id)


class StickyTelemetrySensor(RestoreSensor):
    """Expose the most recent reading when the display sleeps or HA restarts."""

    _attr_has_entity_name = True
    _attr_should_poll = False

    def __init__(self, bridge, device_id, description):
        self.entity_description = description
        self._attr_unique_id = f"{device_id}_{description.key}"
        self._attr_device_info = DeviceInfo(**sticky_device_details(device_id))
        self._bridge = bridge
        self._device_id = device_id
        self._restored_value = None

    @property
    def native_value(self):
        latest = self._bridge.telemetry.get(self._device_id, {})
        return latest.get(self.entity_description.key, self._restored_value)

    async def async_added_to_hass(self):
        await super().async_added_to_hass()
        if (last_data := await self.async_get_last_sensor_data()) is not None:
            self._restored_value = last_data.native_value
        signal = TELEMETRY_UPDATED.format(entry_id=self._bridge.entry.entry_id, device_id=self._device_id)
        self.async_on_remove(async_dispatcher_connect(self.hass, signal, self.async_write_ha_state))

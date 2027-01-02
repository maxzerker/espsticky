"""Cache today's forecast high and low from the mapped weather entity."""

import asyncio
from contextlib import suppress
from time import monotonic

from homeassistant.const import UnitOfTemperature
from homeassistant.core import callback
from homeassistant.exceptions import HomeAssistantError
from homeassistant.util import dt as dt_util
from homeassistant.util.unit_conversion import TemperatureConverter


def daily_range(forecasts, day, unit):
    """Return today's high and low in Celsius tenths, when both are available."""
    if unit not in UnitOfTemperature or not isinstance(forecasts, list):
        return None
    for forecast in forecasts:
        timestamp = forecast.get("datetime") if isinstance(forecast, dict) else None
        start = dt_util.parse_datetime(timestamp) if isinstance(timestamp, str) else None
        if start is None or dt_util.as_local(start).date() != day:
            continue
        try:
            high = TemperatureConverter.convert(float(forecast["temperature"]), unit, UnitOfTemperature.CELSIUS)
            low = TemperatureConverter.convert(float(forecast["templow"]), unit, UnitOfTemperature.CELSIUS)
        except (KeyError, TypeError, ValueError):
            continue
        if -100 <= low <= high <= 100:
            return round(high * 10), round(low * 10)
    return None


class WeatherRange:
    """Share one background forecast request between paired displays."""

    def __init__(self):
        self._task = None
        self._requested = None
        self._next_refresh = 0
        self._source = None
        self._range = None

    @callback
    def async_read(self, hass, entity_id):
        state = hass.states.get(entity_id)
        if state is None or not hass.services.has_service("weather", "get_forecasts"):
            return None
        unit = state.attributes.get("temperature_unit") or hass.config.units.temperature_unit
        source = (entity_id, dt_util.now().date(), unit)
        now = monotonic()
        if ((self._task is None or self._task.done())
                and (self._requested != source or now >= self._next_refresh)):
            self._requested = source
            self._next_refresh = now + 30 * 60
            self._task = hass.async_create_background_task(self._refresh(hass, source), "ESPSticky weather range")
        return self._range if self._source == source else None

    async def _refresh(self, hass, source):
        entity_id, day, unit = source
        try:
            async with asyncio.timeout(10):
                response = await hass.services.async_call(
                    "weather", "get_forecasts", {"type": "daily"},
                    target={"entity_id": entity_id}, blocking=True, return_response=True,
                )
        except (HomeAssistantError, TimeoutError):
            return
        forecast = (response or {}).get(entity_id) or {}
        self._range = daily_range(forecast.get("forecast"), day, unit)
        self._source = source

    async def async_close(self):
        if self._task is not None and not self._task.done():
            self._task.cancel()
            with suppress(asyncio.CancelledError):
                await self._task

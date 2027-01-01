"""Time-weighted 15-minute power bars for the Sticky's Solar page."""

import asyncio
from contextlib import suppress
from dataclasses import dataclass
from datetime import timedelta
from itertools import chain
from logging import getLogger
from math import ceil

from homeassistant.core import callback
from homeassistant.util import dt as dt_util

from .snapshot import POWER, active_mapping, power_series, state_quantity

_LOGGER = getLogger(__name__)
BIN_SECONDS = 15 * 60
SERIES_COUNT = 3
SOURCE_KEYS = ("solar_power", "total_load_power", "main_load_power", "backup_load_power",
               "ev_power", "grid_export_power", "grid_power")
DAILY_KEYS = ("solar_today_energy", "load_today_energy", "export_today_energy")


@dataclass(frozen=True)
class Day:
    key: int
    start: float
    slots: int
    ticks: tuple[int, ...]


def local_day(now):
    midnight = now.replace(hour=0, minute=0, second=0, microsecond=0, fold=0)
    start = midnight.timestamp()
    duration = (midnight + timedelta(days=1)).timestamp() - start
    return Day(int(midnight.strftime("%Y%m%d")), start, ceil(duration / BIN_SECONDS), tuple(
        round((midnight.replace(hour=hour).timestamp() - start) / BIN_SECONDS) for hour in (6, 12, 18)
    ))


def aggregate(start, stop, recorded, latest, mapping):
    """Integrate the piecewise-constant series over each interval before rounding."""
    duration = max(0, stop - start)
    slots = ceil(duration / BIN_SECONDS)
    energy = [[0.0] * SERIES_COUNT for _ in range(slots)]
    coverage = [[0.0] * SERIES_COUNT for _ in range(slots)]
    events = []
    for entity_id, states in recorded.items():
        if not states:
            continue
        current = latest.get(entity_id)
        if current and current.last_updated > states[-1].last_updated:
            states = (*states, current)
        for state in states:
            stamp = max(start, state.last_updated.timestamp())
            if stamp <= stop:
                events.append((stamp, entity_id, state_quantity(state, POWER)))
    events.sort(key=lambda event: event[0])
    readings = {}

    def watts(key):
        value = readings.get(mapping.get(key))
        return value if value is None or key == "grid_power" or value >= 0 else None

    cursor = start
    power = (None,) * SERIES_COUNT
    for stamp, entity_id, reading in chain(events, ((stop, None, None),)):
        while cursor < stamp:
            slot = int((cursor - start) / BIN_SECONDS)
            until = min(stamp, start + (slot + 1) * BIN_SECONDS)
            elapsed = until - cursor
            for metric, value in enumerate(power):
                if value is not None:
                    energy[slot][metric] += value * elapsed
                    coverage[slot][metric] += elapsed
            cursor = until
        readings[entity_id] = reading
        power = power_series(watts, mapping.get("grid_positive_import", False))

    return [tuple(
        value if abs(covered - min(BIN_SECONDS, duration - slot * BIN_SECONDS)) < 0.001 else None
        for value, covered in zip(row, coverage[slot], strict=True)
    ) for slot, row in enumerate(energy)]


def read_buckets(hass, mapping, latest, start, stop):
    from homeassistant.components.recorder.history import get_significant_states

    recorded = get_significant_states(
        hass, dt_util.utc_from_timestamp(start), dt_util.utc_from_timestamp(stop),
        entity_ids=list(latest), significant_changes_only=False,
    )
    return aggregate(start, stop, recorded, latest, mapping)


def encode_history(day, buckets, stop, estimate):
    """Use compact newline-delimited arrays and keep missing readings distinct from zero."""
    rows = [f"solar\t{day.key}\t{day.slots}\t" + "\t".join(map(str, day.ticks))]
    totals = []
    series = []
    for metric in range(SERIES_COUNT):
        values = [bucket[metric] for bucket in buckets]
        total = sum(values) / 360_000 if estimate[metric] and values and None not in values else None
        totals.append(str(round(total)) if total is not None else "-")
        bars = [
            str(round(value / min(BIN_SECONDS, stop - day.start - index * BIN_SECONDS))) if value is not None else "-"
            for index, value in enumerate(values)
        ]
        bars.extend(["-"] * (day.slots - len(bars)))
        series.append(",".join(bars))
    return "\n".join([*rows, ",".join(totals), *series]) + "\n"


class SolarHistory:
    """Keep one shared cache of today's power history for all paired displays."""

    def __init__(self):
        self._task = None
        self._source = None
        self._minute = None
        self._buckets = []
        self._wire = ""

    @callback
    def async_prepare(self, hass, mapping, *, requested=False):
        mapping = active_mapping(mapping)
        now = dt_util.now()
        day = local_day(now)
        minute = int(now.timestamp() // 60)
        source = (day, tuple(mapping.get(key) for key in SOURCE_KEYS), mapping.get("grid_positive_import", False),
                  tuple(not mapping.get(key) for key in DAILY_KEYS))
        has_power_source = any(mapping.get(key) for key in SOURCE_KEYS if key != "ev_power")
        if ((requested or has_power_source) and (self._task is None or self._task.done())
                and (self._source != source or self._minute != minute)):
            self._task = hass.async_create_background_task(
                self._refresh(hass, day, now.timestamp(), minute, source, mapping), "ESPSticky Solar history"
            )
        return day, source

    async def async_read(self, hass, mapping):
        day, source = self.async_prepare(hass, mapping, requested=True)
        if self._source != source and self._task is not None and not self._task.done():
            # Only wait for a cold cache. An existing chart can be returned during an incremental refresh.
            with suppress(TimeoutError):
                await asyncio.wait_for(asyncio.shield(self._task), 0.65)
        return self._wire if self._source == source else f"solar\t{day.key}\t0\n"

    async def _refresh(self, hass, day, stop, minute, source, mapping):
        cached = self._buckets if self._source == source else []
        # Re-read the previous bucket as well, so delayed Recorder writes can still land in it.
        first = max(0, min(len(cached) - 2, int((stop - day.start) / BIN_SECONDS)))
        latest = {entity_id: hass.states.get(entity_id) for entity_id in source[1] if entity_id}
        buckets = []
        if latest and "recorder" in hass.config.components:
            from homeassistant.components.recorder import get_instance
            from sqlalchemy.exc import SQLAlchemyError

            try:
                recent = await get_instance(hass).async_add_executor_job(
                    read_buckets, hass, mapping, latest, day.start + first * BIN_SECONDS, stop
                )
            except (RuntimeError, SQLAlchemyError):
                _LOGGER.debug("Could not read Solar history from Recorder", exc_info=True)
                return
            buckets = cached[:first] + recent
        self._wire = encode_history(day, buckets, stop, source[3])
        self._source = source
        self._minute = minute
        self._buckets = buckets

    async def async_close(self):
        if self._task is not None and not self._task.done():
            self._task.cancel()
            with suppress(asyncio.CancelledError):
                await self._task

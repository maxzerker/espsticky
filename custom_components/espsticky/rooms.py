"""Room tiles and the explicit set of Home Assistant actions exposed to a Sticky."""

from hashlib import sha256
from math import isfinite
import re
from unicodedata import normalize

from homeassistant.helpers import area_registry, device_registry, entity_registry

from .snapshot import format_wire_number

SENSOR_DOMAINS = ("sensor", "binary_sensor")
SWITCH_DOMAINS = ("switch", "light", "input_boolean")
BUTTON_DOMAINS = ("button", "input_button")
CONTROL_DOMAINS = SWITCH_DOMAINS + BUTTON_DOMAINS
MAX_ROOMS = 8
MAX_TILES = 48
DECIMAL_STATE = re.compile(
    r"[+-]?(?:[0-9]+\.[0-9]*|\.[0-9]+)(?:[eE][+-]?[0-9]+)?"
    r"|[+-]?[0-9]+[eE][+-]?[0-9]+"
)
BINARY_LABELS = {
    "door": ("Closed", "Open"),
    "garage_door": ("Closed", "Open"),
    "opening": ("Closed", "Open"),
    "window": ("Closed", "Open"),
    "motion": ("Clear", "Detected"),
    "occupancy": ("Clear", "Occupied"),
    "presence": ("Away", "Home"),
    "moisture": ("Dry", "Wet"),
}


def configured_rooms(entry):
    return entry.options.get("rooms", {})


def tile_id(entity_or_area):
    return sha256(entity_or_area.encode()).hexdigest()[:16]


def display_text(value, limit, fallback="--"):
    text = normalize("NFKD", str(value))
    text = "".join(char for char in text if " " <= char <= "~").strip()
    return text[:limit] or fallback


def registered_entity_label(entry):
    """Read the entity's own label when Home Assistant has one."""
    if entry is not None:
        return entry.name or (entry.original_name if entry.has_entity_name else None)
    return None


def tile_label(entry, device, fallback):
    if label := registered_entity_label(entry):
        return label
    if device is not None:
        for device_name in (device.name_by_user, device.name):
            if device_name and fallback.startswith(f"{device_name} "):
                return fallback[len(device_name):].lstrip(" -:") or fallback
    return fallback


def encode_rooms(hass, rooms):
    areas = area_registry.async_get(hass)
    entities = entity_registry.async_get(hass)
    devices = device_registry.async_get(hass)
    rows = []
    for area_id, config in rooms.items():
        area = areas.async_get_area(area_id)
        if area is None:
            continue
        tiles = []
        for entity_id in config["sensors"] + config["controls"]:
            state = hass.states.get(entity_id)
            entry = entities.async_get(entity_id)
            device = devices.async_get(entry.device_id) if entry and entry.device_id else None
            domain, _, object_id = entity_id.partition(".")
            fallback = state.name if state else object_id.replace("_", " ")
            name = display_text(tile_label(entry, device, fallback), 24)
            value = state.state if state else "unavailable"
            if domain in CONTROL_DOMAINS:
                identifier = tile_id(entity_id)
                if domain in BUTTON_DOMAINS:
                    kind, value = "b", "Press" if value != "unavailable" else "Unavailable"
                else:
                    kind, value = "s", {"on": "On", "off": "Off"}.get(value, "Unavailable")
            else:
                kind, identifier = "r", ""
                if value in ("unknown", "unavailable"):
                    value = "--"
                elif domain == "binary_sensor" and value in ("on", "off"):
                    labels = BINARY_LABELS.get(state.attributes.get("device_class"), ("Off", "On"))
                    value = labels[value == "on"]
                else:
                    if domain == "sensor" and DECIMAL_STATE.fullmatch(value) and isfinite(number := float(value)):
                        value = format_wire_number(number)
                    if unit := state.attributes.get("unit_of_measurement"):
                        value = f"{value} {unit}"
            tiles.append(f"{kind}\t{identifier}\t{name}\t{display_text(value, 22)}\n")
        rows.append(f"{tile_id(area_id)}\t{display_text(area.name, 24, 'Room')}\t{len(tiles)}\n" + "".join(tiles))
    return f"rooms\t{len(rows)}\n" + "".join(rows)


def find_control(hass, rooms, identifier):
    registry = area_registry.async_get(hass)
    matches = {
        entity_id for area_id, room in rooms.items() if registry.async_get_area(area_id) is not None
        for entity_id in room["controls"] if tile_id(entity_id) == identifier
    }
    return next(iter(matches)) if len(matches) == 1 else None

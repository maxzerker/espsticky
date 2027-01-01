"""Room tiles and the explicit set of Home Assistant actions exposed to a Sticky."""

from hashlib import sha256
from unicodedata import normalize

from homeassistant.helpers import area_registry

SENSOR_DOMAINS = ("sensor", "binary_sensor")
SWITCH_DOMAINS = ("switch", "light", "input_boolean")
BUTTON_DOMAINS = ("button", "input_button")
CONTROL_DOMAINS = SWITCH_DOMAINS + BUTTON_DOMAINS
MAX_ROOMS = 8
MAX_TILES = 48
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


def encode_rooms(hass, rooms):
    registry = area_registry.async_get(hass)
    rows = []
    for area_id, config in rooms.items():
        area = registry.async_get_area(area_id)
        if area is None:
            continue
        tiles = []
        for entity_id in config["sensors"] + config["controls"]:
            state = hass.states.get(entity_id)
            domain = entity_id.partition(".")[0]
            name = display_text(state.name if state else entity_id.split(".", 1)[1].replace("_", " "), 24)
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
                elif unit := state.attributes.get("unit_of_measurement"):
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

"""Pair Sticky displays and map their readings in Home Assistant."""

from time import monotonic

import probatio
import voluptuous as vol
from homeassistant import config_entries, data_entry_flow
from homeassistant.core import callback
from homeassistant.data_entry_flow import section
from homeassistant.helpers import area_registry, device_registry, entity_registry, selector

from . import DOMAIN, current_mapping
from .rooms import CONTROL_DOMAINS, MAX_ROOMS, MAX_TILES, SENSOR_DOMAINS, configured_rooms, registered_entity_label
from .snapshot import (
    BATTERY_GRID_DETECTION,
    BATTERY_MANUAL_FIELDS,
    BATTERY_POWER_SOURCE,
    ENTITY_DOMAINS,
    ENTITY_UNITS,
    GRID_DETECTION_FIELDS,
    GRID_MINIMUMS,
    GRID_POWER_SOURCE,
    LEGACY_BATTERY_LIMIT_FIELDS,
    MAPPING_CATEGORIES,
    POWER_SOURCE_FIELDS,
    battery_capacity_kwh,
    manual_battery_limit_pct,
    snapshot,
)

UNMAPPED = "unmapped"
SEPARATE_POWER_LABELS = {
    GRID_POWER_SOURCE: "Separate import and export sensors",
    BATTERY_POWER_SOURCE: "Separate charge and discharge sensors",
}


def recent_reading(state):
    if state is None:
        return "unavailable"
    if state.state in ("unknown", "unavailable"):
        return state.state
    unit = state.attributes.get("unit_of_measurement") or ""
    return f"{state.state[:60]} {unit}".strip()


def entity_option(hass, entity_id):
    state = hass.states.get(entity_id)
    name = state.name if state else entity_id
    return {"value": entity_id, "label": f"{name} · {recent_reading(state)} ({entity_id})"}


def mapping_option(hass, entity_id):
    state = hass.states.get(entity_id)
    registry_entry = entity_registry.async_get(hass).async_get(entity_id)
    friendly_name = state.name if state else entity_id
    name = registered_entity_label(registry_entry) or friendly_name
    area_name = None
    device_name = None
    if registry_entry:
        area_id = entity_registry.async_get_effective_area_id(hass, registry_entry)
        if area_id and (area := area_registry.async_get(hass).async_get_area(area_id)):
            area_name = area.name
        if registry_entry.device_id and (device := device_registry.async_get(hass).async_get(registry_entry.device_id)):
            device_name = device.name_by_user or device.name
    details = " › ".join(filter(None, (area_name, device_name)))
    reading = recent_reading(state)
    return {
        "id": entity_id,
        "entity_id": entity_id,
        "primary": name,
        "secondary": f"{reading} · {details}" if details else reading,
        "hide_clear": True,
        # HA indexes these labels for native entity picker search, including extra options.
        "search_labels": {
            "entityName": name,
            "friendlyName": friendly_name,
            "entityId": entity_id,
            "areaName": area_name,
            "deviceName": device_name,
        },
    }


class ReadingPicker(selector.EntitySelector):
    """Use HA's native picker with a recent reading in each entity row."""

    def __init__(self, options):
        super().__init__()
        unmapped_label = "Leave unmapped"
        self._options = [{
            "id": UNMAPPED,
            "primary": unmapped_label,
            "icon": "mdi:close-circle-outline",
            "hide_clear": True,
            "search_labels": {"entityName": unmapped_label},
        }, *options]
        self._choices = {option["id"] for option in self._options}

    def serialize(self):
        # Supply the annotated rows through the frontend's extra options, without adding duplicate stock rows.
        return {"selector": {"entity": {"include_entities": [UNMAPPED], "extra_options": self._options}}}

    def __call__(self, value):
        if not isinstance(value, str) or value not in self._choices:
            raise probatio.Invalid("Choose an entity from the results")
        return value


def power_source_field(source_key, current, visible):
    source = current.get(source_key)
    if source is None:
        (signed_power, _), separate_fields = POWER_SOURCE_FIELDS[source_key]
        source = "signed"
        if any(current.get(key) for key in separate_fields):
            source = "combined" if current.get(signed_power) else "separate"
    options = [
        {"value": "signed", "label": "One signed power sensor"},
        {"value": "separate", "label": SEPARATE_POWER_LABELS[source_key]},
    ]
    if source == "combined":
        options.append({"value": "combined", "label": "Keep existing combined mapping"})
    return (data_entry_flow.Optional(source_key, default=source, visible=visible), selector.SelectSelector(
        selector.SelectSelectorConfig(mode=selector.SelectSelectorMode.LIST, options=options)
    ))


def mapping_schema(hass, current):
    option_groups = {}
    conditions = {key: [{"field": f"{category}_enabled", "value": True}]
                  for category, keys in MAPPING_CATEGORIES.items() for key in keys}
    fields = {}
    for source_key, (signed_fields, separate_fields) in POWER_SOURCE_FIELDS.items():
        fields[source_key] = power_source_field(source_key, current, conditions[source_key])
        for mode, keys in (("signed", signed_fields), ("separate", separate_fields)):
            for key in keys:
                conditions[key].append({"field": source_key, "operator": "in", "value": [mode, "combined"]})
    fields[BATTERY_GRID_DETECTION] = (
        data_entry_flow.Optional(BATTERY_GRID_DETECTION, default=current.get(BATTERY_GRID_DETECTION, "binary"),
                                 visible=conditions[BATTERY_GRID_DETECTION]),
        selector.SelectSelector(selector.SelectSelectorConfig(mode=selector.SelectSelectorMode.LIST, options=[
            {"value": "binary", "label": "Grid-status binary sensor"},
            {"value": "measurements", "label": "Grid voltage or frequency"},
            {"value": "alarm", "label": "Inverter alarm state"},
        ])),
    )
    for source, keys in GRID_DETECTION_FIELDS.items():
        for key in keys:
            conditions[key].append({"field": BATTERY_GRID_DETECTION, "value": source})
    for key, domains in ENTITY_DOMAINS.items():
        units = ENTITY_UNITS.get(key)
        group = (tuple(domains), tuple(units or ()))
        if group not in option_groups:
            options = []
            for state in hass.states.async_all(domains):
                unit = state.attributes.get("unit_of_measurement") or ""
                if units and unit not in units:
                    continue
                options.append(mapping_option(hass, state.entity_id))
            option_groups[group] = sorted(options, key=lambda option: option["primary"].casefold())
        options = option_groups[group]
        selected = current.get(key)
        if selected and not any(option["id"] == selected for option in options):
            options = [mapping_option(hass, selected), *options]
        fields[key] = (
            data_entry_flow.Optional(key, visible=conditions[key],
                                     description={"suggested_value": selected} if selected else {}),
            ReadingPicker(options),
        )
    for key in ("grid_positive_import", "battery_positive_discharge", "battery_grid_outage_on"):
        fields[key] = (data_entry_flow.Optional(key, default=current.get(key, False), visible=conditions[key]),
                       selector.BooleanSelector())
    capacity = battery_capacity_kwh(hass.states, current)
    threshold_fields = {key: (unit, maximum) for key, (_, _, unit, maximum) in GRID_MINIMUMS.items()}
    for key, (unit, maximum) in (BATTERY_MANUAL_FIELDS | threshold_fields).items():
        selected = current.get(key)
        if selected is None and key in LEGACY_BATTERY_LIMIT_FIELDS:
            percent = manual_battery_limit_pct(current, key, capacity)
            if percent is not None:
                selected = round(percent, 2)
        fields[key] = (
            data_entry_flow.Optional(key, visible=conditions[key],
                                     description={"suggested_value": selected} if selected is not None else {}),
            selector.NumberSelector(selector.NumberSelectorConfig(
                min=0, max=maximum, step=0.01, mode=selector.NumberSelectorMode.BOX, unit_of_measurement=unit,
            )),
        )
    alarm_states = current.get("battery_grid_alarm_states")
    fields["battery_grid_alarm_states"] = (
        data_entry_flow.Optional("battery_grid_alarm_states", visible=conditions["battery_grid_alarm_states"],
                                 description={"suggested_value": alarm_states} if alarm_states else {}),
        selector.TextSelector(),
    )
    categories = {}
    for category, keys in MAPPING_CATEGORIES.items():
        enabled = f"{category}_enabled"
        category_fields = {probatio.Optional(enabled, default=current.get(enabled, True)): selector.BooleanSelector()}
        category_fields.update(fields[key] for key in keys)
        categories[probatio.Optional(category)] = section(probatio.Schema(category_fields), {"collapsed": True})
    return probatio.Schema(categories)


def update_mapping(current, changes, states):
    mapping = dict(current)
    battery = changes.get("battery", {})
    if battery.get("battery_enabled"):
        # The form omits cleared visible inputs. Keep settings for the inactive detection modes.
        clearable = tuple(BATTERY_MANUAL_FIELDS)
        detection = battery.get(BATTERY_GRID_DETECTION, current.get(BATTERY_GRID_DETECTION, "binary"))
        if detection == "measurements":
            clearable += tuple(GRID_MINIMUMS)
        elif detection == "alarm":
            clearable += ("battery_grid_alarm_states",)
        for key in clearable:
            if key not in battery:
                mapping.pop(key, None)
        capacity = battery_capacity_kwh(states, current)
        for key, legacy in LEGACY_BATTERY_LIMIT_FIELDS.items():
            if legacy in mapping and (key in battery or manual_battery_limit_pct(current, key, capacity) is not None):
                mapping.pop(legacy)
    for values in changes.values():
        for key, value in values.items():
            if value in (None, "", UNMAPPED):
                mapping.pop(key, None)
            else:
                mapping[key] = value
    return mapping


def preview(hass, mapping):
    values = snapshot(hass.states, mapping)
    readings = (("Solar", "solar_w", " W"), ("Total load", "total_load_w", " W"),
                ("Grid export", "grid_export_w", " W"), ("Battery", "battery_soc_pct", "%"),
                ("Weather", "weather_condition", ""), ("EV", "ev_power_w", " W"))
    return "\n".join(
        f"- {title}: {values[key]}{unit}" if values[key] is not None else f"- {title}: unavailable"
        for title, key, unit in readings
    )


class ConfigFlow(config_entries.ConfigFlow, domain=DOMAIN):
    VERSION = 1

    async def async_step_user(self, user_input=None):
        await self.async_set_unique_id(DOMAIN)
        self._abort_if_unique_id_configured()
        if user_input is not None:
            self._mapping = update_mapping({}, user_input, self.hass.states)
            return await self.async_step_review()
        return self.async_show_form(step_id="user", data_schema=mapping_schema(self.hass, {}), last_step=False)

    async def async_step_review(self, user_input=None):
        if user_input is not None:
            self._abort_if_unique_id_configured()
            return self.async_create_entry(title="ESPSticky", data={"mapping": self._mapping})
        return self.async_show_form(step_id="review", data_schema=vol.Schema({}),
                                    description_placeholders={"preview": preview(self.hass, self._mapping)})

    @staticmethod
    @callback
    def async_get_options_flow(config_entry):
        return OptionsFlow()


class OptionsFlow(config_entries.OptionsFlow):
    _pairing = None

    async def async_step_init(self, user_input=None):
        menu = ["rooms", "mapping", "preview", "pair"]
        if self.config_entry.runtime_data.devices:
            menu.append("revoke")
        return self.async_show_menu(step_id="init", menu_options=menu)

    async def async_step_mapping(self, user_input=None):
        current = current_mapping(self.config_entry)
        if user_input is not None:
            mapping = update_mapping(current, user_input, self.hass.states)
            return self.async_create_entry(data={**self.config_entry.options, "mapping": mapping})
        return self.async_show_form(step_id="mapping", data_schema=mapping_schema(self.hass, current))

    async def async_step_rooms(self, user_input=None):
        rooms = configured_rooms(self.config_entry)
        menu = ["add_room"] if len(rooms) < MAX_ROOMS else []
        if rooms:
            menu.extend(("edit_room", "remove_room"))
        return self.async_show_menu(step_id="rooms", menu_options=menu)

    def _area_name(self, area_id):
        area = area_registry.async_get(self.hass).async_get_area(area_id)
        return area.name if area is not None else area_id

    async def async_step_add_room(self, user_input=None):
        rooms = configured_rooms(self.config_entry)
        errors = {}
        if user_input is not None:
            area_id = user_input["area"]
            if area_id in rooms or len(rooms) >= MAX_ROOMS:
                errors["area"] = "room_already_added" if area_id in rooms else "room_limit"
            elif area_registry.async_get(self.hass).async_get_area(area_id) is None:
                errors["area"] = "unknown_area"
            else:
                self._room = area_id
                self._include_other_areas = user_input.get("include_other_areas", False)
                return await self.async_step_room_entities()
        return self.async_show_form(step_id="add_room", errors=errors, data_schema=vol.Schema({
            vol.Required("area"): selector.AreaSelector(),
            vol.Optional("include_other_areas", default=False): selector.BooleanSelector(),
        }))

    def _room_picker(self):
        return vol.Schema({vol.Required("area"): vol.In({
            area_id: self._area_name(area_id) for area_id in configured_rooms(self.config_entry)
        })})

    async def async_step_edit_room(self, user_input=None):
        if user_input is not None:
            self._room = user_input["area"]
            self._include_other_areas = user_input.get("include_other_areas", False)
            return await self.async_step_room_entities()
        return self.async_show_form(step_id="edit_room", data_schema=self._room_picker().extend({
            vol.Optional("include_other_areas", default=False): selector.BooleanSelector(),
        }))

    async def async_step_remove_room(self, user_input=None):
        if user_input is not None:
            rooms = dict(configured_rooms(self.config_entry))
            rooms.pop(user_input["area"], None)
            return self.async_create_entry(data={**self.config_entry.options, "rooms": rooms})
        return self.async_show_form(step_id="remove_room", data_schema=self._room_picker())

    async def async_step_room_entities(self, user_input=None):
        rooms = dict(configured_rooms(self.config_entry))
        current = rooms.get(self._room, {})
        errors = {}
        if user_input is not None:
            room = {key: list(dict.fromkeys(user_input.get(key, []))) for key in ("sensors", "controls")}
            for key, domains in (("sensors", SENSOR_DOMAINS), ("controls", CONTROL_DOMAINS)):
                if any(entity.partition(".")[0] not in domains for entity in room[key]):
                    errors[key] = "invalid_entity_type"
            rooms[self._room] = room
            count = sum(len(items) for room in rooms.values() for items in room.values())
            if len(rooms) > MAX_ROOMS or count > MAX_TILES:
                errors["base"] = "tile_limit"
            if not errors:
                return self.async_create_entry(data={**self.config_entry.options, "rooms": rooms})
            current = room
        registry = entity_registry.async_get(self.hass)
        fields = {}
        for key, domains in (("sensors", SENSOR_DOMAINS), ("controls", CONTROL_DOMAINS)):
            selected = current.get(key, [])
            states = self.hass.states.async_all(domains)
            in_room = {
                state.entity_id for state in states if (entry := registry.async_get(state.entity_id))
                and entity_registry.async_get_effective_area_id(self.hass, entry) == self._room
            }
            choices = in_room.union(selected)
            if self._include_other_areas:
                choices.update(state.entity_id for state in states)
            options = sorted((entity_option(self.hass, entity_id) for entity_id in choices),
                             key=lambda option: (option["value"] not in in_room, option["label"].casefold()))
            if options:
                fields[vol.Optional(key, description={"suggested_value": selected})] = selector.SelectSelector(
                    selector.SelectSelectorConfig(mode=selector.SelectSelectorMode.DROPDOWN, multiple=True, options=options)
                )
        return self.async_show_form(step_id="room_entities", errors=errors, data_schema=vol.Schema(fields),
                                    description_placeholders={"room": self._area_name(self._room)})

    async def async_step_preview(self, user_input=None):
        if user_input is not None:
            return await self.async_step_init()
        return self.async_show_form(step_id="preview", data_schema=vol.Schema({}),
                                    description_placeholders={"preview": preview(self.hass, current_mapping(self.config_entry))})

    async def async_step_pair(self, user_input=None):
        bridge = self.config_entry.runtime_data
        if bridge.discovery is None:
            return self.async_abort(reason="local_http_unavailable")
        errors = {}
        if user_input is not None and self._pairing and self._pairing is bridge.pairing and self._pairing.device_id:
            return self.async_create_entry(data=dict(self.config_entry.options))
        if self._pairing is None or self._pairing is not bridge.pairing or self._pairing.attempts <= 0 or monotonic() >= self._pairing.deadline:
            self._pairing = await bridge.start_pairing()
            if user_input is not None:
                errors["base"] = "new_code"
        elif user_input is not None:
            errors["base"] = "pairing_pending"
        return self.async_show_form(step_id="pair", data_schema=vol.Schema({}), errors=errors,
                                    description_placeholders={"code": self._pairing.code})

    async def async_step_revoke(self, user_input=None):
        bridge = self.config_entry.runtime_data
        if user_input is not None:
            await bridge.revoke(self.hass, user_input["device"])
            return self.async_create_entry(data=dict(self.config_entry.options))
        devices = {device_id: f"Sticky {device_id[-6:].upper()}" for device_id in bridge.devices}
        return self.async_show_form(step_id="revoke", data_schema=vol.Schema({vol.Required("device"): vol.In(devices)}))

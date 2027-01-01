"""Pair Sticky displays and map their readings in Home Assistant."""

from time import monotonic

import voluptuous as vol
from homeassistant import config_entries
from homeassistant.core import callback
from homeassistant.helpers import area_registry, selector

from . import DOMAIN, current_mapping
from .rooms import CONTROL_DOMAINS, MAX_ROOMS, MAX_TILES, SENSOR_DOMAINS, configured_rooms
from .snapshot import ENTITY_DOMAINS, ENTITY_UNITS, snapshot


def mapping_schema(hass, current):
    fields = {}
    option_groups = {}
    for key, domains in ENTITY_DOMAINS.items():
        units = ENTITY_UNITS.get(key)
        group = (tuple(domains), tuple(units or ()))
        if group not in option_groups:
            options = []
            for state in hass.states.async_all(domains):
                unit = state.attributes.get("unit_of_measurement") or ""
                if units and unit not in units:
                    continue
                value = f"{state.state[:60]} {unit}".strip() if state.state not in ("unknown", "unavailable") else state.state
                options.append({"value": state.entity_id, "label": f"{state.name} · {value} ({state.entity_id})"})
            option_groups[group] = sorted(options, key=lambda option: option["label"].casefold())
        options = option_groups[group]
        selected = current.get(key)
        if selected and not any(option["value"] == selected for option in options):
            old_state = hass.states.get(selected)
            label = f"{old_state.name} · {old_state.state} ({selected})" if old_state else f"{selected} · unavailable"
            options = [{"value": selected, "label": label}, *options]
        fields[vol.Optional(key, description={"suggested_value": selected} if selected else {})] = selector.SelectSelector(
            selector.SelectSelectorConfig(mode=selector.SelectSelectorMode.DROPDOWN,
                                          options=[{"value": "", "label": "Leave unmapped"}, *options])
        )
    for key in ("grid_positive_import", "battery_positive_discharge"):
        fields[vol.Optional(key, default=current.get(key, False))] = selector.BooleanSelector()
    return vol.Schema(fields)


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
            self._mapping = user_input
            return await self.async_step_review()
        return self.async_show_form(step_id="user", data_schema=mapping_schema(self.hass, {}))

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
        if user_input is not None:
            return self.async_create_entry(data={**self.config_entry.options, "mapping": user_input})
        return self.async_show_form(step_id="mapping", data_schema=mapping_schema(self.hass, current_mapping(self.config_entry)))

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
                return await self.async_step_room_entities()
        return self.async_show_form(step_id="add_room", errors=errors, data_schema=vol.Schema({
            vol.Required("area"): selector.AreaSelector(),
        }))

    def _room_picker(self):
        return vol.Schema({vol.Required("area"): vol.In({
            area_id: self._area_name(area_id) for area_id in configured_rooms(self.config_entry)
        })})

    async def async_step_edit_room(self, user_input=None):
        if user_input is not None:
            self._room = user_input["area"]
            return await self.async_step_room_entities()
        return self.async_show_form(step_id="edit_room", data_schema=self._room_picker())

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
        fields = {
            vol.Optional(key, description={"suggested_value": current.get(key, [])}):
                selector.EntitySelector(selector.EntitySelectorConfig(domain=list(domains), multiple=True))
            for key, domains in (("sensors", SENSOR_DOMAINS), ("controls", CONTROL_DOMAINS))
        }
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

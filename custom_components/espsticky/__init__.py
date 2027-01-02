"""Local Home Assistant dashboard bridge for ESPSticky."""

import asyncio
from collections import deque
from dataclasses import dataclass
import hashlib
from ipaddress import AddressValueError, IPv4Address
import json
import re
import secrets
from time import monotonic

from aiohttp import web
from homeassistant.components import webhook
from homeassistant.config_entries import ConfigEntry
from homeassistant.const import Platform
from homeassistant.core import HomeAssistant, callback
from homeassistant.exceptions import ConfigEntryNotReady, HomeAssistantError
from homeassistant.helpers import device_registry
from homeassistant.helpers.dispatcher import async_dispatcher_send
from homeassistant.helpers.storage import Store
from homeassistant.util import dt as dt_util

from .rooms import BUTTON_DOMAINS, SWITCH_DOMAINS, configured_rooms, encode_rooms, find_control
from .snapshot import (
    POWER_DETAIL_FIELDS,
    WIRE_DECIMAL_PLACES,
    enabled_categories,
    encode_snapshot,
    format_wire_number,
    snapshot,
)
from .solar_history import SolarHistory
from .weather_range import WeatherRange

DOMAIN = "espsticky"
PLATFORMS = (Platform.SENSOR, Platform.BUTTON)
DEVICE_PAIRED = f"{DOMAIN}.{{entry_id}}.paired"
TELEMETRY_UPDATED = f"{DOMAIN}.{{entry_id}}.{{device_id}}.telemetry"
NUMERIC_TELEMETRY_HEADERS = (
    ("X-Sticky-Battery-Percent", "battery_level", 0, 100),
    ("X-Sticky-Wifi-Rssi", "wifi_rssi", -127, -1),
)
PAIR_HOOK = "espsticky_pair_v1"
SNAPSHOT_HOOK = "espsticky_snapshot_v1"
CONTROL_HOOK = "espsticky_control_v1"
DISCOVERY_PORT = 8767
DISCOVERY_QUERY = b"ESPSTICKY HA?"
PAIR_SECONDS = 180
PAIR_REQUEST = re.compile(rb"([0-9]{6}) ([0-9a-f]{12}) ([0-9a-f]{32})")
SNAPSHOT_TOKEN = re.compile(r"[A-Za-z0-9_-]{43}")
CONTROL_REQUEST = re.compile(rb"([0-9a-f]{16}) (on|off|press) ([0-9a-f]{16})")
NO_CACHE = {"Cache-Control": "no-store"}
REVISION_HEADERS = {"readings": "X-Sticky-Readings-Revision", "rooms": "X-Sticky-Rooms-Revision",
                    "solar": "X-Sticky-Solar-Revision"}
SETTINGS_REVISION_HEADER = "X-Sticky-Settings-Revision"
BEEP_HEADER = "X-Sticky-Beep"
BEEP_EXPIRY_SECONDS = 20 * 60


def current_mapping(entry):
    return entry.options.get("mapping", entry.data["mapping"])


def sticky_device_details(device_id):
    return {
        "identifiers": {(DOMAIN, device_id)},
        "name": f"Sticky {device_id[-6:].upper()}",
        "manufacturer": "Seeed Studio",
        "model": "reTerminal Sticky",
    }


@dataclass
class Pairing:
    code: str
    deadline: float
    attempts: int = 5
    device_id: str | None = None
    attempt_id: str | None = None
    token: str | None = None


class Bridge:
    def __init__(self, hass, entry):
        self.entry = entry
        self.store = Store(hass, 1, f"{DOMAIN}.{entry.entry_id}")
        self.devices = {}
        self.telemetry = {}
        self.command_devices = set()
        self.pending_beeps = {}
        self.lock = asyncio.Lock()
        self.pairing: Pairing | None = None
        self.discovery = None
        self.recent_commands = {}
        self.controlling = set()
        self.solar_history = SolarHistory()
        self.weather_range = WeatherRange()

    async def start_pairing(self):
        async with self.lock:
            self.pairing = Pairing(f"{secrets.randbelow(1_000_000):06}", monotonic() + PAIR_SECONDS)
            return self.pairing

    async def pair(self, hass, _webhook_id, request):
        if request.content_length != 52:
            return web.Response(status=400, headers=NO_CACHE)
        try:
            async with asyncio.timeout(2):
                body = await request.content.readexactly(52)
        except (asyncio.IncompleteReadError, TimeoutError):
            return web.Response(status=400, headers=NO_CACHE)
        match = PAIR_REQUEST.fullmatch(body)
        if not match:
            return web.Response(status=400, headers=NO_CACHE)
        code, device_id, attempt_id = (item.decode("ascii") for item in match.groups())
        async with self.lock:
            pairing = self.pairing
            if pairing is None or monotonic() >= pairing.deadline or pairing.attempts <= 0:
                return web.Response(status=403, headers=NO_CACHE)
            if not secrets.compare_digest(pairing.code, code):
                pairing.attempts -= 1
                return web.Response(status=403, headers=NO_CACHE)
            if pairing.token is None:
                token = secrets.token_urlsafe(32)
                new_device = device_id not in self.devices
                devices = {**self.devices, device_id: hashlib.sha256(token.encode("ascii")).hexdigest()}
                await self.store.async_save(devices)
                self.devices = devices
                pairing.device_id, pairing.attempt_id, pairing.token = device_id, attempt_id, token
                device_registry.async_get(hass).async_get_or_create(
                    config_entry_id=self.entry.entry_id,
                    **sticky_device_details(device_id),
                )
                if new_device:
                    async_dispatcher_send(hass, DEVICE_PAIRED.format(entry_id=self.entry.entry_id), device_id)
            elif pairing.device_id != device_id or pairing.attempt_id != attempt_id:
                return web.Response(status=409, headers=NO_CACHE)
            return web.Response(text=pairing.token, headers=NO_CACHE)

    def authorized_device(self, request):
        device = request.headers.get("X-Sticky-Device", "")
        stored = self.devices.get(device)
        token = request.headers.get("X-Sticky-Token", "")
        if not stored or not SNAPSHOT_TOKEN.fullmatch(token):
            return None
        token_hash = hashlib.sha256(token.encode("ascii")).hexdigest()
        return device if secrets.compare_digest(stored, token_hash) else None

    @callback
    def async_record_contact(self, hass, device, headers):
        latest = self.telemetry.setdefault(device, {})
        latest["last_contact"] = dt_util.utcnow()
        for header, key, minimum, maximum in NUMERIC_TELEMETRY_HEADERS:
            raw = headers.get(header, "")
            if re.fullmatch(r"-?[0-9]{1,3}", raw) and minimum <= (value := int(raw)) <= maximum:
                latest[key] = value
        ssid_hex = headers.get("X-Sticky-Wifi-Ssid-Hex", "")
        if re.fullmatch(r"(?:[0-9a-fA-F]{2}){1,32}", ssid_hex):
            ssid = bytes.fromhex(ssid_hex).decode("utf-8", errors="replace")
            latest["wifi_ssid"] = "".join(char if char.isprintable() else "\ufffd" for char in ssid)
        if raw_ip := headers.get("X-Sticky-Ip-Address"):
            try:
                address = IPv4Address(raw_ip)
            except AddressValueError:
                pass
            else:
                if not address.is_unspecified:
                    latest["ip_address"] = str(address)
        async_dispatcher_send(hass, TELEMETRY_UPDATED.format(entry_id=self.entry.entry_id, device_id=device))

    @callback
    def async_queue_beep(self, device):
        if device not in self.devices or device not in self.command_devices:
            raise HomeAssistantError("The Sticky must sync with firmware that supports the Beep button.")
        # Coalesce repeated presses while the Sticky waits for its next sync.
        self.pending_beeps[device] = (secrets.token_hex(8), monotonic() + BEEP_EXPIRY_SECONDS)

    @callback
    def async_sync_headers(self, device, request, settings_revision):
        headers = {**NO_CACHE, SETTINGS_REVISION_HEADER: settings_revision}
        if (beep := self.pending_beeps.get(device)) is not None:
            nonce, expires = beep
            if monotonic() >= expires or request.headers.get("X-Sticky-Beep-Ack") == nonce:
                self.pending_beeps.pop(device)
            else:
                headers[BEEP_HEADER] = nonce
        return headers

    async def readings(self, hass, _webhook_id, request):
        device = self.authorized_device(request)
        if device is None:
            return web.Response(status=401, headers=NO_CACHE)
        plain_text = request.headers.get("Accept") == "text/plain"
        supports_commands = plain_text and request.headers.get("X-Sticky-Commands") == "1"
        if supports_commands:
            self.command_devices.add(device)
        elif plain_text:
            self.command_devices.discard(device)
            self.pending_beeps.pop(device, None)
        self.async_record_contact(hass, device, request.headers)
        mapping = current_mapping(self.entry)
        include_history = plain_text and request.headers.get("X-Sticky-Solar-History") == "1"
        if not include_history:
            self.solar_history.async_prepare(hass, mapping)
        values = snapshot(hass.states, mapping)
        if plain_text:
            rooms = configured_rooms(self.entry)
            readings = encode_snapshot(values)
            if request.headers.get("X-Sticky-Categories") == "1":
                readings += f"categories\t{enabled_categories(mapping)}\n"
            if request.headers.get("X-Sticky-Grid-Import-Today") == "1":
                energy = format_wire_number(values["import_today_kwh"])
                readings += f"import_today\t{energy}\n"
            if request.headers.get("X-Sticky-Power-Details") == "1":
                fields = "\t".join(format_wire_number(values[key]) for key in POWER_DETAIL_FIELDS)
                readings += f"power_details\t{fields}\n"
            if request.headers.get("X-Sticky-Battery-ETA") == "1":
                fields = [format_wire_number(values["battery_eta_minutes"])]
                if request.headers.get("X-Sticky-Battery-Target") == "1":
                    percent = values["battery_target_pct"]
                    fields.append("" if percent is None else str(round(percent * 100)))
                readings += "battery_eta\t" + "\t".join(fields) + "\n"
            if request.headers.get("X-Sticky-Weather-Range") == "1" and values["weather_condition"]:
                if limits := self.weather_range.async_read(hass, mapping["weather"]):
                    high, low = limits
                    readings += f"weather_range\t{high}\t{low}\n"
            sections = [("readings", readings)]
            if request.headers.get("X-Sticky-Rooms") == "1":
                sections.append(("rooms", encode_rooms(hass, rooms)))
            if include_history:
                history = await self.solar_history.async_read(hass, mapping)
                if self.authorized_device(request) is None:
                    return web.Response(status=401, headers=NO_CACHE)
                sections.append(("solar", history))
            response_headers = NO_CACHE
            refresh_settings = False
            if supports_commands:
                settings = json.dumps((mapping, list(rooms.items())), sort_keys=True, separators=(",", ":"))
                revision = hashlib.blake2b(settings.encode(), digest_size=8).hexdigest()
                refresh_settings = request.headers.get(SETTINGS_REVISION_HEADER) != revision
                response_headers = self.async_sync_headers(device, request, revision)
            if request.headers.get("X-Sticky-Delta") != "1":
                return web.Response(text="".join(body for _, body in sections), headers=response_headers)

            changed = []
            for name, body in sections:
                revision = hashlib.blake2b(body.encode(), digest_size=8).hexdigest()
                if refresh_settings or request.headers.get(REVISION_HEADERS[name]) != revision:
                    changed.append(f"{name}\t{revision}\n{body}")
            if changed:
                return web.Response(text="delta\t1\n" + "".join(changed), headers=response_headers)
            return web.Response(status=204, headers=response_headers)
        return web.json_response({
            key: round(value, WIRE_DECIMAL_PLACES) if isinstance(value, float) else value
            for key, value in values.items()
        }, headers=NO_CACHE)

    async def control(self, hass, _webhook_id, request):
        device = self.authorized_device(request)
        if device is None:
            return web.Response(status=401, headers=NO_CACHE)
        length = request.content_length
        if length not in (36, 37, 39):
            return web.Response(status=400, headers=NO_CACHE)
        try:
            async with asyncio.timeout(2):
                body = await request.content.readexactly(length)
        except (asyncio.IncompleteReadError, TimeoutError):
            return web.Response(status=400, headers=NO_CACHE)
        match = CONTROL_REQUEST.fullmatch(body)
        if not match:
            return web.Response(status=400, headers=NO_CACHE)
        if self.authorized_device(request) != device:
            return web.Response(status=401, headers=NO_CACHE)

        identifier, command, nonce = (part.decode("ascii") for part in match.groups())
        entity_id = find_control(hass, configured_rooms(self.entry), identifier)
        if entity_id is None:
            return web.Response(status=404, headers=NO_CACHE)
        domain = entity_id.partition(".")[0]
        state = hass.states.get(entity_id)
        if command == "press" and domain in BUTTON_DOMAINS:
            service = "press"
            available = state is not None and state.state != "unavailable"
        elif command in ("on", "off") and domain in SWITCH_DOMAINS:
            service = f"turn_{command}"
            available = state is not None and state.state in ("on", "off")
        else:
            return web.Response(status=400, headers=NO_CACHE)
        if not available or not hass.services.has_service(domain, service):
            return web.Response(status=409, headers=NO_CACHE)
        recent = self.recent_commands.setdefault(device, deque(maxlen=16))
        if nonce in recent or device in self.controlling:
            return web.Response(status=409, headers=NO_CACHE)
        recent.append(nonce)
        self.controlling.add(device)
        try:
            if command == "press" or state.state != command:
                await hass.services.async_call(domain, service, {"entity_id": entity_id}, blocking=True)
        except HomeAssistantError:
            return web.Response(status=502, headers=NO_CACHE)
        finally:
            self.controlling.discard(device)
        return web.Response(status=204, headers=NO_CACHE)

    async def revoke(self, hass, device_id):
        async with self.lock:
            devices = {key: value for key, value in self.devices.items() if key != device_id}
            await self.store.async_save(devices)
            self.devices = devices
            self.telemetry.pop(device_id, None)
            self.command_devices.discard(device_id)
            self.pending_beeps.pop(device_id, None)
            self.recent_commands.pop(device_id, None)
            if self.pairing and self.pairing.device_id == device_id:
                self.pairing = None
            registry = device_registry.async_get(hass)
            device = next(
                (item for item in device_registry.async_entries_for_config_entry(registry, self.entry.entry_id)
                 if (DOMAIN, device_id) in item.identifiers),
                None,
            )
            if device is not None:
                registry.async_remove_device(device.id)


class Discovery(asyncio.DatagramProtocol):
    def __init__(self, bridge, port):
        self.bridge = bridge
        self.reply = f"ESPSTICKY HA {port}".encode("ascii")

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, source):
        pairing = self.bridge.pairing
        if data == DISCOVERY_QUERY and pairing and pairing.attempts > 0 and monotonic() < pairing.deadline:
            self.transport.sendto(self.reply, source)


async def async_setup_entry(hass: HomeAssistant, entry: ConfigEntry) -> bool:
    bridge = Bridge(hass, entry)
    bridge.devices = await bridge.store.async_load() or {}
    api = hass.config.api
    if api is not None and not api.use_ssl:
        try:
            bridge.discovery, _ = await asyncio.get_running_loop().create_datagram_endpoint(
                lambda: Discovery(bridge, api.port), local_addr=("0.0.0.0", DISCOVERY_PORT)
            )
        except OSError as error:
            raise ConfigEntryNotReady(f"Cannot start ESPSticky LAN discovery on UDP {DISCOVERY_PORT}") from error
    entry.runtime_data = bridge
    if bridge.discovery is not None:
        entry.async_on_unload(bridge.discovery.close)
    await hass.config_entries.async_forward_entry_setups(entry, PLATFORMS)
    webhook.async_register(hass, DOMAIN, "ESPSticky pairing", PAIR_HOOK, bridge.pair,
                           local_only=True, allowed_methods=("POST",))
    webhook.async_register(hass, DOMAIN, "ESPSticky dashboard sync", SNAPSHOT_HOOK, bridge.readings,
                           local_only=True, allowed_methods=("GET",))
    webhook.async_register(hass, DOMAIN, "ESPSticky room controls", CONTROL_HOOK, bridge.control,
                           local_only=True, allowed_methods=("POST",))
    return True


async def async_unload_entry(hass: HomeAssistant, entry: ConfigEntry) -> bool:
    if not await hass.config_entries.async_unload_platforms(entry, PLATFORMS):
        return False
    webhook.async_unregister(hass, PAIR_HOOK)
    webhook.async_unregister(hass, SNAPSHOT_HOOK)
    webhook.async_unregister(hass, CONTROL_HOOK)
    bridge = entry.runtime_data
    await bridge.solar_history.async_close()
    await bridge.weather_range.async_close()
    return True


async def async_remove_entry(hass: HomeAssistant, entry: ConfigEntry) -> None:
    await Store(hass, 1, f"{DOMAIN}.{entry.entry_id}").async_remove()

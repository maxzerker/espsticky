"""Normalize mapped Home Assistant entities for the Sticky display."""

from math import isfinite

POWER = {"W": 1, "kW": 1000}
ENERGY = {"Wh": 0.001, "kWh": 1}
VOLTAGE = {"mV": 0.001, "V": 1, "kV": 1000}
FREQUENCY = {"Hz": 1, "kHz": 1000}
CURRENT = {"A": 1, "mA": 0.001}
SOC = {"%": 1}
BATTERY_LIMIT_UNITS = {**ENERGY, **SOC}
BATTERY_ESTIMATE_FIELDS = ("battery_capacity", "battery_upper_limit", "battery_lower_limit", "battery_backup_limit")
BATTERY_MANUAL_FIELDS = {
    "battery_capacity_kwh": ("kWh", 1_000_000),
    "battery_upper_limit_pct": ("%", 100),
    "battery_lower_limit_pct": ("%", 100),
    "battery_backup_limit_pct": ("%", 100),
}
LEGACY_BATTERY_LIMIT_FIELDS = {
    "battery_upper_limit_pct": "battery_upper_limit_kwh",
    "battery_lower_limit_pct": "battery_lower_limit_kwh",
}
MAX_BATTERY_ETA_MINUTES = 1_000_000
WIRE_DECIMAL_PLACES = 2
GRID_POWER_SOURCE = "grid_power_source"
BATTERY_POWER_SOURCE = "battery_power_source"
BATTERY_GRID_DETECTION = "battery_grid_detection"
GRID_MINIMUMS = {
    "battery_grid_min_voltage": ("grid_voltage", VOLTAGE, "V", 1_000),
    "battery_grid_min_frequency": ("grid_frequency", FREQUENCY, "Hz", 200),
}
GRID_DETECTION_FIELDS = {
    "binary": ("battery_grid_status", "battery_grid_outage_on"),
    "measurements": tuple(GRID_MINIMUMS),
    "alarm": ("battery_grid_alarm", "battery_grid_alarm_states"),
}
POWER_SOURCE_FIELDS = {
    GRID_POWER_SOURCE: (("grid_power", "grid_positive_import"), ("grid_import_power", "grid_export_power")),
    BATTERY_POWER_SOURCE: (("battery_power", "battery_positive_discharge"),
                           ("battery_charge_power", "battery_discharge_power")),
}
# In wire order, with each category represented by one bit.
MAPPING_CATEGORIES = {
    "solar_load": ("solar_power", "solar_today_energy", "total_load_power", "load_today_energy",
                   "main_load_power", "backup_load_power"),
    "grid": (GRID_POWER_SOURCE, "grid_power", "grid_positive_import", "grid_import_power", "grid_export_power",
             "import_today_energy", "export_today_energy", "grid_voltage", "grid_frequency"),
    "battery": ("battery_soc", BATTERY_POWER_SOURCE, "battery_power", "battery_positive_discharge",
                "battery_charge_power", "battery_discharge_power", "battery_charge_today_energy",
                "battery_discharge_today_energy", "battery_capacity", "battery_capacity_kwh",
                "battery_upper_limit", "battery_upper_limit_pct", "battery_lower_limit", "battery_lower_limit_pct",
                BATTERY_GRID_DETECTION, "battery_grid_status", "battery_grid_outage_on",
                "battery_grid_min_voltage", "battery_grid_min_frequency", "battery_grid_alarm", "battery_grid_alarm_states",
                "battery_backup_limit", "battery_backup_limit_pct"),
    "weather": ("weather",),
    "ev_charger": ("ev_power", "ev_status", "ev_charging", "ev_mode", "ev_current_limit", "ev_session_energy"),
}
WIRE_FIELDS = (
    "solar_w", "total_load_w", "main_load_w", "backup_load_w", "grid_w",
    "grid_import_w", "grid_export_w", "battery_soc_pct", "battery_w", "weather_condition",
    "ev_power_w", "ev_status", "ev_charging", "ev_mode", "ev_current_limit_a",
    "ev_session_kwh", "solar_today_kwh", "load_today_kwh", "export_today_kwh",
)
POWER_DETAIL_FIELDS = ("battery_charge_today_kwh", "battery_discharge_today_kwh", "grid_voltage_v", "grid_frequency_hz")
ENTITY_DOMAINS = {
    "solar_power": ["sensor"],
    "total_load_power": ["sensor"],
    "main_load_power": ["sensor"],
    "backup_load_power": ["sensor"],
    "grid_power": ["sensor"],
    "grid_import_power": ["sensor"],
    "grid_export_power": ["sensor"],
    "grid_voltage": ["sensor"],
    "grid_frequency": ["sensor"],
    "battery_soc": ["sensor", "number"],
    "battery_power": ["sensor"],
    "battery_charge_power": ["sensor"],
    "battery_discharge_power": ["sensor"],
    "battery_charge_today_energy": ["sensor"],
    "battery_discharge_today_energy": ["sensor"],
    "battery_grid_status": ["binary_sensor", "input_boolean"],
    "battery_grid_alarm": ["sensor", "input_text"],
    **dict.fromkeys(BATTERY_ESTIMATE_FIELDS, ["sensor", "number", "input_number"]),
    "weather": ["weather"],
    "ev_power": ["sensor"],
    "ev_status": ["sensor", "binary_sensor"],
    "ev_charging": ["binary_sensor"],
    "ev_mode": ["select", "input_select", "sensor"],
    "ev_current_limit": ["number", "input_number", "sensor"],
    "ev_session_energy": ["sensor"],
    "solar_today_energy": ["sensor"],
    "load_today_energy": ["sensor"],
    "import_today_energy": ["sensor"],
    "export_today_energy": ["sensor"],
}
ENTITY_UNITS = {
    **dict.fromkeys(("solar_power", "total_load_power", "main_load_power", "backup_load_power", "grid_power",
                     "grid_import_power", "grid_export_power", "battery_power", "battery_charge_power",
                     "battery_discharge_power", "ev_power"), POWER),
    **dict.fromkeys(("ev_session_energy", "solar_today_energy", "load_today_energy", "import_today_energy",
                     "export_today_energy", "battery_charge_today_energy", "battery_discharge_today_energy"), ENERGY),
    "grid_voltage": VOLTAGE,
    "grid_frequency": FREQUENCY,
    "ev_current_limit": CURRENT,
    "battery_soc": SOC,
    "battery_capacity": ENERGY,
    "battery_upper_limit": BATTERY_LIMIT_UNITS,
    "battery_lower_limit": BATTERY_LIMIT_UNITS,
    "battery_backup_limit": BATTERY_LIMIT_UNITS,
}


def state_quantity(state, units, *, limit=1_000_000, non_negative=False):
    if state is None:
        return None
    factor = units.get(state.attributes.get("unit_of_measurement"))
    if factor is None:
        return None
    try:
        value = float(state.state) * factor
    except (TypeError, ValueError):
        return None
    if isfinite(value) and abs(value) <= limit and (not non_negative or value >= 0):
        return round(value, 3)
    return None


def power_series(get_power, positive_import):
    """Use measured load and export when available, with the dashboard's fallback rules."""
    solar = get_power("solar_power")
    total = get_power("total_load_power")
    if total is None:
        branches = tuple(get_power(key) for key in ("main_load_power", "backup_load_power", "ev_power"))
        if None not in branches:
            total = sum(branches)
    exported = get_power("grid_export_power")
    if exported is None and (grid := get_power("grid_power")) is not None:
        exported = max(0, -grid if positive_import else grid)
    return solar, total, exported


def enabled_categories(mapping):
    return sum(1 << index for index, name in enumerate(MAPPING_CATEGORIES) if mapping.get(f"{name}_enabled", True))


def active_mapping(mapping):
    """Use enabled readings from the selected sources while preserving saved entities."""
    disabled = {
        key for name, keys in MAPPING_CATEGORIES.items() if not mapping.get(f"{name}_enabled", True) for key in keys
    }
    for source_key, (signed_fields, separate_fields) in POWER_SOURCE_FIELDS.items():
        source = mapping.get(source_key)
        if source == "signed":
            disabled.update(separate_fields)
        elif source == "separate":
            disabled.update(signed_fields)
    return {key: value for key, value in mapping.items() if key not in disabled} if disabled else mapping


def battery_capacity_kwh(states, mapping):
    """Read the capacity represented by 100% state of charge."""
    if entity_id := mapping.get("battery_capacity"):
        return state_quantity(states.get(entity_id), ENERGY, non_negative=True)
    value = mapping.get("battery_capacity_kwh")
    return value if isinstance(value, (int, float)) and 0 < value <= 1_000_000 else None


def manual_battery_limit_pct(mapping, field, capacity):
    """Read a saved percentage or derive it from a 0.3.10 energy limit."""
    if field in mapping:
        value = mapping[field]
        return value if isinstance(value, (int, float)) and 0 <= value <= 100 else None
    legacy_key = LEGACY_BATTERY_LIMIT_FIELDS.get(field)
    legacy = mapping.get(legacy_key) if legacy_key else None
    if capacity and isinstance(legacy, (int, float)) and 0 <= legacy <= capacity:
        return 100 * (legacy / capacity)
    return None


def battery_grid_outage(states, mapping):
    """Return whether grid readings indicate an outage, or None if unknown."""
    source = mapping.get(BATTERY_GRID_DETECTION, "binary")
    if source == "binary":
        entity_id = mapping.get("battery_grid_status")
        if not entity_id:
            return False
        grid = states.get(entity_id)
        if grid is None or grid.state not in ("on", "off"):
            return None
        return (grid.state == "on") == mapping.get("battery_grid_outage_on", False)
    if source == "alarm":
        entity_id = mapping.get("battery_grid_alarm")
        alarm = states.get(entity_id) if entity_id else None
        configured = mapping.get("battery_grid_alarm_states") or ""
        outage_states = {value.strip().casefold() for value in configured.split(",") if value.strip()}
        if alarm is None or alarm.state in ("unavailable", "unknown") or not outage_states:
            return None
        return alarm.state.strip().casefold() in outage_states
    if source != "measurements":
        return None

    readings = []
    for field, (entity_key, units, _, maximum) in GRID_MINIMUMS.items():
        minimum = mapping.get(field)
        if not isinstance(minimum, (int, float)) or not 0 < minimum <= maximum:
            continue
        entity_id = mapping.get(entity_key)
        state = states.get(entity_id) if entity_id else None
        value = state_quantity(state, units, non_negative=True)
        if value is not None and value < minimum:
            return True
        readings.append(value)
    return False if readings and None not in readings else None


def battery_estimate(states, mapping, soc, watts):
    """Return the minutes and target percentage for the active battery limit."""
    if soc is None or watts is None or abs(watts) < 1:
        return None, None

    capacity = battery_capacity_kwh(states, mapping)
    if not capacity:
        return None, None

    def limit_energy(key):
        if entity_id := mapping.get(key):
            state = states.get(entity_id)
            percent = state_quantity(state, SOC, limit=100, non_negative=True)
            if percent is None:
                return state_quantity(state, ENERGY, non_negative=True)
        else:
            percent = manual_battery_limit_pct(mapping, f"{key}_pct", capacity)
        return capacity * (percent / 100) if percent is not None else None

    lower_key = "battery_lower_limit"
    if watts < 0:
        outage = battery_grid_outage(states, mapping)
        if outage is None:
            return None, None
        if outage:
            lower_key = "battery_backup_limit"

    upper = limit_energy("battery_upper_limit")
    lower = limit_energy(lower_key)
    if upper is not None and lower is not None and lower >= upper:
        return None, None
    target = upper if watts > 0 else lower
    if target is None or target > capacity:
        return None, None

    stored = capacity * (soc / 100)
    remaining = round(target - stored if watts > 0 else stored - target, 6)
    minutes = 0 if remaining <= 0 else max(1, round(remaining * 60_000 / abs(watts)))
    if minutes > MAX_BATTERY_ETA_MINUTES:
        return None, None
    return minutes, round(100 * (target / capacity), WIRE_DECIMAL_PLACES)


def snapshot(states, mapping):
    """Read the current states without invoking any device actions."""
    mapping = active_mapping(mapping)

    def source(key):
        entity_id = mapping.get(key)
        state = states.get(entity_id) if entity_id else None
        return state if state and state.state not in ("unknown", "unavailable") else None

    def quantity(key, units, *, limit=1_000_000, non_negative=False):
        return state_quantity(source(key), units, limit=limit, non_negative=non_negative)

    def text(key):
        state = source(key)
        return state.state if state is not None else None

    main = quantity("main_load_power", POWER, non_negative=True)
    backup = quantity("backup_load_power", POWER, non_negative=True)
    ev = quantity("ev_power", POWER, non_negative=True)
    def watts(key):
        return quantity(key, POWER, non_negative=key != "grid_power")

    positive_import = mapping.get("grid_positive_import", False)
    solar, total, exported = power_series(watts, positive_import)
    grid = watts("grid_power")
    imported = quantity("grid_import_power", POWER, non_negative=True)
    if grid is not None:
        if positive_import:
            grid = -grid
        imported = max(0, -grid) if imported is None else imported
    elif imported is not None and exported is not None:
        grid = exported - imported
    battery = quantity("battery_power", POWER)
    if battery is not None:
        if mapping.get("battery_positive_discharge"):
            battery = -battery
    else:
        charge = quantity("battery_charge_power", POWER, non_negative=True)
        discharge = quantity("battery_discharge_power", POWER, non_negative=True)
        if charge is not None and discharge is not None:
            battery = charge - discharge
    battery_soc = quantity("battery_soc", SOC, limit=100, non_negative=True)
    battery_eta, battery_target = battery_estimate(states, mapping, battery_soc, battery)
    charging = text("ev_charging")
    return {
        "schema_version": 1,
        "solar_w": solar,
        "total_load_w": total,
        "main_load_w": main,
        "backup_load_w": backup,
        "grid_w": grid,
        "grid_import_w": imported,
        "grid_export_w": exported,
        "grid_voltage_v": quantity("grid_voltage", VOLTAGE, non_negative=True),
        "grid_frequency_hz": quantity("grid_frequency", FREQUENCY, non_negative=True),
        "battery_soc_pct": battery_soc,
        "battery_w": battery,
        "battery_eta_minutes": battery_eta,
        "battery_target_pct": battery_target,
        "battery_charge_today_kwh": quantity("battery_charge_today_energy", ENERGY, non_negative=True),
        "battery_discharge_today_kwh": quantity("battery_discharge_today_energy", ENERGY, non_negative=True),
        "weather_condition": text("weather"),
        "ev_power_w": ev,
        "ev_status": text("ev_status"),
        "ev_charging": charging == "on" if charging in ("on", "off") else None,
        "ev_mode": text("ev_mode"),
        "ev_current_limit_a": quantity("ev_current_limit", CURRENT, non_negative=True),
        "ev_session_kwh": quantity("ev_session_energy", ENERGY, non_negative=True),
        "solar_today_kwh": quantity("solar_today_energy", ENERGY, non_negative=True),
        "load_today_kwh": quantity("load_today_energy", ENERGY, non_negative=True),
        "import_today_kwh": quantity("import_today_energy", ENERGY, non_negative=True),
        "export_today_kwh": quantity("export_today_energy", ENERGY, non_negative=True),
    }


def format_wire_number(value):
    """Encode a number with up to two decimal places for the display."""
    if value is None:
        return ""
    if isinstance(value, int):
        return str(value)
    text = f"{value:.{WIRE_DECIMAL_PLACES}f}".rstrip("0").rstrip(".")
    return "0" if text == "-0" else text


def encode_snapshot(values):
    """Use bounded, newline-delimited fields on embedded clients."""
    fields = ["1"]
    for key in WIRE_FIELDS:
        value = values[key]
        if isinstance(value, bool):
            fields.append("1" if value else "0")
        elif isinstance(value, str):
            fields.append("".join(c if " " <= c <= "~" else " " for c in value)[:31].strip())
        else:
            fields.append(format_wire_number(value))
    return "\n".join(fields) + "\n"

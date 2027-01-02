# ESPSticky for Home Assistant

ESPSticky turns a Seeed Studio reTerminal Sticky into a battery-powered dashboard for solar, household load, grid import and export, home battery, weather, and EV charging. Pair the display and pick what it shows in the Home Assistant app. The live EV page is read-only.

## Install in Home Assistant

[![Open ESPSticky in Home Assistant Marketplace](https://my.home-assistant.io/badges/marketplace_repository.svg)](https://my.home-assistant.io/redirect/marketplace_repository/?owner=maxzerker&repository=espsticky&category=integration)

On Home Assistant **2026.11 or later**, open the link, connect GitHub if prompted, and add ESPSticky as a custom integration repository. Download it and restart Home Assistant when prompted. If your installation uses HACS, [open ESPSticky in HACS](https://my.home-assistant.io/redirect/hacs_repository/?owner=maxzerker&repository=espsticky&category=integration). Tested with Home Assistant Core 2026.12.4.

For a manual install, copy [`custom_components/espsticky`](custom_components/espsticky) into the `custom_components` directory of your Home Assistant configuration, then restart Home Assistant.

## Set up and pair

1. [Build and flash the Arduino firmware](firmware/README.md) from the same repository version as the integration.
2. [Add ESPSticky to Home Assistant](https://my.home-assistant.io/redirect/config_flow_start/?domain=espsticky). Open the relevant mapping categories and preview their readings. If you have a measured total household load, select it directly. Map main load separately if it excludes the backup and EV circuits.
3. In **ESPSticky → Configure → Pair a Sticky**, generate a six-digit code. On the Sticky, join Wi-Fi and open **Settings → second page**. Under **Home Assistant**, choose **Pair Sticky** and enter the code. Confirm the pairing in Home Assistant after the Sticky displays the readings.
4. Open **Configure → Entity mapping** to change the readings or **Remove a Sticky** to revoke a display's access.

Keep the Sticky and Home Assistant on the same trusted IPv4 LAN, with Home Assistant's local HTTP listener available. Pairing uses UDP port **8767**. If the Home Assistant address or HTTP port changes, pair the Sticky again.

In Fast mode on battery, each scheduled wake checks for updates with a single request. ESPSticky sends changed readings, rooms, or Solar history sections. When none changed, the reply has no body. Unavailable readings show as `--`. After a failed fetch, the dashboard keeps the last values and shows **Offline**.

Open a paired Sticky under **Settings → Devices & services → ESPSticky** to see **Battery level**, **Wi-Fi RSSI**, **Wi-Fi SSID**, **IP address**, and **Last contact**. The Sticky reports its own battery and network details with each regular sync. Home Assistant keeps the latest reported values while the display sleeps and records the time of each authenticated sync, including when the dashboard has no changes. Use firmware with SSID and IP reporting to populate the two network sensors.

When you save entity mappings or room settings, each paired Sticky reloads its dashboard configuration at the next regular sync. On the Sticky’s Home Assistant device page, press **Beep** or target that button with the `button.press` action in an automation. The Sticky plays a short alert at its next sync, including during automatic standby. Repeated presses before a sync produce one alert. Pending beeps expire after 20 minutes or when the integration restarts. Both features require updated firmware.

## Solar history

Open **Solar → Today** on the Sticky and switch between **Solar**, **Load**, and **Export**. ESPSticky reads the mapped power sensors from Home Assistant Recorder and groups today's readings into 15-minute average kW bars. The timeline follows Home Assistant's local time. Gaps indicate missing recorded readings.

Map daily kWh sensors for measured totals. When a daily sensor is unmapped, ESPSticky can estimate the total from power history if Recorder has covered the day since midnight. Keep the mapped power entities included in Recorder. Home Assistant prepares the chart in the background during regular syncs. The Sticky downloads the graph when **Today** is open and the graph has changed. Fast mode refreshes the changed pixels.

In **ESPSticky → Configure → Entity mapping**, expand **Solar & Load**, **Grid**, **Home Battery**, **Weather**, or **EV Charger**. Search by entity name or ID in the Home Assistant picker. Each result shows the reading and unit from when you opened the form, with the area and device when available.

Map a **Weather** entity to show the condition and today's forecast high and low on Home. ESPSticky uses the entity's daily forecast when both temperatures are available and displays them in Celsius.

In **Grid**, choose **One signed power sensor** or **Separate import and export sensors**. The sign toggle applies to the signed sensor. Map daily import and export sensors in Wh or kWh, plus **Grid voltage** and **Grid frequency**. **Grid now** shows the imported energy total, voltage, and frequency below live grid import. A missing reading appears as `--`.

In **Home Battery**, choose **One signed power sensor** or **Separate charge and discharge sensors**. ESPSticky shows the power fields for the selected source. Map **Battery energy charged today** and **Battery energy discharged today** in Wh or kWh for the daily figures shown under **Solar now**. State of charge and daily energy mappings are available for either source.

For time estimates on **Home** and **Solar → Power flow**, configure **Battery capacity**, **Upper charge limit**, and **Grid-connected discharge limit** in **Home Battery**. Enter manual capacity in kWh and manual limits as percentages from 0 to 100. For example, enter `90` for a 90% charge target and `27` for a 27% reserve. Capacity entities report Wh or kWh. Limit entities can report %, Wh, or kWh. An estimate needs a current state of charge, battery power, capacity, and the limit for the active direction. It assumes the current power stays steady.

For backup operation, set **Grid outage detection** and choose a **Backup discharge cutoff** from a sensor or enter a manual percentage. During an outage, the estimate uses that cutoff and the measured battery power. The estimate is hidden when the active cutoff or the grid state is unknown.

- **Grid-status binary sensor** uses an on/off entity and the **On means grid outage** setting.
- **Grid voltage or frequency** reads the utility-side measurements mapped under **Grid**. Set a minimum for either measurement or both. Any reported value below its minimum indicates an outage. To confirm grid availability, every measurement with a configured minimum must be available and at or above it.
- **Inverter alarm state** matches the current alarm sensor against a comma-separated list of exact outage states or codes, ignoring case and surrounding spaces. Use the values reported by your inverter in Home Assistant.

Each mapping category can be disabled and re-enabled with its sensor selections saved. Enabled readings that are unavailable show `--`. When weather is unavailable, the Solar card uses its neutral background and shows **Weather unavailable**. Disabling Weather hides the weather label, icon, and outlook.

## Home rooms and tiles

In Home Assistant, open **Settings → Devices & services → ESPSticky → Configure → Rooms, sensors and controls**. Add an Area and select the entities to show. The picker includes entities assigned directly to the Area and entities that inherit the Area from their device. Enable **Show entities from all areas** when selecting a room to include unassigned helpers or devices from other areas.

Room tiles use the entity’s own label, such as **PV power**, and honor names you set on the entity in Home Assistant. Switch tiles show a toggle. Tap the tile to open the confirmation dialog.

The display supports up to eight rooms and 48 tiles total. Each room can include sensors, binary sensors, switches, lights, toggle helpers, and buttons. Selected controls are available on every paired Sticky.

On the Sticky's **Home** screen, tap the room name to switch rooms, then choose **Sensors** or **Controls**. Swipe up to expand Home Assistant to six tiles per page, or down to bring back the Solar card. Swipe horizontally across the tiles or tap a dot to change pages. Tap an available control, review the action and entity name, and confirm. Switches use an explicit on or off command. Buttons send one press per confirmation. A Sticky with no connection keeps displaying its last readings and disables live control tiles.

## Repository layout

- [`custom_components/espsticky/`](custom_components/espsticky) contains the Home Assistant integration.
- [`firmware/ESPSticky/`](firmware/ESPSticky) contains the Arduino sketch.
- [`firmware/tools/sample_feed.py`](firmware/tools/sample_feed.py) serves sample readings for offline development and battery tests.
- [`examples/homeassistant/sticky_dashboard.yaml`](examples/homeassistant/sticky_dashboard.yaml) is an optional standalone REST template.

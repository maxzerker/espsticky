# ESPSticky Arduino firmware

This sketch runs on the Seeed Studio reTerminal Sticky. It can display live readings through the [Home Assistant integration](../README.md) or run with sample data.

## Build and open in Arduino IDE

1. Add the [Espressif board index](https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json) to **Additional Boards Manager URLs**, then install **esp32 by Espressif Systems**. This project targets core **3.3.13**.
2. Install **bb_captouch 1.3.1** from Library Manager and add the [Seeed_GFX2 ZIP](https://github.com/Seeed-Studio/Seeed_GFX2/archive/4e39e456754dfa35e93d43ccebd0a9a313eac413.zip) using **Sketch → Include Library → Add .ZIP Library**.
3. Open [`ESPSticky.ino`](ESPSticky/ESPSticky.ino). Select **ESP32S3 Dev Module**, **32 MB Flash**, **OPI PSRAM**, and **USB CDC On Boot → Disabled**. The Seeed display profile detects the SSD1677 or SSD2677 at startup.
4. Select the Sticky's CH343P COM port and click **Verify**. To run the sketch on the device, upload over a USB data cable. The serial monitor uses **115200 baud**.

If Windows reports paths that are too long when installing the Seeed_GFX2 ZIP, extract it into a short temporary path and copy `library.properties` and `src` into a `Seeed_GFX2` folder under your Arduino sketchbook's `libraries` directory.

Run this command from the repository root.

```powershell
arduino-cli compile --fqbn 'esp32:esp32:esp32s3:PSRAM=opi,FlashSize=32M,CDCOnBoot=default' firmware/ESPSticky
```

## Try the sample dashboard

- **Home** shows a power card beside the Home Assistant tiles. Tap the card title to choose **Auto**, **Solar**, or **Grid**. Auto switches to **Grid now** when PV production and battery power both read zero. **Solar now** shows live PV, load, and grid power above today's produced and exported kWh. **Grid now** shows live grid import above voltage and frequency, with imported kWh in the **Today** strip. Tap the battery card in either view for daily charge and discharge totals. Tap the weather condition or icon for the outlook.
- The weather section places the icon beside the divider, followed by the condition and today's forecast high and low in Celsius when available. On narrow layouts the temperatures sit below the condition. All 15 standard Home Assistant weather conditions have their own icons. In sample mode, **Settings → Weather** cycles through all icons, including light rain.
- The Home Assistant header shows **Swipe up** to expand the tiles and **Swipe down** to restore the power card. Tap either cue for the same action. The sample rooms have separate Sensors and Controls views. Swipe sideways or tap a dot to see more tiles.
- **Solar now** and **Grid now** use the same horizontal battery gauge on the right, with the state of charge printed inside. Battery power and the estimate sit below the gauge, for example `2h 34m to 90%`. With the Sticky clock set, the estimate includes the local finish time and indicates tomorrow or a date after midnight. The estimate disappears when the battery is idle or when a required reading is unavailable. The local sample uses a 10 kWh battery with an 85% target and a 15% reserve.
- **Solar** shows power flow and today's generation, load and export. The **Home battery** row in **Power flow** shows the duration and estimated finish time side by side below the label. Stop charging under **EV**, or use **Settings → Sample loads**, to see a zero-load branch disappear.
- **EV** has sample Start/Stop controls, Normal and PV Surplus modes, and a current-limit picker. Starting and stopping require a second tap in a confirmation dialog. A preset changes the limit only after **Apply limit**.
- **Settings → Display** defaults to **Fast**, which uses a fine black-and-white pattern for the weather shades and updates the changed area with partial refresh. **Gray4** uses the panel’s native grayscale and redraws the full screen. **B&W** uses partial refresh when **Settings → Battery → B&W saver** is enabled.
- **Settings → Battery → Auto standby** defaults to on. In Fast mode on battery, the Sticky deep-sleeps after 30 seconds without movement, touch, or side-button activity. The dashboard stays visible. **Sync 1 min** opens the update period picker with presets from 30 seconds to 15 minutes. Each timer wake fetches sample readings, refreshes changed pixels, and returns to sleep. A side button wakes it for interaction. USB power keeps it awake after the next scheduled or button wake.
- **Wake** is on the second Settings page beside **Sleep now**. Choose **Off**, **Motion**, or **Double tap** for automatic standby. **Off** leaves side-button and scheduled timer wake enabled. **Motion** uses the accelerometer. **Double tap** keeps the GT911 powered in gesture mode and accepts only a double tap to resume interaction. Other gestures return to standby with the same sync deadline. Double-tap wake passed three consecutive tests on battery. Its effect on battery life is still unmeasured. **Sleep now** and the Up + Down shortcut use side-button wake.
- **Settings** has two pages. Swipe left or right, or tap the dots above the bottom tabs. The first page groups Display, Battery, Rotation and Sound. The second page groups Wi-Fi, Home Assistant, and Sleep & wake. Home Assistant shows **Not paired**, **Paired (online)**, or **Paired (offline)**. Sample controls share a row when the Sticky is unpaired. Display mode, Battery Saver and orientation are saved. Four fixed angles and motion-based Auto rotation are available.
- **Settings → Sound** has separate switches for **Touch beep**, **Wake chime**, and **Sleep chime**. The descending sleep chime is on by default and plays as the sleep screen redraws. When enabled, the rising wake chime plays on a side-button or double-tap wake. Enabling a sound plays a preview.
- **Settings → Sample data → Live demo** opens Home in Fast mode and cycles simulated solar, load, battery, and EV readings every five seconds while awake. It continues on the standby timer when auto standby is active. Use the same switch to stop, or send `D1` or `D0` over USB at 115200 baud. To test standby over USB, send `S1` with Fast and Auto standby enabled. The test uses 8 seconds of idle time and a 15-second wake interval. Wake with a side button and send `S0` to end the test. Restarting also clears the USB test.
- The side buttons work as an alternative to touch. **Up/Down** moves focus and **OK** activates the focused item. Hold **Up + Down** together for two seconds to start deep sleep. Release the held buttons, then press any side button to wake. **Sleep now** is also available in Settings.
- The top bar reads the device battery from the BQ27220 gauge and the date and time from the onboard PCF8563 RTC. In landscape, the center also shows temperature and relative humidity from the Sticky's SHT40 sensor. Over USB at 115200 baud, send `Z+07:00` (using your UTC offset) to set the displayed time zone. To set the RTC itself, send the current UTC date and time in the format `T2026-12-30 12:32:00`.

## Set up Wi-Fi for the battery test

1. On a computer connected to the local network, run `python firmware/tools/sample_feed.py --bind <LAN-IPv4>` from the repository root. Use the computer's actual private IPv4 address. Use `--prefix` if the LAN uses a prefix length other than 24. The feed listens on TCP 8765 and answers same-LAN discovery on UDP 8766.
2. On the Sticky, open **Settings**, swipe left or tap the second dot, and choose **Wi-Fi setup**. Select your 2.4 GHz network and enter its password on the Sticky. **Shift**, **#+=**, and **Show** help enter a password. Choose **Hidden** to enter a network name manually.
3. Tap **Connect**. The Sticky checks the network and finds the sample feed automatically. If Wi-Fi connects before the sample feed is available, it offers **Find feed again**. Leave **Fast** and **Auto standby** enabled for the unplugged test.

The sample server returns solar, main load, backup load, battery power, battery SOC and requested EV current in an `ESPSTICKY1` CSV line. The Sticky turns off Wi-Fi after each fetch. It keeps the last readings if the endpoint or Wi-Fi is unavailable. Keep the sample server running throughout the test. The local **Live demo** switch plays the built-in cycle independently of the Wi-Fi sample feed.

If Home Assistant goes offline, the Sticky keeps its last readings. On USB it retries after 5, 15, and 30 seconds before returning to the minute schedule. Automatic standby on battery keeps the configured sync period. Wake the display or use **Retry sync** on the second Settings page to try immediately.

To log the Sticky's own battery gauge during a run, start the feed with `--battery-log <path-to-csv>`. Each request received from the Sticky records its timestamp, battery percentage, power source and whether it fetched on a standby timer wake. A missed Wi-Fi request leaves a gap in the record. Use `--access-log <path-to-log>` if you also want the HTTP access log saved to a file.

The Sticky remembers the last access point and channel across deep sleep when it received a strong signal. It gives that access point up to 2.5 seconds to connect, then falls back to a normal scan if needed. The serial log reports each completed sync's Wi-Fi join time, data fetch time and panel refresh time in milliseconds, along with the connection path and refresh mode. Use `--timing-log <path-to-csv>` to log these timings on the PC. The next normal Wi-Fi request carries the latest completed sync's timings, so the radio can turn off before the screen refresh. The timing CSV timestamp is when the report arrived at the PC. It is separate from the battery CSV.

The first hardware checks are touch alignment at all four angles, Auto rotation, partial refresh on your panel revision, and wake from each side button. [Seeed Arduino display guide](https://www.seeedstudio.com/sticky/docs/en/device-guide/arduino-basics/) · [Seeed touch and low-power guide](https://www.seeedstudio.com/sticky/docs/en/device-guide/arduino-interaction/)

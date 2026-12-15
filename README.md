# PigAlarm

Freeze-alarm and temperature monitoring system built for the **Waveshare ESP32-P4-WIFI6-Touch-LCD-5** (720 × 1280 MIPI-DSI IPS, 5-point GT911 touch, onboard ESP32-C6 Wi-Fi 6 / BLE 5 co-processor).

When a **BME280** temperature sensor drops below a touchscreen-adjustable threshold—or loses I2C connection—PigAlarm notifies:
1. **Mobile phones** via **ntfy** (HTTPS POST with urgent priority)
2. **Ham radio** via **BLE Nordic UART Service (NUS)** to a **Blowfang** UV-5R Mini HT, which relays each alert as a low-power 440.850 MHz FSK packet to a UV-K6 that strobes its flashlight and wheeks like a guinea pig (see [docs/RADIO_RELAY.md](docs/RADIO_RELAY.md); a 2 m cross-band repeater stage comes next)

Internally, all measurements, thresholds, trend buffers, NVS storage, and BLE commands use **MKS units** (`°C`, `Pa`, `% RH`). A lower-left touchscreen toggle switches the UI between **°C (MKS)** and **°F (Freedom Units)**:
- Tap the **Eagle** icon (shown in `°C` mode) to switch to **°F (Freedom Units)**
- Tap the **Globe** icon (shown in `°F` mode) to return to **°C**

## Features

- **BME280 Monitoring (`I2C Port 1`):** Forced-mode sampling to minimize self-heating, full Bosch compensation formulas, chip-ID verification on every poll, automatic I2C bus recovery, and `SENSOR_FAULT` alarming after consecutive misses.
- **Alert State Machine:** Configurable threshold (default 65 °F, persisted in NVS), clear hysteresis, periodic re-alerts while active, **Silence** toggle, and a **Test Alert** button.
- **720 × 1280 LVGL v9 Dashboard:** Live status badges (`Wi-Fi`, `BLE HT`, `BME280`), large temperature/humidity/pressure card, rolling 120-sample trend chart with threshold line, `-`/`+` threshold controls, lower-left Eagle/Globe unit toggle, and lower-right **Settings** button.
- **Settings Screen:** Backlight brightness (10-100 %), screen saver (1, 2, 5 or 10 min, or never; default 2 min) and °C/°F. Each change is saved in NVS at once and kept through restarts and firmware updates (the `nvs` partition sits after the app, outside the merged image). Defaults: `CONFIG_PIGALARM_BRIGHTNESS_PCT`, `CONFIG_PIGALARM_SCREENSAVER_SEC`, `CONFIG_PIGALARM_DEFAULT_UNIT_FREEDOM`. The boot log's `Loaded settings:` line shows them with a boot counter.
- **Screen Saver:** After the idle time the backlight turns off and the screen goes black. A tap wakes it and doesn't press the button under your finger. An active, unsilenced alarm or any new alert wakes the screen and keeps it on.
- **BLE NUS Client:** Connects to Blowfang's Nordic UART Service (`6E400001-...`). See [docs/BLE_PROTOCOL.md](docs/BLE_PROTOCOL.md).
- **Radio Relay (`blowfang/`):** The UV-5R Mini's NUS-to-70 cm relay module and the K6's alert receiver, built inside a [blowfang](https://github.com/baitisj/blowfang) checkout. See [docs/RADIO_RELAY.md](docs/RADIO_RELAY.md).

## Hardware Wiring (BME280)

Connect the BME280 to **I2C Port 1** on the 40-pin expansion header (kept separate from the onboard GT911 touch & ES8311 audio I2C bus on `GPIO7`/`GPIO8` so a sensor cable fault cannot freeze the touchscreen):

| BME280 Pin | 40-pin header pin | Signal (default Kconfig) |
| --- | --- | --- |
| `VCC` | 18 | `3V3` |
| `GND` | 19 | `GND` |
| `SCL` | 15 | `GPIO21` (`CONFIG_PIGALARM_BME280_SCL_GPIO`) |
| `SDA` | 17 | `GPIO22` (`CONFIG_PIGALARM_BME280_SDA_GPIO`) |
| `SDO` | to `GND` or `3V3` | `0x76` (GND) or `0x77` (3V3) |

Pin numbers are from the header pinout in [Waveshare's wiki](https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-5). Holding the board so the header's silkscreen reads `3V3 SDA SCL 2` along the top row: even pins are the top row (pin 2 = `3V3` at the left), odd pins are the bottom row (pin 1 = `5V` at the lower left), and pin 40 (`GND`) is at the upper right. So `SCL` and `SDA` go to the bottom row's 8th and 9th pins from the left, `GND` to the bottom row's 3rd or 10th, and `VCC` to the top row's 1st or 9th. GPIO20 isn't broken out on this board.

The header's own `SDA`/`SCL` pins (4 and 6) are GPIO7/GPIO8, the onboard bus shared with the GT911 touch controller and the ES8311/ES7210 audio chips. PigAlarm keeps the sensor off that bus on purpose, so a bad sensor cable can't freeze the touchscreen.

## Build & Flash (ESP-IDF v5.4+)

1. Activate your ESP-IDF environment (v5.5.x recommended).
2. Configure Wi-Fi, ntfy topic/token, BME280 pins, and BLE target name:
   ```bash
   profile=rev3_x   # Use rev1_3 only if your ESP32-P4 silicon is rev1.x
   idf.py -B "build/$profile" \
     -D "SDKCONFIG=$PWD/build/$profile/sdkconfig" \
     -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.$profile" \
     menuconfig
   ```
   Navigate to **PigAlarm Configuration** and set:
   - **Wi-Fi SSID / Password**
   - **ntfy Server Base URL / Topic / optional Bearer Token**
   - **BME280 I2C GPIOs & Address** (if different from SDA `GPIO22`, SCL `GPIO21`, `0x76`)
3. Build, flash, and monitor:
   ```bash
   idf.py -B "build/$profile" \
     -D "SDKCONFIG=$PWD/build/$profile/sdkconfig" \
     -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.$profile" \
     build
   idf.py -B "build/$profile" -p /dev/ttyUSB0 flash monitor
   ```

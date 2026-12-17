# PigAlarm

Freeze-alarm and temperature monitoring system built for the **Waveshare ESP32-P4-WIFI6-Touch-LCD-5** (720 × 1280 MIPI-DSI IPS, 5-point GT911 touch, onboard ESP32-C6 Wi-Fi 6 / BLE 5 co-processor).

When a **BME280** temperature sensor drops below a touchscreen-adjustable threshold—or loses I2C connection—PigAlarm notifies:
1. **Mobile phones** via **ntfy** (HTTPS, urgent priority for alarms; see [Phone alerts](#phone-alerts-ntfy))
2. **Ham radio** via **BLE Nordic UART Service (NUS)** to a **Blowfang** UV-5R Mini HT, which relays each alert as a low-power 440.850 MHz FSK packet to a UV-K6 that strobes its flashlight and wheeks like a guinea pig (see [docs/RADIO_RELAY.md](docs/RADIO_RELAY.md); a 2 m cross-band repeater stage comes next)

Internally, all measurements, thresholds, trend buffers, NVS storage, and BLE commands use **MKS units** (`°C`, `Pa`, `% RH`). A lower-left touchscreen toggle switches the UI between **°C (MKS)** and **°F (Freedom Units)**:
- Tap the **Eagle** icon (shown in `°C` mode) to switch to **°F (Freedom Units)**
- Tap the **Globe** icon (shown in `°F` mode) to return to **°C**

## Features

- **BME280 Monitoring (`I2C Port 1`):** Forced-mode sampling to minimize self-heating, full Bosch compensation formulas, chip-ID verification on every poll, a BMP280 accepted too (chip ID `0x58`: temperature and pressure, no humidity; many HW-611 breakouts sold as BME280 carry one), automatic I2C bus recovery, and `SENSOR_FAULT` alarming after consecutive misses.
- **Alert State Machine:** Configurable threshold (default 65 °F, persisted in NVS), clear hysteresis, periodic re-alerts while active, **Silence** toggle, and a **Test Alert** button.
- **720 × 1280 LVGL v9 Dashboard:** Live status badges (`Wi-Fi`, `BLE HT`, `BME280`), large temperature/humidity/pressure card, a temperature graph over the last 24 h, 6 h or 1 h (tap it to switch) with the threshold line and clock times on its axis (date above midnight; relative "-6h ... now" until the clock is set), the date and time between the buttons, `-`/`+` threshold controls, lower-left Eagle/Globe unit toggle, and lower-right **Settings** button.
- **Settings Screen:** Backlight brightness (10-100 %), screen saver (1, 2, 5 or 10 min, or never; default 2 min), °C/°F, and how often an active alarm repeats (30 s to 20 min; default 15 min). Each change is saved in NVS at once and kept through restarts and firmware updates (the `nvs` partition sits after the app, outside the merged image). Defaults: `CONFIG_PIGALARM_BRIGHTNESS_PCT`, `CONFIG_PIGALARM_SCREENSAVER_SEC`, `CONFIG_PIGALARM_DEFAULT_UNIT_FREEDOM`. The boot log's `Loaded settings:` line shows them with a boot counter.
- **Wi-Fi (Settings, Wi-Fi):** An on/off switch, networks nearby (signal bars, padlock, tap to join; the password is typed on a large on-screen keyboard), joining a hidden network by name, up to 8 saved networks (most recent first, joined by themselves at boot and after a drop, retrying every 15 s to 5 min; **FORGET** asks twice), and the connection's details (IP, router, DNS, signal, channel, security, MAC). Saved networks and passwords are kept in NVS only (namespace `wifi_mgr`), never logged or shown. The dashboard's `Wi-Fi` badge is green when connected, red when on but not connected, grey when off; tapping it opens the page. Code: `main/wifi_manager.c`, `main/ui_network.c`. Other code waits for Wi-Fi with `wifi_manager_wait_connected()` or checks `wifi_manager_is_connected()`.
- **Clock (Settings, Date & Time):** Network time (SNTP, `pool.ntp.org` by default, asked when Wi-Fi joins and then hourly), a time zone (US zones, UTC and a few others; default Pacific), 12 or 24 hour clock, and the time server, all saved in NVS (namespace `net_time`). The board has no clock battery, so after a power cut the time returns with Wi-Fi. Code: `main/net_time.c`, `main/ui_time.c`.
- **Screen Saver:** After the idle time the backlight turns off and the screen goes black. A tap wakes it and doesn't press the button under your finger. An active, unsilenced alarm or any new alert wakes the screen and keeps it on.
- **Phone Alerts (ntfy):** The K6's alerts (low temperature, sensor fault, cleared, test, repeater battery low and OK) also go to phones subscribed to PigAlarm's ntfy topic, held while Wi-Fi is down. See [Phone alerts](#phone-alerts-ntfy).
- **Screen Mirror (web):** The screen in a web browser on the same Wi-Fi, at `http://P4-ADDRESS/` (the boot log prints it), with taps and drags sent back as touches. The page polls the screen as changed 40 × 40 tiles of run-length-coded RGB565 ([main/mirror_codec.h](main/mirror_codec.h)), copied from LVGL's flush into a 1.8 MB PSRAM shadow frame only while someone watches (nothing is copied 30 s after the last viewer leaves). On by default (`CONFIG_PIGALARM_MIRROR_DEFAULT_ON`), no password until one is set (any user name); both saved in NVS and set on the touchscreen (Settings > Mirror: on/off switch, the address, SET PASSWORD on the on-screen keyboard, REMOVE) or over the bench console (`pig mirror ...`).
- **BLE NUS Client:** Connects to Blowfang's Nordic UART Service (`6E400001-...`). See [docs/BLE_PROTOCOL.md](docs/BLE_PROTOCOL.md).
- **Radio Relay (`blowfang/`):** The UV-5R Mini's NUS-to-70 cm relay module and the K6's alert receiver, built inside a [blowfang](https://github.com/baitisj/blowfang) checkout. See [docs/RADIO_RELAY.md](docs/RADIO_RELAY.md).

## Hardware Wiring (BME280)

Connect the BME280 to **I2C Port 1** on the 40-pin expansion header (kept separate from the onboard GT911 touch & ES8311 audio I2C bus on `GPIO7`/`GPIO8` so a sensor cable fault cannot freeze the touchscreen):

The sensor's four wires go on four pins in a row, so one 4-pin connector fits (default Kconfig):

| BME280 Pin | 40-pin header pin | Signal |
| --- | --- | --- |
| `VCC` | 18 | `3V3` |
| `GND` | 20 | `GPIO29`, held low by the firmware (`CONFIG_PIGALARM_BME280_GND_GPIO`) |
| `SCL` | 22 | `GPIO30` (`CONFIG_PIGALARM_BME280_SCL_GPIO`) |
| `SDA` | 24 | `GPIO31` (`CONFIG_PIGALARM_BME280_SDA_GPIO`) |
| `SDO` | (on the breakout) to `GND` or `3V3` | `0x76` (GND) or `0x77` (3V3) |

The bus runs at 10 kHz (`CONFIG_PIGALARM_BME280_I2C_HZ`) so long sensor wires work, with three tries and a 1 s timeout per transfer.

Pin numbers are from the header pinout in [Waveshare's wiki](https://docs.waveshare.com/ESP32-P4-WIFI6-Touch-LCD-5). The top row's silkscreen reads `3V3 SDA SCL 2 ...` from the left (even pins, pin 2 at the left; pin 1 = `5V` is at the lower left), and further along it reads `3V3 29 30 31 GND` (pins 18 to 26). The sensor plugs into the first four of those, so its ground comes from GPIO29; a BME280 draws about 1 mA, well within a GPIO's drive. To use the real `GND` (pin 26) instead, run a separate wire there and set `CONFIG_PIGALARM_BME280_GND_GPIO` to -1. GPIO29-31 aren't strapping pins and the Waveshare BSP doesn't use them. GPIO20 isn't broken out on this board.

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
   - **Wi-Fi SSID / Password** (optional: networks are normally joined on the touchscreen; one named here is added once on the first boot. Don't commit a real one.)
   - **ntfy Server Base URL** (leave the topic and token empty: the topic is made on first
     boot and both are set on the PHONE ALERTS screen, never committed)
   - **BME280 I2C GPIOs & Address** (if different from SDA `GPIO22`, SCL `GPIO21`, `0x76`)
3. Build, flash, and monitor:
   ```bash
   idf.py -B "build/$profile" \
     -D "SDKCONFIG=$PWD/build/$profile/sdkconfig" \
     -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.$profile" \
     build
   idf.py -B "build/$profile" -p /dev/ttyUSB0 flash monitor
   ```

## Phone alerts (ntfy)

Every alert that goes to the K6 is also published to an [ntfy](https://ntfy.sh) topic, so phones
with the ntfy app (Android, iPhone) get it as a push notification:

| Alert | Title | Priority | Tags (emoji) |
|---|---|---|---|
| Low temperature | PigAlarm: LOW TEMPERATURE | 5 (urgent) | pig, rotating_light, snowflake |
| Sensor lost | PigAlarm: BME280 SENSOR LOST | 5 (urgent) | pig, warning, electric_plug |
| Repeater battery low | PigAlarm: REPEATER BATTERY LOW | 4 (high) | pig, battery, warning |
| Test (touchscreen) | PigAlarm: Test Alert | 4 (high) | pig, radio, bell |
| Cleared | PigAlarm: Condition Cleared | 3 | pig, white_check_mark |
| Battery OK | PigAlarm: Repeater battery OK | 3 | pig, battery, white_check_mark |

- **Setting up:** Settings, then **PHONE ALERTS**. On first boot the P4 makes up a hard-to-guess
  topic (`pigalarm-` and 16 random characters) and shows it with a QR code: scan it on each phone
  and subscribe in the ntfy app. Anyone who knows a topic on ntfy.sh can read it, so the real
  topic and any access token live only in the P4's NVS, never in this public repository or a
  bench job. The screen also has an on/off switch, the server (default `https://ntfy.sh`, or a
  self-hosted one), the topic, an optional access token (sent as `Authorization: Bearer`), **NEW
  TOPIC** (two taps; phones must subscribe again) and **SEND TEST**.
- **Offline:** messages wait in a queue of 16 while Wi-Fi is down and go out when it is back,
  each saying how long it was held. A re-alert replaces a waiting message for the same alarm.
  Full, the oldest message below urgent is dropped first.
- **Retries:** no answer, HTTP 429 or 5xx: tried again after 5 s, doubling to 5 min (at least
  60 s after a 429). Any other 4xx (bad topic, token refused) is dropped and shown on the screen.
- **Rate:** ntfy.sh allows 250 messages a day, so re-alerts of one alarm go to phones at most
  every 5 minutes (`NTFY_REALERT_MIN_S`), whatever the radio's repeat interval.
- Messages are JSON posted to the server's root URL (`main/ntfy_msg.c`, tested on the PC by
  `test/host/ntfy_msg_test.c`); Wi-Fi itself is `main/wifi_manager.c`.

## Bench console (settings over the serial port)

The console UART (115200 baud, the board's USB serial) takes these lines, ended by Enter:

- `pig show`: prints the settings (threshold, hysteresis, re-alert interval, boot count), then the
  screen: `on` or `saver` (backlight off), seconds since the last touch or wake, the screen-saver
  time, brightness and unit. An active, unsilenced alarm keeps the screen on and its idle time at 0
- `pig thresh C`: sets the alarm threshold in degrees C (-40.0 to 60.0), e.g. `pig thresh 12.5`,
  saved like a change from the touchscreen
- `pig ntfy`: phone alerts: on or off, server, topic (masked, as bench logs can be public), token
  set or not, Wi-Fi, messages waiting, sent, last HTTP status. `pig ntfy on` / `off`,
  `pig ntfy test`, `pig ntfy url URL`, `pig ntfy topic T` (`topic new` for a random one) and
  `pig ntfy token T` (`-` clears) change them. Bench jobs sit on a public branch: set a real topic
  or token on the touchscreen, not through a job
- `pig wifi on` / `pig wifi off`: the Wi-Fi switch; `pig wifi scan`: lists the networks nearby
  (signal, channel, open or not, saved). `pig show` also prints a `wifi:` line (state, network,
  IP, signal, saved count), a `clock:` line (local time, zone, synced) and a `heap:` line (internal
  RAM free now, lowest since boot, largest block; PSRAM free; where LVGL allocates). There is no join command:
  passwords are typed on the touchscreen only, so they never pass through bench logs
- `pig mirror`: the screen mirror's state (on/off, password set or not, its address, viewers);
  `pig mirror on` / `pig mirror off` turn it on or off, `pig mirror pass WORD` sets the password the
  browser asks for and `pig mirror nopass` removes it (all saved)
- `pig state`: sends the current state once over Bluetooth only (ALERT, FAULT, or CLEAR with the
  last reading), for a K6 that missed a CLEAR

The bench runner sends them with an `esp32.console` step's `send` list (blowfang `docs/bench-runner.md`).

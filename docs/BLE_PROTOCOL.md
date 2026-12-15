# Blowfang BLE Nordic UART Service (NUS) Protocol

PigAlarm connects as a **BLE GATT Central** (NimBLE over ESP-Hosted on the onboard ESP32-C6) to a **Blowfang** UV-5R Mini acting as a **BLE GATT Peripheral** exposing the standard Nordic UART Service (NUS).

## GATT UUIDs

| Attribute | 128-bit UUID | Direction |
| --- | --- | --- |
| NUS Service | `6E400001-B5A3-F393-E0A9-E50E24DCCA9E` | Advertised by Blowfang |
| NUS RX Characteristic | `6E400002-B5A3-F393-E0A9-E50E24DCCA9E` | PigAlarm → Blowfang (`Write` or `Write Without Response`) |
| NUS TX Characteristic | `6E400003-B5A3-F393-E0A9-E50E24DCCA9E` | Blowfang → PigAlarm (`Notify`, optional) |

PigAlarm matches peers advertising either the NUS 128-bit Service UUID or a local name starting with `CONFIG_PIGALARM_BLE_TARGET_NAME` (default: `Blowfang`).

## Line Protocol (MKS Units)

All commands are ASCII, newline-terminated (`\n`), and always use **MKS (°C)** values:

| Command | Meaning | Suggested Blowfang Action |
| --- | --- | --- |
| `ALERT TEMP=1.20 THRESH=2.00\n` | Temperature dropped to/below threshold (or periodic re-alert) | Key 70 cm PTT → cross-band 2 m repeater, send slow-FSK freeze-alarm frame + CW ID |
| `FAULT BME280_LOST\n` | BME280 I2C sensor disconnected / unresponsive | Key 70 cm PTT, send slow-FSK sensor-fault frame + CW ID |
| `CLEAR TEMP=3.40\n` | Alarm condition cleared (sensor healthy & above hysteresis) | Optional: send slow-FSK all-clear frame + CW ID |
| `TEST TEMP=21.50\n` | Manual "Test Alert" pressed on touchscreen | Key 70 cm PTT, send slow-FSK test frame + CW ID |

## Cross-Band 2 m Slow-FSK Notes

- **TX Lead-in:** Transmit ~500–1000 ms of carrier (with CTCSS if required) + alternating `1010` preamble before the sync word so the 50 W cross-band repeater's squelch/CTCSS and TX turnaround do not clip the start of the frame.
- **Audio Tones:** Keep mark/space tones comfortably inside the FM voice passband (e.g., 1200 Hz / 2200 Hz or 800 Hz / 1600 Hz) to avoid CTCSS high-pass attenuation and pre-emphasis roll-off.
- **Part 97 ID:** Append a short CW callsign ID using the same tone generator at the end of each transmission.

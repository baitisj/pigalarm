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

All commands are ASCII, newline-terminated (`\n`), and always use **MKS (°C)** values. `TEMP=NA` means the P4 has no sensor reading. The trailing `U=F` or `U=C` is the unit chosen on the P4's touchscreen, so the K6 can show the same one; it never changes the values. Receivers ignore trailing fields they don't know. The longest line, `ALERT TEMP=-12.34 THRESH=-10.00 U=F`, is 35 characters, which fits one minilink packet after `PIG `.

| Command | Meaning | What the Mini (`blowfang/mini/pignus.c`) does |
| --- | --- | --- |
| `ALERT TEMP=1.20 THRESH=2.00 U=F\n` | Temperature dropped to/below threshold (or periodic re-alert) | Sends `PIG ALERT ...` on 440.850; the K6 shows TOO COLD with the temperature, and strobes and wheeks until `*` is held 3 s and then `#` is held 3 s |
| `FAULT BME280_LOST\n` | BME280 I2C sensor disconnected / unresponsive | Sends `PIG FAULT ...`; the K6 rings until `*` then `#` are held 3 s each |
| `CLEAR TEMP=3.40 U=F\n` | Alarm condition cleared (sensor healthy & above hysteresis) | Sends `PIG CLEAR ...`; the K6 chirps once |
| `TEST TEMP=21.50 U=F\n` | Manual "Test Alert" pressed on touchscreen | Sends `PIG TEST ...`; the K6 shows TEST with the temperature and rings until `*` then `#` are held 3 s each |
| `HB TEMP=21.50 U=F R=900\n` | Heartbeat: every 60 s while the link is up, and once right after NUS discovery. `R` is the alarm repeat interval in seconds (30 to 1200), set on the P4's Settings screen | Nothing on air. Any line from the P4 resets the Mini's 2-minute watchdog; after 120 s of silence it sends `PIG LOST BT` (and again every `R` seconds from the last heartbeat, 900 if none, while the outage lasts), which the K6 rings until `*` then `#` are held 3 s each; `PIG LINK OK` once the P4 is back, which the K6 chirps once |

## Replies from the Mini (NUS TX notifications)

If the P4 enables notifications on `6E400003-...`, the Mini answers each line:

| Line | Meaning |
| --- | --- |
| `TX q=01 PIG ALERT TEMP=1.20 THRESH=2.00` | An over begins (`q` is the packet's sequence number) |
| `TX OK q=01` | It went out, ending in AG7EW in Morse |
| `TX ERR q=01 r=-2` | -2: the channel stayed busy for 15 s. -3: the image refused to key (battery, band). -4: stopped |
| `RX D q=05 ...` | A link packet was heard on 440.850 |
| `ERR NOT RELAYED` | The line was not a PigAlarm alert, so nothing was sent |

The P4 doesn't subscribe to these yet. They're there for bench work (nRF Connect, hamlet) and for a later P4 change.

## On the Air

See [RADIO_RELAY.md](RADIO_RELAY.md): 440.850 MHz, the chips' own FSK at 1200 baud
(blowfang's 70 cm link packet), about 3 kHz deviation, the Mini at power step 0, and every over
ending in AG7EW in Morse. The lead-in and the CW ID follow the spec below. The modulation is
direct FSK rather than the spec's voice-band audio tones (Jeff's choice for stage 1,
2026-12-15). Tones remain the plan for the 2 m cross-band repeater.

## Cross-Band 2 m Slow-FSK Notes (Gemini's spec)

- **TX Lead-in:** Transmit ~500–1000 ms of carrier (with CTCSS if required) + alternating `1010` preamble before the sync word so the 50 W cross-band repeater's squelch/CTCSS and TX turnaround do not clip the start of the frame.
- **Audio Tones:** Keep mark/space tones comfortably inside the FM voice passband (e.g., 1200 Hz / 2200 Hz or 800 Hz / 1600 Hz) to avoid CTCSS high-pass attenuation and pre-emphasis roll-off.
- **Part 97 ID:** Append a short CW callsign ID using the same tone generator at the end of each transmission.

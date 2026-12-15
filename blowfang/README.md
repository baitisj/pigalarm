# Blowfang UV-5R Mini BLE NUS RAM Module

Drop-in **Level-5 (`api->bt`)** RAM module for [baitisj/blowfang](https://github.com/baitisj/blowfang) on the **Baofeng UV-5R Mini** (`5RMINI NRFB`, system image 8+).

## Why Level 5 (`api->bt`)?

Just like Blowfang's `radios/uv5rmini/mod/kbdimg.c`, `nusimg.c` uses the dual-mode Bluetooth controller already resident in `system/bt.c` instead of bundling the 51 KB `btctrler.a` archive inside the RAM module. All 9 required LE peripheral symbols (`ll_hci_adv_*`, `ll_hci_disconnect`, `ll_hci_private_free_dma_rx`, etc.) are already exported by `system/bt.c`, leaving almost the entire RAM arena free for the slow-FSK transmitter/receiver.

## PigAlarm Relay (Mini → 70 cm → K6)

`mini/pignus.c` is the slow-FSK app the section below sketches: built `--level 5` around `nusimg.c`, it sends each PigAlarm line as a low-power 440.850 MHz link packet, and `k6/pigrx.c` on a UV-K6 strobes the flashlight and wheeks. `./install.sh BLOWFANG_DIR` copies everything into a blowfang checkout, and `host/run_tests.sh BLOWFANG_DIR` runs every test. See [../docs/RADIO_RELAY.md](../docs/RADIO_RELAY.md).

## Files

- `bt_nus.h` — Clean C API (`bt_nus_connected()`, `bt_nus_pop_line()`, `bt_nus_send()`) for combining NUS with another RAM app (such as the slow-FSK alert module) via `-D BT_APP`.
- `nusimg.c` — Level-5 BLE Nordic UART Service (`6E400001-B5A3-F393-E0A9-E50E24DCCA9E`) GATT server, 20-byte MTU line reassembler, and standalone echo/LCD test mode.
- `nus_host.c` — PC host unit test verifying NimBLE discovery, multi-chunk `>20`-byte commands, notifications, and disconnect/re-advertising.
- `mini/pignus.c` — the Mini's PigAlarm relay (NUS lines → `mod/link.h` overs at pa 0, AG7EW in Morse).
- `k6/pigrx.c` — the K6's receiver: flashlight strobe and synthesized wheeks; `-D PIG_HZ` for 2 m later.
- `pigmsg.h`, `wheek.h` — the alert's packet data, and the guinea pig synthesizer.
- `host/`, `tests/`, `tools/pig_kiss.py` — host tests, the K6 emulator test, a bench sender for the Pluto's KISS port.

## Building for UV-5R Mini (inside `baitisj/blowfang`)

Copy `bt_nus.h` and `nusimg.c` into `radios/uv5rmini/mod/` and build with `mini_mod.py`:

```bash
cd radios/uv5rmini
python3 tools/mini_mod.py build --level 5 mod/nusimg.c
```

## Integrating with the Slow-FSK Module (`-D BT_APP`)

In your slow-FSK RAM module (built with `--level 5` so you have both `api->bt` and `api->tx_on`):

```c
#define BT_APP 1
#include "bt_nus.h"
#include "nusimg.c"

int bt_app_start(const mm_api_t *api) {
  /* Tune 70 cm cross-band input frequency, init FSK state */
  return 0;
}

int bt_app_poll(uint32_t now_ms) {
  char line[BT_NUS_LINE_MAX];
  if (bt_nus_pop_line(line, sizeof line) > 0) {
    /* Parse: "ALERT TEMP=...", "FAULT BME280_LOST", "CLEAR TEMP=...", "TEST TEMP=..." */
    /* Kick off non-blocking slow-FSK TX state machine, then: */
    bt_nus_send("TX OK\n");
  }
  /* Step slow-FSK TX/RX state machine (keep each poll < ~50 ms while BLE is connected) */
  return 0;
}

void bt_app_end(void) {
  /* Key down if transmitting */
}
```

## Running the PC Host Test

```bash
gcc -std=c11 -Wall -Werror -D NUS_HOST \
  -I /path/to/blowfang/radios/uv5rmini/mod \
  blowfang/nus_host.c -o /tmp/nus_host && /tmp/nus_host
```

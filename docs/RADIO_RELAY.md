# Radio relay: PigAlarm → UV-5R Mini → 70 cm FSK → K6

Stage 1 of getting a PigAlarm alert onto a handheld radio (Jeff, 2026-12-15). When the
greenhouse gets too cold, a Baofeng UV-K6 on the 70 cm data link strobes its flashlight and
wheeks like a guinea pig.

```
ESP32-P4 PigAlarm ──BLE NUS──▶ UV-5R Mini ──440.850 MHz, 1200 Bd FSK, pa 0──▶ UV-K6
 (main/, unchanged)            blowfang/mini/pignus.c                         blowfang/k6/pigrx.c
 "ALERT TEMP=1.20 ..."         "PIG ALERT TEMP=1.20 ..." + AG7EW in Morse     flashlight + wheeks
```

Everything radio-side builds inside a [blowfang](https://github.com/baitisj/blowfang)
checkout, against that repository's existing 70 cm link (`c/k6/mod/minilink.h`,
`radios/uv5rmini/mod/link.h`). `blowfang/install.sh BLOWFANG_DIR` copies the files into place.

## The pieces

| File | Runs on | What it does |
| --- | --- | --- |
| `main/ble_nus_client.c` (existing) | ESP32-P4 | Connects to the Mini as a NUS central and writes `ALERT` / `FAULT` / `CLEAR` / `TEST` lines (docs/BLE_PROTOCOL.md). No change was needed. |
| `blowfang/nusimg.c`, `bt_nus.h` (Gemini's) | Mini | NUS GATT server on image 8's own Bluetooth controller (module level 5). |
| `blowfang/mini/pignus.c` | Mini | `nusimg.c` with `-D BT_APP`: each alert line goes out as one link over. 8.8 KB module. |
| `blowfang/pigmsg.h` | Mini, K6 | The packet's data: `PIG ` and the line, upper case, at most 40 bytes. |
| `blowfang/k6/pigrx.c` | K6 | Listens for 10 minutes (`PIG_SECONDS`), and on an alert strobes the flashlight and plays the wheeks. 4.7 KB module, receive only (the bench's armed build, `PIG_ARM`, keys once for its cue). |
| `blowfang/wheek.h` | K6, PC | The guinea pig synthesizer. |
| `blowfang/tools/pig_kiss.py` | bench | Sends a test alert through any KISS modem port (the Pluto's `tnc`). |

## On the air

- **Frequency:** 440.850 MHz (minilink.h `ML_HZ`), the frequency the K6 pager and the Mini's
  link already use.
- **Modulation:** the chips' own FSK modems, PHY D: plain 2-FSK at **1200 baud** (Jeff,
  2026-12-15, for margin; PR 1 used minilink's 2400). A packet is 64 bytes (magic, type,
  sequence, length, 40 data bytes, the call sign, CRC-16), PN9-whitened, behind 64 bytes of
  preamble and the sync word `07 6B 3E 36`. The settings are ones blowfang measured on these
  radios: the Mini sends and receives 1200 Bd with REG_72 `3065` (docs/uv5rmini-characteristics.md,
  12-08), and the K6 reads it with the pager's D/1200 recipe, REG_58 `00E1` (docs/k6-fsk24.md).
- **Deviation:** the Mini sends at REG_70 gain 0x40, about 3 kHz (95 % of samples under
  2.96 kHz, 99 % of the power in 7.3 kHz), which fits a 12.5 kHz channel. PR 1 used the link's
  0x60 gain, which reads 5.7 kHz. An over takes about 5.5 s: a 0.5 s lead, the packet twice at
  0.9 s each, then the Morse ID.
- **Against Gemini's spec:** the spec (docs/BLE_PROTOCOL.md) asks for audio tones in the voice
  passband (AFSK) so the signal survives a cross-band repeater. Jeff chose direct chip FSK at
  1200 Bd for stage 1. AFSK is still the likely answer for stage 2.
- **Power:** the Mini keys at power step 0 (`PIG_PA`), with the amplifier and transmit
  switches off, so only the BK4829's own leak goes out. That covers a bench or a room. Raise it
  with `-D PIG_PA=n` once the K6 or the repeater is further away (the image clamps it to the
  stock LOW power's bias).
- **Station ID (97.119):** each over (link.h's) is half a second of clear channel, a 500 ms
  lead, the packet twice, then **AG7EW in Morse** on the tone generator, all inside the image's
  10 s key-up. The Mini sends only on an alert, so every transmission IDs at its end and none
  comes near 10 minutes. The data is plain ASCII with the call sign in it too, so nothing
  obscures the message (97.113).
- **Third-party traffic:** the alerts are Jeff's own station telemetry to Jeff's own radio.

## The K6's ring

| Kind | Ring (`W` wheek, `L` long wheek, `C` soft chirp, `_` 100 ms, `\|` 500 ms) | Length |
| --- | --- | --- |
| ALERT | `WW_L\|WW_L\|WW_L` | 4.5 s |
| FAULT | `W_W_W\|W_W_W` | 3 s |
| TEST | `W_L` | 0.9 s |
| CLEAR | `C_C` | 0.3 s |

The flashlight (PB7) strobes at about 8 Hz for the whole ring, and the green LED stays lit.
Pressing a key silences the ring. Each over carries its packet twice, and the second copy (same
sequence number) does not ring again. Every ring can be changed at build time
(`-D PIG_RING_ALERT='"WW_L"'`).

The wheek sweeps from about 1.1 kHz up to 2.9 kHz in a quarter second, with its 2nd harmonic,
a 28 Hz vibrato of about 3 %, a little breath noise at the start, and a short fall at the end.
It plays through midi.c's audio path (TIM1_CH4 PWM on PA11 at 16 kHz samples, PB2 the
amplifier, the FD6818's AF muted while it plays), and everything is put back afterwards. To hear
it, `blowfang/host/run_tests.sh` writes `build/wheek.wav`, sample for sample what the K6 plays.

## Moving the K6 to 2 m (stage 2)

`pigrx.c` listens on `PIG_HZ`. When that isn't the pager's own frequency, it tunes there for as
long as it runs (`-D PIG_HZ=145550000u`), and the radio goes back to 440.850 when it returns.
The Mini stays on 440.850 as the repeater's input.

Before relying on it, measure one thing: 1200 baud chip FSK has to survive the repeater's FM
audio path (its de-emphasis and pre-emphasis, the 300 Hz high-pass behind CTCSS, and the hang
time). If it doesn't, the fallback is AFSK in the voice passband (1200/2200 Hz). The K6's IF
softmodem (blowfang docs/k6-if-modem.md) already decodes that, so the change would stay in the
two modules.

## Testing

`blowfang/host/run_tests.sh BLOWFANG_DIR` runs everything that needs no radio. CI runs the
same thing (`.github/workflows/radio-relay.yml`) against a pinned blowfang commit:

1. `host/pig_host.c`: the payload rules and the wheek (length, peak, an upward pitch sweep), and
   it writes the preview WAV.
2. `nus_host.c` (Gemini's): the NUS GATT server against the P4's NimBLE discovery.
3. `host/pignus_host.c`: the Mini module against a model of the image and the BK4829
   transmitter. It checks that an ALERT line becomes one over at pa 0, the packet twice
   (decoded with minilink.h's own `ml_open`), AG7EW in Morse, only modem and tone registers
   written while keyed, `TX OK` back to the P4, other lines refused, overs in order, a busy
   channel (`r=-2`) and a refused key-up (`r=-3`).
4. `tests/test_k6_pigrx.py`: the K6 module on blowfang's emulated Cortex-M0 with its FSK modem
   and TIM1 models. It checks that the ring plays, the pitch sweeps up, the flashlight strobes
   and goes dark, everything is restored, copies are not rung twice, other packets are ignored,
   either byte order and inverted bits are read, a key silences the ring, a held key ends the
   module, 2 m tunes, and it runs on an image without a screen or LED.
5. With `PI32V2_BIN` set, the Mini module is built by blowfang's `mini_mod.py` with the pinned
   pi32v2-llvm, which also runs its check for the compiler's known faults.

### On the bench

#### The K6 alone (passed 2026-12-14)

Bench report in the project folder: `radio-relay/bench/2026-12-14-pigrx-1200-k6.md`.

- Decode, hands-free with the cable in: `mod.run` of `pigrx` on the K6 (the runner builds and
  signs it from a blowfang branch with these files, named as `sources_commit`), then a
  `pluto send` of an alert WAV made with blowfang's `pluto_minilink.over_track` at 1200 baud.
  The K6 read 3 of 3 overs, down to r=-93. (The runner has no step that writes text to a
  `pluto tnc` port, so `pig_kiss.py` is for a hamlet shell.)
- The flashlight and the wheek need the cable out (the cable mutes the speaker): the armed
  build, `mod.run` with `PIG_ARM=1`. The K6 shows `PIGALARM / ARMED / PULL CABLE / THEN ANY
  KEY`; on the key it sends AG7EW in Morse, and a `pluto cue` step (`--min-peak 45 --max-s 5`:
  other signals use 440.850) sends the alert when it hears it. The K6 then listens
  `PIG_SECONDS` (10 minutes) from the go. Leave `PIG_ARM_DTMF` off (its default): a DTMF go
  can come before the cable is out. The cue is weak with the cable out (ADC peak about 67), so
  `pluto cue` can miss it if the Pluto's stub antenna moves; the 10 minutes leave time to send
  the alert by hand instead.

#### The Mini's Bluetooth and transmitter, and the chain into the K6 (2026-12-15)

All through hamlet's bench runner (jobs and results on blowfang's `claude/bench-jobs` branch), with
nobody's hands, on 440.850, AG7EW in Morse on every over. The Mini's module goes over its cable as a
RAM module (`mini.system` `"ask": "mod"`, signed on hamlet; about 50 s of upload); nothing was
flashed. Hamlet's own Bluetooth adapter plays the P4 (`ble.kiss --service nus`, blowfang PR 521: it
writes the lines in 20-byte pieces as the P4 does and waits for `TX OK q=nn`). The Pluto reads the
link with `pluto_bench.py tnc --baud 1200 --heard run:heard.jsonl`. The cable was in on both radios
throughout, so the K6's ring is judged by its `pig ring` lines (the K6 thread heard the wheek with
the cable out).

| Stage | Job | Result |
| --- | --- | --- |
| A0: the Mini's transmitter alone (`-D PIG_SELF=2`, power step 104) to the Pluto | pignus-a0-3 | **works.** TEST and ALERT, one over each; the Pluto read `PIG TEST TEMP=21.50` and `PIG ALERT TEMP=1.20 THRESH=2.00`, each packet twice, none bad; 1200 baud measured; data deviation 2.3 kHz (half under) / 2.8 kHz (95 %), 99 % of the power in 7.2 kHz; carrier +384 to +403 Hz |
| A1: hamlet as the P4 over NUS, the Mini relays (power step 104), the Pluto reads | pignus-a1-2 | **works.** Two ALERT lines written, `TX q=..` and `TX OK q=..` back for each, one Bluetooth link, no drops; the Pluto read both, none bad, about 6 s from the write; carrier +350 Hz |
| B: the same into the K6 (`pigrx`), the Mini at power step 0 | pignus-b-1 | **no.** The Mini sent both overs and said `TX OK`, the K6 found both syncs but both packets failed their check (`bad=02`): power step 0 doesn't reach the K6 in its new bench slot |
| B: the same, the Mini at power step 104 | pignus-b-2 | **works.** The K6 read both (`pig rx ALERT q=01 r=-19`, `q=02 r=-20`) and rang ALERT twice, `pig end rx=02 rings=02 bad=00`, 6 s from each NUS write to the ring |
| The whole chain: the P4 itself (PigAlarm `main/` at 62a3574, no BME280 wired) as the NUS central, the Mini at 104, the K6 | pignus-p4-1 | **works.** An `esp32.console` step reset the P4; it found the Mini by name in 0.8 s, connected and found the NUS RX characteristic (`NUS link ready` 6.2 s after boot) and at 14.8 s sent `FAULT BME280_LOST`; the Mini relayed it (`pig tx q=01 r=0`) and the K6 read it and rang FAULT (`pig rx FAULT q=01 r=-19`, `rings=01 bad=00`) |
| The same with the P4 left running in SENSOR FAULT (no reset; pigalarm PR 4's re-send on link-up) | pignus-p4-2 | **works.** The P4's first connect failed (reason 574), its second came 1.4 s later; `NUS link ready` and `NUS link up with an alarm active` in the same millisecond, the FAULT sent at once; the Mini's over ended about 9 s after its `pig start`, the K6 rang FAULT. At 06:09 the P4's 15-minute re-alert came through the same way (q=02, rang again): `rings=02 bad=00` |

The Pluto on its stub does not hear a Mini at power step 0 (blowfang docs/uv5rmini-characteristics.md),
so the Pluto stages used 104, the lowest step it hears. `PIG_PA` stays 0 by default; build with
`-D PIG_PA=104u` for anything past arm's length.

Bench builds: `-D PIG_SELF=n` (the module gives itself n test lines, no Bluetooth needed) and
`-D NUS_SECONDS=n` (the run ends by itself) are for jobs only.

Still to do: the P4's Test Alert button as the go of an armed run with the K6's cable out (to hear
the wheek).

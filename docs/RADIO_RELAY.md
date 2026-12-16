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
| `blowfang/mini/pignus.c` | Mini | `nusimg.c` with `-D BT_APP`: each alert line goes out as one link over, and a 2-minute heartbeat watchdog sends `PIG LOST BT` when the P4 goes quiet. 10.2 KB module. |
| `blowfang/pigmsg.h` | Mini, K6 | The packet's data: `PIG ` and the line, upper case, at most 40 bytes. |
| `blowfang/k6/pigrx.c` | K6 | Listens for 10 minutes (`PIG_SECONDS`), and on an alarm wheeks, strobes the flashlight and blinks the backlight until * then # are held, with the condition and temperature in big letters. 3.9 KB module (-Oz), receive only (the bench's armed build, `PIG_ARM`, keys once for its cue). |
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

## The heartbeat (Jeff, 2026-12-15)

The P4 writes `HB TEMP=21.50 U=F` every minute while the link is up, and once right after it
connects. The Mini keeps it off the air and doesn't answer it. Any line from the P4 restarts a
2-minute watchdog (`PIG_WATCH_MS`), which also runs from the Mini module's start. When it runs
out, the Mini sends `PIG LOST BT TEMP=21.50 U=F` (the P4's last TEMP and U, when it sent any)
and sends it again while the P4 stays silent: every R seconds, the alarm repeat the P4's last
heartbeat carried (`HB ... R=900`, 30 s to 20 min, pigalarm PR 11), or every 15 minutes
(`PIG_LOST_EVERY_MS`) until a heartbeat has carried one. The first
line from the P4 after that sends `PIG LINK OK` once, ahead of that line's own over.

## The heartbeat over the air (Jeff, 2026-12-15 evening)

Jeff: "have a heartbeat go out to the K6 every five minutes. The K6 should listen for this
heartbeat. If it isn't received within a six minute window, I'd like the K6 to make a
"sonar-like" ping sound effect every fifteen seconds and display a "Radar" icon, with a single
light flash. If there's still no heartbeat in twelve minutes, the K6 should alarm with,
"HEARTBEAT?" This alarm should need to be disarmed just like any other." And: "HEARTBEAT OK
should be accompanied by a short synthetic pig purring noise."

- **Mini** (`pignus.c`, `PIG_BEAT_MS`, default 300000; 0 turns it off): sends
  `PIG BEAT TEMP=21.50 U=F` (the P4's last TEMP and U, `TEMP=NA` before any) every 5 minutes,
  the first 15 s after the module starts (`PIG_BEAT_FIRST_MS`), whether or not the P4 is linked.
  It checks the whole path the alarms take: Mini, repeater, K6. A beat waits while another over
  of the Mini's own is pending, and doesn't change the Mini screen's last alert.
- **K6** (`pigrx.c`, on in the resident build `PIG_STAY=1`, or `-D PIG_WATCH=1`): any PigAlarm
  packet counts as a heartbeat, not only BEAT. A BEAT on its own is silent: it only bumps the
  RX count on the small line. After 6 minutes with nothing heard (`PIG_BEAT_PING_MS`), a radar
  icon sits at the top right, the big letters say `NO BEAT` / `6 MIN`, and every 15 s
  (`PIG_PING_EVERY_MS`) it plays a sonar ping (a falling 1.5 kHz tone with an echo) with one
  100 ms flash of the flashlight. At 12 minutes (`PIG_BEAT_ALARM_MS`) it rings `HEARTBEAT?` as
  a latched alarm, silenced with * then # like the others. Silencing it starts the 12-minute
  clock again (pings again after 6 more minutes). The first packet heard after a loss clears
  the icon, and a BEAT then shows `HEARTBEAT` / `OK` with a short purr (about 330 Hz, pulsing
  at 31 Hz); any other kind shows and rings as usual.
- The repeater battery (pigalarm PR 22): the K6 keeps the last `B=` (BEAT) or `SOC=` (BATT)
  and shows it on the small line, `BATTERY 87%` for an ordinary beat and
  `LAST ALERT B=87%` on the radar screen. `B=NA` clears it.
- Cable lines: `pig beat lost ms=...`, `pig ring PING`, `pig alarm NOBEAT`, `pig quiet NOBEAT`,
  `pig beat ok`.
- `host/pig_host.c` writes `ping.wav` and `purr.wav` next to `wheek.wav` as a preview.

## The K6's alarm

Jeff, 2026-12-15: "The K6 should always wheek and blink (with the display backlight also
blinking) until someone presses and holds the * key for three seconds, followed by the # key for
three seconds (provide directions at the bottom of the display)."

| Kind | Big letters | Small line | Ring (`W` wheek, `L` long wheek, `C` chirp, `_` 100 ms, `\|` 500 ms) | Until |
| --- | --- | --- | --- | --- |
| ALERT | TOO COLD / 34.2°F | LIMIT 35.6 F | `WW_L\|WW_L\|WW_L` | silenced |
| FAULT | SENSOR / FAULT | ON 145.750 | `W_W_W\|W_W_W` | silenced |
| LOST | BT LINK / LOST! | LAST 64.8 F (or NO P4 FOR 2 MIN) | `L_L_L` | silenced |
| TEST | TEST / 70.7°F | ON 145.750 | `W_L` | silenced (`-D PIG_LATCH_TEST=0`: once) |
| CLEAR | TEMP OK / 38.1°F | ON 145.750 | `C_C` | once |
| LINK | BT LINK / OK | ON 145.750 | `C_C` | once |
| NOBEAT (the K6's own) | HEARTBEAT? / 12 MIN | LAST ALERT (the last kind heard) | `P\|W_W` (`P` the sonar ping) | silenced |
| BEAT after a loss | HEARTBEAT / OK | ON 145.750 | `R` (the purr) | once |
| BATT (LOW) | BATTERY / 9% | MIN 10%  12.85V | `L_W_W` | silenced |
| BATT OK | BATTERY / OK 16% | MIN 10%  13.20V | `C_C` | once |
| BATT by volts (`VMIN=`) | BATTERY / 11.60V (OK 12.60V) | VMIN 12.00V  95% | as BATT / BATT OK | as BATT / BATT OK |

The top line always shows the counts in decimal, `PIG RX 12  RINGS 3` (packets read, rings
since the module started), so a field test's tally can be read off the screen afterwards.

An alarm repeats its ring, with 500 ms between rounds, until someone holds **\*** for 3 s and
then **#** for 3 s. # has to come within 10 s of letting go of *, or the sequence starts over.
The directions sit on the bottom line: `HOLD * 3S, THEN # 3S`, then `NOW HOLD # FOR 3S`. The
flashlight (PB7) strobes at about 8 Hz, the display's backlight (PF7) blinks (384 ms on, 128 ms
off), and the green LED stays lit the whole time. The module never ends during an alarm, even
past `PIG_SECONDS`, and the keys that silenced it don't count as the "hold a key to end" until
they are let go. The K6 keeps listening while it rings (every 4 ms, without stopping the
samples). A newer alarm takes over the ring, and a CLEAR or LINK OK shows on the screen with
`RINGING: ...` on the small line while the alarm rings on. Each over carries its packet twice,
and the second copy (same sequence number) is ignored.

**Resident build for carrying the K6** (`-D PIG_STAY=1`, Jeff 2026-12-15: "make that module stay
running until we use the Menu to select a different Module"). It has no time limit, and no other
key ends it, however long it is held. Only MENU does, and only when no alarm is ringing. The bottom
line says `MENU TWICE: MODULES`: the first MENU ends PIGALARM, and the second opens the module
list. Installed in a library slot (`k6_upload.py --install N`), it is the PIGALARM row of that
list. A power cycle still boots into EXPLORE, so pick PIGALARM from MENU again afterwards; to
start it by itself at power-on, the K6 core needs a change.

The big letters are a 5x7 font drawn at twice its size (10 characters a line) in the screen's
bitmap area. Temperatures arrive in °C and show in the unit the P4's screen uses (`U=F` or
`U=C`; °C when there is none), to a tenth of a degree. * and # are read straight from the keypad
matrix (rows PB10 and PB0, column PF6, as blowfang's morse.c), because the module API only
reports "a key". Every ring can be changed at build time (`-D PIG_RING_ALERT='"WW_L"'`).

The wheek sweeps from about 1.1 kHz up to 2.9 kHz in a quarter second, with its 2nd harmonic,
a 28 Hz vibrato of about 3 %, a little breath noise at the start, and a short fall at the end.
It plays through midi.c's audio path (TIM1_CH4 PWM on PA11 at 16 kHz samples, PB2 the
amplifier, the FD6818's AF muted while it plays), and everything is put back afterwards. To hear
it, `blowfang/host/run_tests.sh` writes `build/wheek.wav`, sample for sample what the K6 plays.

## Moving the K6 to 2 m (stage 2): Bell 202 AFSK through the cross-band repeater

Jeff's cross-band repeater listens on 440.850 MHz for a 100 Hz CTCSS tone and repeats on 145.750
MHz simplex at its lowest power. The K6 listens on 145.750.

The 1200 baud chip FSK does not get through the repeater's voice path: the K6 never found a
sync (job pig2m-3). Bell 202 AFSK does, as Gemini's spec in docs/BLE_PROTOCOL.md asks:

- The Mini (`blowfang/mini/afsk_tx.h`, `pignus.c -D PIG_AFSK=1`) sends an AX.25 UI frame
  `AG7EW>PIG-q` (q is the sequence number & 15, so the K6 drops repeats). The info field is the
  `PIG ...` line. The tones come from the BK4829's tone generator, 1200 and 2200 Hz, under the
  100 Hz CTCSS. Each over has 0.6 s of CTCSS alone, then the packet three times (40 opening
  flags), then AG7EW in Morse.
- Each bit's edge is timed by the image's timer 2 (46,875 Hz, read directly; a bit is 39.0625
  counts), not by `delay_us`. While keyed, `delay_us` polls the image, which stalled about 0.4
  ms every 100 ms. Every packet then gained or lost a bit about every 120 bits, and no
  receiver read one (jobs pigafsk-1 to -10). The Pluto captures were read back bit by bit to
  find this (blowfang `tools/bench_afsk.py`, the runner's `afsk` decode step).
- The Mini's transmitter squeezes the tone generator: gains 0x06 to 0x40 all came out at 2 to
  4 kHz deviation, with the 2200 Hz tone some 4 dB over the 1200 Hz at one gain. Gains 0x18 /
  0x24 measured 2.9 / 4.0 kHz plus 0.9 kHz of CTCSS.
- The K6 (`pigrx.c -D PIG_AFSK=1`, `blowfang/k6/afskrx.h`) listens on 145.750 with blowfang's
  APRS receiver (aprsclk's FSK_PLAIN sampler), its gain frozen at REG_13 0x3FF. With the AGC on,
  it read 2 to 35 % of the Pluto's packets through the repeater; frozen, it read 19 of 24.

Bench results through the repeater (2026-12-15):

| Job | Path | Result |
| --- | --- | --- |
| pigk6afsk-2 | Pluto AFSK → repeater → K6 pigrx | rang ALERT, CLEAR, ALERT (3 of 3) |
| pigafsk-12 | Mini (timer-timed bits) → repeater → K6 APRS receiver | 18 of 32 packets read |
| pigafsk-13 | Mini, 2 copies an over → repeater → K6 pigrx | 4 of 8 alerts rang |
| pigafsk-15 | Mini, 3 copies an over → repeater → K6 pigrx | 7 of 8 alerts rang |
| pigafsk-p4-1 | P4 → Bluetooth → Mini → repeater → K6 pigrx | the P4's ALERT sent; all 3 copies failed the FCS |
| pigafsk-16 | the P4 linked, its ALERT and 8 of the Mini's own 35-character lines → repeater → K6 pigrx | 9 of 9 rang, the P4's ALERT first |

The K6 read about half the single copies (bad FCS on the rest), so an over carries three.
Jeff's P4 also sends ALERT again every re-alert interval while it stays cold.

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
   channel (`r=-2`) and a refused key-up (`r=-3`), heartbeats kept off the air, `PIG LOST BT` after
   120 s of silence and again 15 minutes on, and `PIG LINK OK` before the P4's next line.
   The same module built `-D PIG_AFSK=1` (`host/afsk_host.c`) gets its register log turned into
   audio by `host/afsk_check.py`, each tone generator with its own phase. That audio has to
   decode with blowfang's `modem/aprs.py` as three good frames per over flat, and at least once
   through a 300-3000 Hz band. The check also wants every tone change within 60 us of the bit
   grid, the CTCSS before the first tone, and the CTCSS registers put back.
   `host/afskrx_host.c` and `host/afskrx_check.py` run the K6's receiver (`k6/afskrx.h`)
   against a model of the chip's FIFO, at three clock rates.
4. `tests/test_k6_pigrx.py`: the K6 module on blowfang's emulated Cortex-M0 with its FSK modem
   and TIM1 models, and a keypad matrix. It checks that an alarm rings past `PIG_SECONDS` until *
   then # are held, that wrong presses don't silence it, the big letters on the screen
   (bitmap-compared against the font), the backlight blinking and its setting put back, the
   pitch sweeping up (also with the radio's 117 us register reads while it listens), a newer
   alarm taking over, CLEAR and LINK OK ringing once, everything restored, copies ignored, other
   packets ignored, either byte order and inverted bits, a held key ending the module, 2 m
   tuning, and an image without a screen or LED.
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
| The heartbeat (PR 8): hamlet as the P4 sends 4 `HB TEMP=18.xx U=F` lines 30 s apart and leaves; after the Mini's `LOST` it comes back with 2 ALERT lines 45 s apart and leaves again. Mini at 104, its real 120 s watchdog; the K6 with `PIG_BENCH_QUIET_S=20` (nobody at the keys) | pignus-hb-4 | **works.** No over for any heartbeat. `pig lost ms=120001` 120 s after the last one, `PIG LOST BT TEMP=18.04 U=F` on the air, and the K6 latched `pig alarm LOST`. The first ALERT sent `PIG LINK OK` (q=02) ahead of its own over (q=03). The K6, still ringing LOST, read both: LINK OK went to the screen, and ALERT took over the ring. The second ALERT rang again. Once hamlet left, a second `LOST` came 120 s after its last line. K6 `rx=05 rings=03 bad=00`: all five packets read while it was ringing. The keys and the backlight blink still need a hand at the radio |
| The heartbeat with the real P4 (pigalarm 425db15, `HB TEMP=NA U=F R=900` every 60 s, in SENSOR FAULT): a bench Mini build with a 45 s watchdog (`-D PIG_WATCH_MS=45000u`), so it says LOST between heartbeats and LINK OK on the next one; the K6 with `PIG_BENCH_QUIET_S=20` | pignus-p4hb-1 | **works.** The P4's FAULT (re-sent at link-up) rang first. Then for 8 minutes, every minute: `pig lost ms=45001`, `PIG LOST BT TEMP=NA U=F` on the air, the K6 latched LOST (small line NO P4 FOR 2 MIN); the next heartbeat sent `PIG LINK OK`, which the K6 read while ringing. Heartbeats came 60 s apart on one Bluetooth link for the whole run; none was relayed. Mini `tx=21 err=0`, K6 `rx=11 rings=09 bad=00`. Jeff watched the K6 during the run (12:20 AM PT) and confirmed the BT LINK LOST! and LINK OK screens: "very eye catching" |

The Pluto on its stub does not hear a Mini at power step 0 (blowfang docs/uv5rmini-characteristics.md),
so the Pluto stages used 104, the lowest step it hears. `PIG_PA` stays 0 by default; build with
`-D PIG_PA=104u` for anything past arm's length.

Bench builds: `-D PIG_SELF=n` (the module gives itself n test lines, no Bluetooth needed) and
`-D NUS_SECONDS=n` (the run ends by itself) are for jobs only.

Still to do: the P4's Test Alert button as the go of an armed run with the K6's cable out (to hear
the wheek).

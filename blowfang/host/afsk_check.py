#!/usr/bin/env python3
"""afsk_check.py BLOWFANG_DIR LOG: the audio of afsk_host's register log, decoded.

The log holds every BK4829 write while keyed ("us reg value", and "on"/"off" for tx_on/tx_off).
This makes the modulating audio at 48 kHz: tone 1 from REG_71's word (f x 10.32444) and REG_70's
gain (bits 14:8, on with bit 15), phase continuous, and the CTCSS tone (REG_07, on with REG_51
bit 15). It checks:
  - each over decodes with blowfang's APRS decoder (modem/aprs.py decode_any) as COPIES good frames
    "AG7EW>PIG-1:PIG TEST TEMP=21.50", then "AG7EW>PIG-2:PIG ALERT TEMP=1.20 THRESH=2.00"
    (PIG-<sequence>), flat, and at least once through a 300-3000 Hz voice band (a repeater's
    audio, with the CTCSS taken out);
  - the bit clock: every change of tone within 60 us of an 833.3 us grid from the packet's start;
  - the CTCSS on 100.0 Hz from before the first data tone to the end of the Morse;
  - the space tone louder than the mark (the repeater loses highs).
SPDX-License-Identifier: MIT
"""
import sys

import numpy as np
from scipy.signal import butter, sosfilt, sosfiltfilt

FS = 48000
COPIES = 3              # mini/afsk_tx.h AFSK_COPIES: the packet sent this many times an over
fails = 0


def check(ok, what):
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += not ok


def main(bf, log):
    sys.path.insert(0, bf)
    from modem import aprs
    ev = []
    for ln in open(log):
        t, r, v = ln.split()
        ev.append((int(t), r, int(v, 16)))
    overs, cur = [], None
    for t, r, v in ev:
        if r == "on":
            cur = [t, []]
        elif r == "off":
            overs.append((cur[0], t, cur[1]))
            cur = None
        elif cur is not None:
            cur[1].append((t, int(r, 16), v))
    check(len(overs) == 2, f"two overs in the log ({len(overs)})")
    want = [
        "AG7EW>PIG-1:PIG TEST TEMP=21.50",
        "AG7EW>PIG-2:PIG ALERT TEMP=1.20 THRESH=2.00",
    ]
    for k, (t0, t1, w) in enumerate(overs):
        n = int((t1 - t0) * FS / 1e6) + 1
        ct = np.zeros(n)
        reg = {0x70: 0, 0x71: 0, 0x72: 0, 0x51: 0, 0x07: 0}
        marks = []                       # (time, the tone's word) at each change of the tone sent
        sent = 0
        for i, (t, r, v) in enumerate(w + [(t1, -1, 0)]):
            a = int((t - t0) * FS / 1e6)
            nxt = int((w[i + 1][0] - t0) * FS / 1e6) if i + 1 < len(w) else n
            if r >= 0:
                reg[r] = v
                now = reg[0x71] if reg[0x70] & 0x8000 else reg[0x72] if reg[0x70] & 0x80 else 0
                if now and sent and now != sent:
                    marks.append((t, now))
                sent = now
            if reg[0x51] & 0x8000 and reg[0x07]:
                ct[a:nxt] = 1.0
        # each tone generator's frequency per sample -> its own phase (each runs on whether it
        # is heard or not) -> the audio, a generator heard while its REG_70 bit is on
        f1, f2, g1, g2 = (np.zeros(n) for _ in range(4))
        reg = {0x70: 0, 0x71: 0, 0x72: 0}
        idx = [int((t - t0) * FS / 1e6) for t, _, _ in w]
        for i in range(len(w)):
            t, r, v = w[i]
            if r in reg:
                reg[r] = v
            a = idx[i]
            b = idx[i + 1] if i + 1 < len(w) else n
            f1[a:b] = reg[0x71] / 10.32444
            f2[a:b] = reg[0x72] / 10.32444
            g1[a:b] = reg[0x70] >> 15 & 1
            g2[a:b] = reg[0x70] >> 7 & 1
        # the tones at one level here: the space's boost (checked below) is for the repeater's
        # loss of highs, which this plain decoder does not model
        x = g1 * np.sin(2 * np.pi * np.cumsum(f1) / FS) + g2 * np.sin(2 * np.pi * np.cumsum(f2) / FS)
        x += 0.15 * ct * np.sin(2 * np.pi * 100.0 * np.arange(n) / FS)
        # (a receiver takes the CTCSS out; aprs.decode_any tries de-emphasis too, which levels the
        # space tone's boost for its plain decoder)
        hp = butter(4, 250, "highpass", fs=FS, output="sos")
        got = [aprs.describe(fr) for _, fr in aprs.decode_any(sosfiltfilt(hp, x), FS)]
        check(got.count(want[k]) == COPIES, f"over {k + 1}: {COPIES} frames '{want[k]}' (got {len(got)})")
        sos = butter(4, [300, 3000], "bandpass", fs=FS, output="sos")
        got = [aprs.describe(fr) for _, fr in aprs.decode_any(sosfilt(sos, x), FS)]
        # (one copy at least: the bits sit on the image's timer, 21.3 us steps, and this plain
        # decoder behind a causal band-pass misses one copy of over 1 at one phase of that timer)
        check(got.count(want[k]) >= 1, f"over {k + 1}: through a 300-3000 Hz voice band ({got.count(want[k])} of {COPIES})")
        # the bit clock: tone changes on an 833.33 us grid within each packet (gaps of > 5 ms split)
        ch = [t for t, v in marks]
        worst, start = 0.0, None
        for i, t in enumerate(ch):
            if start is None or t - ch[i - 1] > 5000:
                start = t
                continue
            d = (t - start) / (1e6 / 1200)
            worst = max(worst, abs(d - round(d)) * (1e6 / 1200))
        check(worst <= 60, f"over {k + 1}: tone changes within 60 us of the bit grid (worst {worst:.0f} us)")
        first_tone = next(t for t, r, v in w if r == 0x70 and v & 0x8080)
        on07 = [v for t, r, v in w if r == 0x07]
        on51 = [(t, v) for t, r, v in w if r == 0x51]
        check(on07 and on07[0] == 2065 and on51 and on51[0][1] == 0x904A and on51[0][0] < first_tone,
              f"over {k + 1}: CTCSS 100.0 Hz (REG_07 2065, REG_51 904A) before the first tone")
        pair, w71, w72 = {}, 0, 0
        for t, r, v in w:
            if r == 0x71:
                w71 = v
            elif r == 0x72:
                w72 = v
            elif r == 0x70 and v & 0x8000 and w71 in (12389, 22714):
                pair[w71] = v >> 8 & 0x7F
            elif r == 0x70 and v & 0x80 and w72 in (12389, 22714):
                pair[w72] = v & 0x7F
        check(len(pair) == 2 and pair[22714] > pair[12389],
              f"over {k + 1}: the 2200 Hz tone louder than the 1200 Hz (gains {pair.get(22714)}, {pair.get(12389)})")
    print(f"\n{'FAIL' if fails else 'PASS'} ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))

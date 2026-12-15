#!/usr/bin/env python3
"""afskrx_check.py BLOWFANG_DIR AFSKRX_HOST: k6/afskrx.h on the PC against the chip's model.

Six overs as the Mini sends them (afsk_tx.h: "AG7EW>PIG-q:PIG ...", 40 opening flags, two
copies 0.1 s apart), each line made into the plain FSK receiver's own samples by blowfang's
modem/aprs.py dfsk_like (the bench captures' model), with the receiver's noise between overs,
and the time each sample is taken by the chip's clock (test_k6_aprsclk.py's follow_times) 2 %
fast, right and 2 % slow against the MCU's. afskrx must hand over every copy, intact, and no
other frame, with the FIFO never run over and the FSK registers put back.
SPDX-License-Identifier: MIT
"""
import os
import subprocess
import sys
import tempfile

import numpy as np

fails = 0


def check(ok, what):
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += not ok


def follow_times(stream, slow=1.0):
    """blowfang tests/test_k6_aprsclk.py's: when the receiver takes each of its samples"""
    b = np.asarray(stream, np.int8)
    d = np.diff(b) != 0
    single = np.concatenate([[False], d[:-1] & d[1:], [False]])
    ends = np.concatenate([d, [False]])
    change = np.zeros(len(b), bool)
    last = single[ends]
    change[np.flatnonzero(ends)[1:]] = last[1:] != last[:-1]
    return np.cumsum((np.where(single, 4800 / 4400, 1.0) + 0.285 * change) * slow / 4800)


def main(bf, exe):
    sys.path.insert(0, bf)
    from modem import aprs
    lines = ["PIG ALERT TEMP=1.20 THRESH=2.00 U=F", "PIG CLEAR TEMP=3.40 U=F", "PIG LOST BT TEMP=13.48 U=F",
             "PIG LINK OK", "PIG FAULT BME280_LOST", "PIG TEST TEMP=21.50 U=C"]
    for slow in (0.98, 1.0, 1.02):
        rng = np.random.default_rng(3)
        stream, sent = [0] * 4800, []
        for q, info in enumerate(lines, 1):
            fr = aprs.frame("AG7EW", f"PIG-{q}", info.encode())
            for k in range(2):
                line = aprs.hdlc_bits([fr], pre_flags=40, tail_flags=2)
                stream += list(aprs.dfsk_like(line, seed=q * 2 + k)) + [0] * 480   # 0.1 s, no tone
                sent.append(fr.hex())
            stream += list(rng.integers(0, 2, 2400)) + [0] * 4800              # noise, then quiet
        t = follow_times(stream, slow)
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "s.txt")
            with open(p, "w") as f:
                f.writelines(f"{int(x * 1e6) + 10000} {b}\n" for x, b in zip(t, stream))
            out = subprocess.run([exe, p], capture_output=True, text=True, check=True).stdout.split("\n")
        got = [ln.split()[1] for ln in out if ln.startswith("frame ")]
        end = next(ln for ln in out if ln.startswith("end "))
        check(got == sent, f"clock x{slow}: every copy handed over intact, in order ({len(got)} of {len(sent)})")
        check(" over=0 " in end and end.endswith("regs58=0000"), f"clock x{slow}: no FIFO overrun, REG_58 put back ({end})")
    print(f"\n{'FAIL' if fails else 'PASS'} ({fails} failures)")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))

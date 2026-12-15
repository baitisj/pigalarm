"""The K6's PigAlarm receiver (c/k6/mod/pigrx.c, from pigalarm's blowfang/k6/) on an emulated
Cortex-M0, against test_k6_minilink's model of the FD6818's FSK modem and test_k6_midi's model
of TIM1, with the far end sending what the UV-5R Mini relay (pigalarm's mini/pignus.c) sends:

  - an ALERT packet rings: the speaker plays the wheeks (PWM on CCR4 at 16 kHz, the amplifier
    on PB2 for the ring only), the flashlight on PB7 strobes, the LED is lit, and all is put back;
  - the over's second copy (same sequence number) does not ring again; a new one does;
  - a link packet that is not an alert (a K6 BEACON, an echo) is said and not rung;
  - a key cuts a ring short; the module never keys the transmitter;
  - -D PIG_HZ elsewhere (2 m, for the cross-band repeater later) tunes there;
  - the bench's armed build (-D PIG_ARM=1) waits for a key, sends its AG7EW cue, then listens,
    and without a go it never keys and never listens.

Run inside a blowfang checkout with pigrx.c, pigmsg.h and wheek.h copied to c/k6/mod/ (pigalarm's
blowfang/install.sh does it). The link runs at 1200 baud (PIG_BAUD). SPDX-License-Identifier: MIT"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import START, need_clang, run  # noqa: E402
from test_k6_gw import BLOCK, build  # noqa: E402
import test_k6_minilink as tm  # noqa: E402
from test_k6_minilink import DATA, ECHO, frame  # noqa: E402

TIM1, RCC, GPIOA = 0x40012C00, 0x40021000, 0x48000000
SPK, LIGHT = 1 << 2, 1 << 7


BAUD = 1200                                     # pigrx.c PIG_BAUD: the Mini's link.h gear, REG_72 0x3065
LISTEN = {0x58: 0x00E1, 0x72: 0x3065, 0x5A: 0x076B, 0x5B: 0x3E36, 0x5C: 0x5625, 0x5D: 0x3F00, 0x5E: 0x0203}


class LinkAir(tm.LinkAir):
    """test_k6_minilink's air at BAUD: the far end's packet and its copy 1.2 s apart (a 1200 baud
    packet with its preamble takes 0.9 s) inside 6 s of carrier, as the Mini's over is there"""

    def __init__(self, sends=(), baud=BAUD, **kw):
        super().__init__(sends, **kw)
        self.baud = baud
        self.word_us = 16 * 1_000_000 // baud
        self.copies = [(us + 300_000 + k * 1_200_000, pkt, sw) for us, pkt, sw in sends for k in range(2)]
        self.carriers = [(us, us + 6_000_000) for us, _, _ in sends] + list(kw.get("busy", ()))

    REG72 = {1200: 0x3065, 2400: 0x60CB}

    def _advance(self, us):
        # the parent's timing at this rate: its module constants for the length of the call; and
        # a receiver set to another rate never finds the sync
        saved, ctrl = (tm.BAUD, tm.WORD_US), self.ctrl
        tm.BAUD, tm.WORD_US = self.baud, self.word_us
        if self.regs.get(0x72) != self.REG72[self.baud]:
            self.ctrl &= ~0x1000
        try:
            super()._advance(us)
        finally:
            tm.BAUD, tm.WORD_US = saved
            self.ctrl = ctrl

    def read(self, reg, us):
        saved = tm.WORD_US
        tm.WORD_US = self.word_us
        try:
            return super().read(reg, us)
        finally:
            tm.WORD_US = saved


class Board:
    """TIM1 (an update every 62.5 us once it runs), RCC, GPIOA, and GPIOB's speaker amplifier and
    flashlight: every CCR4 value with the time, and the pins' changes"""

    def __init__(self):
        self.tim = {}
        self.rcc = {0x18: 0x0000_0201}
        self.gpioa = {0x00: 0x2800_0000, 0x08: 0x0C00_0000, 0x24: 0x0000_0110}
        self.armed = False
        self.ccr4 = []                   # (us, value)
        self.pins = []                   # (us, "spk" | "light", on)
        self.odr = 0

    def tim_r(self, uc, off, size, st):
        if off == 0x10 and self.tim.get(0x00, 0) & 1:
            if not self.armed:
                self.armed = True
                return 0
            st["us"] += 62 + (len(self.ccr4) & 1)
            return 1
        return self.tim.get(off, 0)

    def tim_w(self, uc, off, size, value, st):
        if off == 0x10:
            self.armed = False
        if off == 0x40:
            self.ccr4.append((st["us"], value))
        self.tim[off] = value

    def reg(self, name):
        d = getattr(self, name)
        return (lambda uc, off, size, st: d.get(off, 0)), (lambda uc, off, size, v, st: d.__setitem__(off, v))

    def gpiob(self, off, value, st):
        assert off in (0x18, 0x28) and value in (SPK, LIGHT), (hex(off), value)
        on = off == 0x18
        self.odr = self.odr | value if on else self.odr & ~value
        self.pins.append((st["us"], "spk" if value == SPK else "light", on))

    def mmio(self):
        return [(TIM1, 0x400, self.tim_r, self.tim_w), (RCC, 0x400, *self.reg("rcc")),
                (GPIOA, 0x400, *self.reg("gpioa"))]

    def spans(self, pin):
        """(on_us, off_us) of each time the pin was high"""
        out, t = [], None
        for us, p, on in self.pins:
            if p != pin:
                continue
            if on and t is None:
                t = us
            elif not on and t is not None:
                out.append((t, us))
                t = None
        return out


def play(air, keys=(), rx_hz=440_850_000, level=7, **defs):
    code, entry = build("pigrx", **defs)
    board, tx, led, tunes = Board(), {}, [], []
    ret, said, regs, _ = run({**START, 0x47: 0x6140}, code=(code, entry), level=level, lcd={} if level >= 6 else None,
                             spare=BLOCK - len(code), count=2_000_000_000, rx_hz=rx_hz, tx=tx, fsk=air,
                             keys=keys, mmio=board.mmio(), gpiob=board.gpiob, led=led,
                             tune=lambda hz, wide, us: tunes.append((hz, wide)))
    return ret, said, board, tx, led, tunes, regs


def pig(seq, text):
    return frame(DATA, seq, b"PIG " + text)


@need_clang
def test_fits_a_module():
    code, entry = build("pigrx")
    assert len(code) <= BLOCK and entry == 16, len(code)


@need_clang
def test_alert_wheeks_and_strobes_once_per_over():
    a = b"ALERT TEMP=1.20 THRESH=2.00"
    air = LinkAir([(2_000_000, pig(1, a), False)])
    ret, said, board, tx, led, tunes, regs = play(air, PIG_SECONDS=14)
    assert ret == 1, said
    assert said[0] == "pig start hz=440850000 baud=1200" and not tunes   # the pager's own: no tune
    assert all({r: w.get(r) for r in LISTEN} == LISTEN for w in air.heard_with), air.heard_with
    assert "pig rx ALERT q=01 r=-40 w=1" in said and "pig t " + a.decode() in said
    assert "pig ring ALERT k=0" in said
    assert said[-1] == "pig end rx=01 rings=01 bad=00", said
    assert "log" not in tx                                              # never keyed
    # one ring: the amplifier on once, the samples a wheek's (a swing round 1000, inside the clip)
    spk = board.spans("spk")
    assert len(spk) == 1
    t_on, t_off = spk[0]
    v = np.array([x for us, x in board.ccr4 if t_on <= us < t_off])
    assert v.min() >= 1000 - 900 and v.max() <= 1000 + 900 and v.max() - v.min() > 1200
    secs = (t_off - t_on) / 1e6
    assert 4.0 < secs < 6.5, secs                                        # "WW_L|WW_L|WW_L"
    # the flashlight strobes through the ring, at about 8 Hz, and is dark after it
    light = board.spans("light")
    assert len(light) >= 25 and all(t_on - 50_000 <= a and b <= t_off + 50_000 for a, b in light)
    assert not board.odr & LIGHT and not board.odr & SPK
    assert [on for _, on in led] == [1, 0]
    # the chip's audio is back, TIM1 stopped, the pins as found
    assert regs[0x47] == 0x6140 and not board.tim.get(0x00, 0) & 1
    assert board.gpioa == {0x00: 0x2800_0000, 0x08: 0x0C00_0000, 0x24: 0x0000_0110}
    assert board.rcc[0x18] == 0x0000_0201


@need_clang
def test_pitch_sweeps_up_like_a_wheek():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=9)
    assert "pig ring TEST k=0" in said
    t_on, t_off = board.spans("spk")[0]
    v = np.array([x for us, x in board.ccr4 if t_on <= us < t_off], float) - 1000
    start = np.argmax(np.abs(v) > 50)
    w = v[start:start + 16000 * 288 // 1000]                               # the first call: a wheek

    def pitch(seg):
        spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), 8192))
        return np.argmax(spec[100:]) + 100 if len(seg) else 0

    n = len(w) // 6
    early, late = pitch(w[:n]) * 16000 / 8192, pitch(w[3 * n:4 * n]) * 16000 / 8192
    assert 900 < early < 1900 and 2300 < late < 3200 and late > early + 800, (early, late)


@need_clang
def test_second_copy_is_not_rung_but_a_new_alert_is():
    air = LinkAir([(2_000_000, pig(5, b"FAULT BME280_LOST"), False),
                   (18_000_000, pig(6, b"CLEAR TEMP=3.40"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=26)
    assert ret == 2, said
    assert "pig ring FAULT k=0" in said and "pig ring CLEAR k=0" in said
    assert said[-1].startswith("pig end rx=02 rings=02"), said
    assert len(board.spans("spk")) == 2


@need_clang
def test_other_link_packets_are_said_not_rung():
    air = LinkAir([(2_000_000, frame(DATA, 1, b"K6 BEACON 00"), False),
                   (8_000_000, frame(ECHO, 2, b"E:PIG ALERT"), False),
                   (14_000_000, pig(3, b"HELLO THERE"), False)])
    ret, said, board, tx, *_ = play(air, PIG_SECONDS=20)
    assert ret == 0 and not board.spans("spk") and "log" not in tx, said
    assert "pig other D q=01 n=0c" in said and "pig other E q=02 n=0b" in said
    assert "pig other D q=03 n=0f" in said


@need_clang
def test_either_byte_order_and_inverted():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50"), True),
                   (10_000_000, bytes(x ^ 0xFF for x in pig(2, b"TEST TEMP=21.60")), False)])
    ret, said, *_ = play(air, PIG_SECONDS=18)
    assert "pig rx TEST q=01 r=-40 w=2" in said and "pig rx TEST q=02 r=-40 w=3" in said, said


@need_clang
def test_a_key_silences_the_ring():
    air = LinkAir([(2_000_000, pig(1, b"ALERT TEMP=0.50 THRESH=2.00"), False)])
    # the first copy ends at about 3.2 s; a press 1.5 s into the ring
    ret, said, board, *_ = play(air, keys=[(4_700_000, 4_900_000)], PIG_SECONDS=12)
    assert "pig ring ALERT k=1" in said, said
    t_on, t_off = board.spans("spk")[0]
    assert (t_off - t_on) / 1e6 < 2.5
    assert not board.odr & LIGHT


@need_clang
def test_a_held_key_ends_it():
    ret, said, board, tx, *_ = play(LinkAir(), keys=[(3_000_000, 6_000_000)], PIG_SECONDS=60)
    assert said[-1] == "pig end rx=00 rings=00 bad=00" and ret == 0


@need_clang
def test_two_metres_tunes_there():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50"), False)])
    ret, said, board, tx, led, tunes, _ = play(air, PIG_SECONDS=9, PIG_HZ="145550000u")
    assert said[0] == "pig start hz=145550000 baud=1200" and tunes == [(145_550_000, 1)], (said, tunes)
    assert ret == 1


@need_clang
def test_2400_build_still_reads_minilinks_rate():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50"), False)], baud=2400)
    ret, said, *_ = play(air, PIG_SECONDS=9, PIG_BAUD=2400)
    assert said[0] == "pig start hz=440850000 baud=2400" and ret == 1, said
    assert air.heard_with[0][0x72] == 0x60CB and air.heard_with[0][0x58] == 0x00E9


@need_clang
def test_a_2400_packet_is_not_read_at_1200():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50"), False)], baud=2400)
    ret, said, *_ = play(air, PIG_SECONDS=9)
    assert ret == 0 and not any(l.startswith("pig rx") for l in said), said


@need_clang
def test_runs_on_an_image_without_screen_or_led():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50"), False)])
    ret, said, board, tx, led, *_ = play(air, level=2, PIG_SECONDS=9)
    assert ret == 1 and not led and "pig ring TEST k=0" in said


@need_clang
def test_armed_build_fits_a_module():
    code, entry = build("pigrx", PIG_ARM=1)
    assert len(code) <= BLOCK and entry == 16, len(code)


@need_clang
def test_armed_key_go_cues_then_listens_and_rings():
    a = b"ALERT TEMP=1.20 THRESH=2.00"
    air = LinkAir([(9_000_000, pig(1, a), False)])
    ret, said, board, tx, *_ = play(air, keys=[(1_000_000, 1_100_000)], PIG_ARM=1, PIG_SECONDS=12)
    assert said[:3] == [
        "ARM ready name=PIGALARM go=any dtmf=-1 cue=1 wait_s=1800",
        "ARM go via=key s=1",
        "ARM cue rc=0",
    ], said
    assert said[3] == "pig start hz=440850000 baud=1200", said
    assert "pig ring ALERT k=0" in said and said[-1] == "pig end rx=01 rings=01 bad=00", said
    assert ret == 1
    keyed = [e for e in tx["log"] if e[0] == "tx_on"]
    assert len(keyed) == 1, tx["log"]                                   # the cue, once
    t_off = [e[2] for e in tx["log"] if e[0] == "tx_off"][0]
    assert t_off < board.spans("spk")[0][0]                             # keyed down before the ring


@need_clang
def test_armed_without_a_go_never_keys_or_listens():
    air = LinkAir([(2_000_000, pig(1, b"ALERT TEMP=1.20 THRESH=2.00"), False)])
    ret, said, board, tx, *_ = play(air, PIG_ARM=1, PIG_ARM_WAIT_S=4)
    assert ret == -7, said
    assert said == [
        "ARM ready name=PIGALARM go=any dtmf=-1 cue=1 wait_s=4",
        "ARM no via=timeout",
    ], said
    assert "log" not in tx and not board.spans("spk")

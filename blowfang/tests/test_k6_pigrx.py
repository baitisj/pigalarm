"""The K6's PigAlarm receiver (c/k6/mod/pigrx.c, from pigalarm's blowfang/k6/) on an emulated
Cortex-M0, against test_k6_minilink's model of the FD6818's FSK modem and test_k6_midi's model
of TIM1, with the far end sending what the UV-5R Mini relay (pigalarm's mini/pignus.c) sends:

  - an ALERT packet sets off the alarm (Jeff, 2026-12-15): the speaker plays the wheeks (PWM on
    CCR4 at 16 kHz, the amplifier on PB2) over and over, the flashlight on PB7 strobes, the
    display's backlight on PF7 blinks and the LED is lit, past PIG_SECONDS, until * is held 3 s
    and then # 3 s on the keypad matrix; then all is put back. The screen shows TOO COLD and the
    temperature in big letters (a 5x7 font at twice its size, in lcd_wf's bitmap) and the
    directions at the bottom;
  - * alone, # alone, # first, a short hold, or # too long after * does not silence it;
  - FAULT, LOST (the Mini's BT LINK LOST) and TEST latch the same way; CLEAR and LINK OK ring once;
    a newer alarm heard while ringing takes over the ring; a CLEAR heard then shows and the alarm
    rings on;
  - the over's second copy (same sequence number) is not taken again; a new one is;
  - a link packet that is not an alert (a K6 BEACON, an echo) is said and not rung;
  - the module never keys the transmitter;
  - the resident build (-D PIG_STAY=1, Jeff 2026-12-15) runs past PIG_SECONDS and through any
    other key held, and ends only on MENU outside an alarm;
  - -D PIG_HZ elsewhere (2 m, for the cross-band repeater later) tunes there;
  - the bench's armed build (-D PIG_ARM=1) waits for a key, sends its AG7EW cue, then listens,
    and without a go it never keys and never listens.

Run inside a blowfang checkout with pigrx.c, pigmsg.h and wheek.h copied to c/k6/mod/ (pigalarm's
blowfang/install.sh does it). The link runs at 1200 baud (PIG_BAUD). SPDX-License-Identifier: MIT"""
import os
import re
import sys

import numpy as np
import pytest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import START, need_clang, run  # noqa: E402
from test_k6_gw import BLOCK, build  # noqa: E402
import test_k6_minilink as tm  # noqa: E402
from test_k6_minilink import DATA, ECHO, frame  # noqa: E402

TIM1, RCC, GPIOA, GPIOC, GPIOF = 0x40012C00, 0x40021000, 0x48000000, 0x48000800, 0x48001400
SPK, LIGHT, BACKLIGHT = 1 << 2, 1 << 7, 1 << 7
ROW = {"*": 1 << 10, "#": 1 << 0, "M": 1 << 11}  # the keypad rows of * (PB10) and # (PB0), column PF6,
                                                 # and MENU (PB11), column PC13
SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "c", "k6", "mod", "pigrx.c")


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
        self.pins = []                   # (us, "spk" | "light" | "backlight", on)
        self.odr = 0
        self.rows_low = set()            # the keypad rows driven low now
        self.keypad = []                 # (from_us, to_us, "*" | "#") held on the matrix
        self.backlight = True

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
        assert off in (0x18, 0x28) and value in (SPK, LIGHT, *ROW.values()), (hex(off), value)
        on = off == 0x18
        if value in ROW.values():
            (self.rows_low.discard if on else self.rows_low.add)(value)
            return
        self.odr = self.odr | value if on else self.odr & ~value
        self.pins.append((st["us"], "spk" if value == SPK else "light", on))

    def pb_idr(self, st):
        return 0x10 | 1 << 14                      # PB4 (a row) and PB14 (Side 2 up) high

    def held(self, keys, st):
        return any(a <= st["us"] < b and k in keys and ROW[k] in self.rows_low for a, b, k in self.keypad)

    def gpioc_r(self, uc, off, size, st):
        if off != 0x10:
            return 0
        return (0 if self.held("M", st) else 1 << 13) | 1 << 14   # Side 1 up; MENU on PC13

    def gpiof_r(self, uc, off, size, st):
        if off != 0x10:
            return 0
        return 0 if self.held("*#", st) else 1 << 6

    def gpiof_w(self, uc, off, size, value, st):
        assert off in (0x18, 0x28) and value == BACKLIGHT, (hex(off), value)
        self.backlight = off == 0x18
        self.pins.append((st["us"], "backlight", self.backlight))

    def mmio(self):
        return [(TIM1, 0x400, self.tim_r, self.tim_w), (RCC, 0x400, *self.reg("rcc")),
                (GPIOA, 0x400, *self.reg("gpioa")), (GPIOC, 0x400, self.gpioc_r, lambda *a: None),
                (GPIOF, 0x400, self.gpiof_r, self.gpiof_w)]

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

    def offs(self, pin):
        """the times the pin went low"""
        return [us for us, p, on in self.pins if p == pin and not on]


LAST = {}


def play(air, keys=(), keypad=(), rx_hz=440_850_000, level=7, settings=None, read_us=20, **defs):
    """keys: spans while the core says a key is down; keypad: (from_s, to_s, "*" | "#" | "M") held on
    the matrix (also a key down for the core; M is MENU)"""
    code, entry = build("pigrx", **defs)
    board, tx, led, tunes, lcd = Board(), {}, [], [], {} if level >= 6 else None
    board.keypad = [(int(a * 1e6), int(b * 1e6), k) for a, b, k in keypad]
    keys = list(keys) + [(a, b) for a, b, _ in board.keypad]
    ret, said, regs, _ = run({**START, 0x47: 0x6140}, code=(code, entry), level=level, lcd=lcd,
                             spare=BLOCK - len(code), count=2_000_000_000, rx_hz=rx_hz, tx=tx, fsk=air,
                             keys=keys, mmio=board.mmio(), gpiob=board.gpiob, pb_idr=board.pb_idr, led=led,
                             settings=settings, read_us=read_us,
                             tune=lambda hz, wide, us: tunes.append((hz, wide)))
    LAST["lcd"] = lcd
    return ret, said, board, tx, led, tunes, regs


def big_font():
    """pigrx.c's big font: {char: 5 columns, bit 0 the top row}"""
    src = open(SRC).read()
    chars = re.search(r'BIG_CH\[\] = "([^"]*)"', src).group(1)
    body = src[src.index("BIG[][5] = {"):]
    body = body[:body.index("};")]
    cols = [int(x, 16) for x in re.findall(r"0x([0-9A-F]{2})", body)]
    return {c: cols[5 * i:5 * i + 5] for i, c in enumerate(chars)}


def big_rows(top, bottom):
    """the 30 bitmap rows (16 bytes each) of two big lines as pigrx.c draws them"""
    font, bm = big_font(), [bytearray(16) for _ in range(30)]
    for y0, text in ((0, top), (15, bottom)):
        x = ((128 - (len(text) * 12 - 2)) >> 1) & ~1
        for ch in text:
            for c, col in enumerate(font[ch]):
                for r in range(7):
                    if col >> r & 1:
                        for dx in (0, 1):
                            for dy in (0, 1):
                                px, py = x + 2 * c + dx, y0 + 2 * r + dy
                                bm[py][px >> 3] |= 0x80 >> (px & 7)
            x += 12
    return [bytes(r) for r in bm]


def frames_showing(top, bottom):
    want = big_rows(top, bottom)
    return [f for f in LAST["lcd"]["frames"] if f["wf"] == want]


def quiet_keys(at):
    """the silencing from at (s): * held 3.3 s, let go 0.5 s, # held 3.3 s"""
    return [(at, at + 3.3, "*"), (at + 3.8, at + 7.1, "#")]


def pig(seq, text):
    return frame(DATA, seq, b"PIG " + text)


@need_clang
def test_fits_a_module():
    code, entry = build("pigrx")
    assert len(code) <= BLOCK and entry == 16, len(code)


@need_clang
def test_alert_rings_until_star_then_hash():
    a = b"ALERT TEMP=1.20 THRESH=2.00 U=F"
    air = LinkAir([(2_000_000, pig(1, a), False)])
    ret, said, board, tx, led, tunes, regs = play(air, keypad=quiet_keys(20), PIG_SECONDS=14)
    assert ret == 1, said
    assert said[0] == "pig start hz=440850000 baud=1200" and not tunes   # the pager's own: no tune
    assert all({r: w.get(r) for r in LISTEN} == LISTEN for w in air.heard_with), air.heard_with
    assert "pig rx ALERT q=01 r=-40 w=1" in said and "pig t " + a.decode() in said
    i = said.index("pig alarm ALERT")
    assert said[i + 1] == "pig dup q=01", said                         # the copy, heard while ringing
    assert said[i + 2] == "pig quiet *", said
    q = [l for l in said if l.startswith("pig quiet ALERT ms=")]
    assert len(q) == 1 and 23_000 < int(q[0].split("=")[1]) < 27_000, said   # from ~3.2 s to ~27 s
    assert said[-1] == "pig end rx=01 rings=01 bad=00", said
    assert "log" not in tx                                              # never keyed
    # one alarm, rung past PIG_SECONDS (14 s) until # had been held 3 s (at 26.8 s)
    spk = board.spans("spk")
    assert len(spk) == 1
    t_on, t_off = spk[0]
    assert 2.5 < t_on / 1e6 < 4.5 and 26.8 < t_off / 1e6 < 27.5, (t_on, t_off)
    v = np.array([x for us, x in board.ccr4 if t_on <= us < t_off])
    assert v.min() >= 1000 - 900 and v.max() <= 1000 + 900 and v.max() - v.min() > 1200
    # wheeks all the way: no gap longer than a round's pauses
    loud = np.array([us for us, x in board.ccr4 if t_on <= us < t_off and abs(x - 1000) > 300])
    assert loud[0] - t_on < 200_000 and t_off - loud[-1] < 1_500_000 and np.diff(loud).max() < 1_200_000
    # the flashlight strobes at about 8 Hz all through, and is dark after
    light = board.spans("light")
    assert len(light) >= 8 * 22 and all(t_on - 50_000 <= a and b <= t_off + 50_000 for a, b in light)
    assert not board.odr & LIGHT and not board.odr & SPK
    # the backlight blinks about twice a second all through, and is on after
    offs = board.offs("backlight")
    assert len(offs) >= 2 * 22 and all(t_on - 50_000 <= t <= t_off for t in offs)
    assert board.backlight
    assert [on for _, on in led] == [1, 0]
    # the chip's audio is back, TIM1 stopped, the pins as found
    assert regs[0x47] == 0x6140 and not board.tim.get(0x00, 0) & 1
    assert board.gpioa == {0x00: 0x2800_0000, 0x08: 0x0C00_0000, 0x24: 0x0000_0110}
    assert board.rcc[0x18] == 0x0000_0201
    assert not board.rows_low
    # the screen: TOO COLD and 34.2 F (1.20 C) in big letters, the limit, the directions
    fr = frames_showing("TOO COLD", "34.2`F")
    assert fr, [f["text"] for f in LAST["lcd"]["frames"]]
    assert fr[0]["text"][0] == "PIG RX 1  RINGS 0" and fr[0]["text"][1] == "LIMIT 35.6 F"
    assert fr[0]["text"][5] == "HOLD * 3S, THEN # 3S"
    assert any(f["text"][5] == "NOW HOLD # FOR 3S" for f in fr)
    end = LAST["lcd"]["frames"][-1]
    assert end["text"][1] == "SILENCED" and end["text"][5] == "HOLD A KEY: END"
    assert frames_showing("LISTENING", "")


@need_clang
def test_wrong_presses_do_not_silence():
    air = LinkAir([(2_000_000, pig(1, b"FAULT BME280_LOST"), False)])
    keypad = [(6, 8, "*"),                       # * only 2 s
              (9, 13, "#"),                      # # first
              (14, 17.5, "*"), (28.5, 32, "#"),  # # 11 s after * let go: too late
              (33, 36.5, "*"), (37, 38, "#"),    # # only 1 s (then * again keeps the step open)
              ] + quiet_keys(40)
    ret, said, board, *_ = play(air, keypad=keypad, PIG_SECONDS=10)
    assert said.count("pig quiet *") == 2 and said.count("pig quiet reset") == 1, said
    q = [l for l in said if l.startswith("pig quiet FAULT")]
    assert len(q) == 1 and ret == 1, said
    t_on, t_off = board.spans("spk")[0]
    assert 46.8 < t_off / 1e6 < 47.5, t_off
    assert frames_showing("SENSOR", "FAULT")


@need_clang
def test_the_silencing_keys_do_not_end_it():
    air = LinkAir([(2_000_000, pig(1, b"ALERT TEMP=1.20 THRESH=2.00 U=F"), False)])
    keypad = [(10, 13.3, "*"), (13.8, 19, "#")]  # # held 2 s past the silence
    ret, said, board, *_ = play(air, keypad=keypad, PIG_SECONDS=30)
    assert ret == 1 and said[-1] == "pig end rx=01 rings=01 bad=00", said
    # it ended at PIG_SECONDS, not when # had been held a second more
    assert board.spans("spk")[0][1] / 1e6 < 17.5


@need_clang
def test_lost_link_latches_with_the_last_temperature():
    air = LinkAir([(2_000_000, pig(1, b"LOST BT TEMP=18.20 U=F"), False)])
    ret, said, *_ = play(air, keypad=quiet_keys(12), PIG_SECONDS=10)
    assert "pig alarm LOST" in said and any(l.startswith("pig quiet LOST") for l in said), said
    fr = frames_showing("BT LINK", "LOST!")
    assert fr and fr[0]["text"][1] == "LAST 64.8 F", [f["text"] for f in LAST["lcd"]["frames"]]


@need_clang
def test_lost_link_without_a_temperature():
    air = LinkAir([(2_000_000, pig(1, b"LOST BT TEMP=NA U=F"), False)])
    ret, said, *_ = play(air, keypad=quiet_keys(12), PIG_SECONDS=10)
    fr = frames_showing("BT LINK", "LOST!")
    assert fr and fr[0]["text"][1] == "NO P4 FOR 2 MIN", [f["text"] for f in LAST["lcd"]["frames"]]


@need_clang
def test_a_newer_alarm_takes_over_and_a_clear_shows_while_ringing():
    air = LinkAir([(2_000_000, pig(1, b"ALERT TEMP=1.20 THRESH=2.00 U=C"), False),
                   (12_000_000, pig(2, b"LOST BT"), False),
                   (22_000_000, pig(3, b"CLEAR TEMP=3.40 U=C"), False)])
    ret, said, board, *_ = play(air, keypad=quiet_keys(32), PIG_SECONDS=10)
    assert "pig rx LOST q=02 r=-40 w=1" in said and "pig rx CLEAR q=03 r=-40 w=1" in said, said
    assert said.count("pig alarm ALERT") == 1 and not any(l.startswith("pig ring") for l in said), said
    assert any(l.startswith("pig quiet LOST ms=") for l in said), said      # LOST took over the ring
    assert len(board.spans("spk")) == 1
    assert frames_showing("TOO COLD", "1.2`C") and frames_showing("BT LINK", "LOST!")
    fr = frames_showing("TEMP OK", "3.4`C")
    assert fr and fr[0]["text"][1] == "RINGING: BT LINK LOST", fr[0]["text"]


@need_clang
def test_clear_and_link_ok_ring_once():
    air = LinkAir([(2_000_000, pig(5, b"CLEAR TEMP=3.40 U=F"), False),
                   (12_000_000, pig(6, b"LINK OK"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=20)
    assert ret == 2, said
    assert "pig ring CLEAR" in said and "pig ring LINK" in said and not any("alarm" in l for l in said)
    assert said[-1].startswith("pig end rx=02 rings=02"), said
    assert len(board.spans("spk")) == 2 and not board.offs("backlight")
    assert frames_showing("TEMP OK", "38.1`F") and frames_showing("BT LINK", "OK")


@need_clang
def test_test_latches_and_shows_the_temperature():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50 U=F"), False)])
    ret, said, board, *_ = play(air, keypad=quiet_keys(8), PIG_SECONDS=5)
    assert "pig alarm TEST" in said and any(l.startswith("pig quiet TEST") for l in said), said
    assert frames_showing("TEST", "70.7`F")


@need_clang
def test_test_rings_once_when_not_latched():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=9, PIG_LATCH_TEST=0)
    assert "pig ring TEST" in said and ret == 1, said
    assert frames_showing("TEST", "21.5`C")


@need_clang
def test_pitch_sweeps_up_like_a_wheek():
    air = LinkAir([(2_000_000, pig(1, b"TEST TEMP=21.50"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=9, PIG_LATCH_TEST=0)
    assert "pig ring TEST" in said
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
def test_the_wheek_keeps_its_pitch_while_listening():
    """the alarm reads the receiver every 4th block (no wait), with the radio's 117 us reads"""
    air = LinkAir([(2_000_000, pig(1, b"FAULT BME280_LOST"), False)])
    ret, said, board, *_ = play(air, keypad=quiet_keys(8), PIG_SECONDS=5, read_us=117)
    assert any(l.startswith("pig quiet FAULT") for l in said), said
    t_on, t_off = board.spans("spk")[0]
    us = np.array([u for u, x in board.ccr4 if t_on <= u < t_on + 2_000_000], float)
    rate = (len(us) - 1) / ((us[-1] - us[0]) / 1e6)
    assert 15_000 < rate < 16_500, rate


@need_clang
def test_second_copy_is_not_rung_but_a_new_one_is():
    air = LinkAir([(2_000_000, pig(5, b"CLEAR TEMP=3.40"), False),
                   (12_000_000, pig(6, b"CLEAR TEMP=3.50"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=20)
    assert ret == 2 and said.count("pig ring CLEAR") == 2, said
    assert len(board.spans("spk")) == 2


@need_clang
def test_other_link_packets_are_said_not_rung():
    air = LinkAir([(2_000_000, frame(DATA, 1, b"K6 BEACON 00"), False),
                   (8_000_000, frame(ECHO, 2, b"E:PIG ALERT"), False),
                   (14_000_000, pig(3, b"HELLO THERE"), False),
                   (20_000_000, pig(4, b"HB TEMP=1.00 U=F"), False)])
    ret, said, board, tx, *_ = play(air, PIG_SECONDS=26)
    assert ret == 0 and not board.spans("spk") and "log" not in tx, said
    assert "pig other D q=01 n=0c" in said and "pig other E q=02 n=0b" in said
    assert "pig other D q=03 n=0f" in said and "pig other D q=04 n=14" in said


@need_clang
def test_either_byte_order_and_inverted():
    air = LinkAir([(2_000_000, pig(1, b"CLEAR TEMP=21.50"), True),
                   (10_000_000, bytes(x ^ 0xFF for x in pig(2, b"CLEAR TEMP=21.60")), False)])
    ret, said, *_ = play(air, PIG_SECONDS=18)
    assert "pig rx CLEAR q=01 r=-40 w=2" in said and "pig rx CLEAR q=02 r=-40 w=3" in said, said


@need_clang
def test_a_held_key_ends_it():
    ret, said, board, tx, *_ = play(LinkAir(), keys=[(3_000_000, 6_000_000)], PIG_SECONDS=60)
    assert said[-1] == "pig end rx=00 rings=00 bad=00" and ret == 0


@need_clang
def test_two_metres_tunes_there():
    air = LinkAir([(2_000_000, pig(1, b"CLEAR TEMP=21.50"), False)])
    ret, said, board, tx, led, tunes, _ = play(air, PIG_SECONDS=9, PIG_HZ="145550000u")
    assert said[0] == "pig start hz=145550000 baud=1200" and tunes == [(145_550_000, 1)], (said, tunes)
    assert ret == 1


@need_clang
def test_2400_build_still_reads_minilinks_rate():
    air = LinkAir([(2_000_000, pig(1, b"CLEAR TEMP=21.50"), False)], baud=2400)
    ret, said, *_ = play(air, PIG_SECONDS=9, PIG_BAUD=2400)
    assert said[0] == "pig start hz=440850000 baud=2400" and ret == 1, said
    assert air.heard_with[0][0x72] == 0x60CB and air.heard_with[0][0x58] == 0x00E9


@need_clang
def test_a_2400_packet_is_not_read_at_1200():
    air = LinkAir([(2_000_000, pig(1, b"CLEAR TEMP=21.50"), False)], baud=2400)
    ret, said, *_ = play(air, PIG_SECONDS=9)
    assert ret == 0 and not any(l.startswith("pig rx") for l in said), said


@need_clang
def test_runs_on_an_image_without_screen_or_led():
    air = LinkAir([(2_000_000, pig(1, b"ALERT TEMP=1.20 THRESH=2.00"), False)])
    ret, said, board, tx, led, *_ = play(air, level=2, keypad=quiet_keys(8), PIG_SECONDS=5)
    assert ret == 1 and not led and any(l.startswith("pig quiet ALERT") for l in said), said
    assert board.offs("backlight") and board.backlight


@need_clang
def test_holds_the_backlight_setting_while_it_blinks():
    air = LinkAir([(2_000_000, pig(1, b"ALERT TEMP=1.20 THRESH=2.00"), False)])
    settings = {"light": 3}
    ret, said, *_ = play(air, level=10, settings=settings, keypad=quiet_keys(8), PIG_SECONDS=5)
    assert [(i, v, s) for _, i, v, s in settings["log"]] == [(0, -1, 0), (0, 0, 0), (0, 3, 0)]
    assert settings["light"] == 3 and not settings.get("saves")


@need_clang
def test_bench_build_stops_by_itself():
    air = LinkAir([(2_000_000, pig(1, b"LOST BT TEMP=NA U=F"), False),
                   (30_000_000, pig(2, b"LINK OK"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=40, PIG_BENCH_QUIET_S=10)
    q = [l for l in said if l.startswith("pig quiet LOST")]
    assert len(q) == 1 and q[0].endswith(" bench") and 10_000 <= int(q[0].split("=")[1].split()[0]) < 16_000, said
    assert "pig ring LINK" in said and ret == 2, said


@need_clang
def test_fits_with_room_for_its_state():
    code, _ = build("pigrx")
    assert BLOCK - len(code) > 1200, len(code)


@need_clang
@pytest.mark.parametrize("defs", [
    {"PIG_AFSK": 1},
    {"PIG_AFSK": 1, "PIG_ARM": 1},
])
def test_afsk_builds_fit_a_module(defs):
    """-D PIG_AFSK=1 (the cross-band repeater's AFSK, afskrx.h; its receiver has its own host test,
    pigalarm blowfang/host/afskrx_check.py), alone and armed: inside the module block"""
    code, entry = build("pigrx", **defs)
    assert len(code) <= BLOCK and entry == 16, len(code)


@need_clang
def test_armed_build_fits_a_module():
    code, entry = build("pigrx", PIG_ARM=1)
    assert len(code) <= BLOCK and entry == 16, len(code)


@need_clang
def test_armed_key_go_cues_then_listens_and_rings():
    a = b"ALERT TEMP=1.20 THRESH=2.00"
    air = LinkAir([(9_000_000, pig(1, a), False)])
    ret, said, board, tx, *_ = play(air, keys=[(1_000_000, 1_100_000)], keypad=quiet_keys(13), PIG_ARM=1,
                                    PIG_SECONDS=12)
    assert said[:3] == [
        "ARM ready name=PIGALARM go=any dtmf=-1 cue=1 wait_s=1800",
        "ARM go via=key s=1",
        "ARM cue rc=0",
    ], said
    assert said[3] == "pig start hz=440850000 baud=1200", said
    assert "pig alarm ALERT" in said and said[-1] == "pig end rx=01 rings=01 bad=00", said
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


@need_clang
def test_stay_ends_only_on_menu():
    """-D PIG_STAY=1: past PIG_SECONDS, through MENU while ringing and * held a long time, still
    listening; MENU outside an alarm ends it"""
    air = LinkAir([(2_000_000, pig(1, b"ALERT TEMP=1.20 THRESH=2.00 U=F"), False),
                   (24_000_000, pig(2, b"CLEAR TEMP=3.00 U=F"), False)])
    keypad = [(5, 5.5, "M")]                     # MENU while it rings: no end
    keypad += quiet_keys(8)                      # silenced at ~15.1 s
    keypad += [(17, 21, "*")]                    # another key held 4 s: no end
    keypad += [(34, 34.5, "M")]                  # MENU: the end
    ret, said, board, tx, *_ = play(air, keypad=keypad, PIG_SECONDS=5, PIG_STAY=1)
    assert "pig ring CLEAR" in said, said        # still listening at 24 s, past PIG_SECONDS
    assert said[-2:] == ["pig menu", "pig end rx=02 rings=02 bad=00"], said
    assert ret == 2 and "log" not in tx and not board.rows_low
    frames = LAST["lcd"]["frames"]
    assert frames[0]["text"][5] == "MENU TWICE: MODULES", frames[0]["text"]
    assert any(f["text"][5] == "HOLD * 3S, THEN # 3S" for f in frames)


@need_clang
def test_menu_in_the_plain_build_is_any_key():
    """without PIG_STAY, MENU is a key like any other: held a second, it ends the module"""
    air = LinkAir([])
    ret, said, *_ = play(air, keypad=[(3, 4.5, "M")], PIG_SECONDS=20)
    assert "pig menu" not in said and said[-1] == "pig end rx=00 rings=00 bad=00", said


# ---- the heartbeat watch (Jeff, 2026-12-15): the Mini sends PIG BEAT every 5 min; past 6 min with
# nothing heard the K6 pings every 15 s with one flash and shows a radar icon, at 12 min it rings
# HEARTBEAT? until * then #; a heartbeat after a loss purrs and shows HEARTBEAT OK. The tests run
# it on short windows: lost at 10 s, a ping every 5 s, the alarm at 30 s.
BEAT = dict(PIG_WATCH=1, PIG_BEAT_PING_MS="10000u", PIG_BEAT_ALARM_MS="30000u", PIG_PING_EVERY_MS="5000u")
RADAR = [0x00C0, 0x0738, 0x0C0C, 0x1816, 0x1022, 0x1042, 0x20C1,
         0x20C1, 0x1302, 0x1302, 0x1806, 0x0C0C, 0x0738, 0x00C0]


def frames_radar(top, bottom):
    """the frames showing two big lines and the radar icon at the top right"""
    want = [bytearray(r) for r in big_rows(top, bottom)]
    for i, v in enumerate(RADAR):
        want[i][14] |= (v << 2) >> 8 & 0xFF
        want[i][15] |= (v << 2) & 0xFF
    want = [bytes(r) for r in want]
    return [f for f in LAST["lcd"]["frames"] if f["wf"] == want]


@need_clang
def test_watch_fits_the_resident_module():
    code, entry = build("pigrx", PIG_STAY=1, PIG_AFSK=1)
    assert len(code) <= BLOCK and entry == 16, len(code)


@need_clang
def test_no_heartbeat_pings_then_rings_heartbeat():
    ret, said, board, tx, *_ = play(LinkAir([]), keypad=quiet_keys(33), PIG_SECONDS=46, **BEAT)
    lost = [l for l in said if l.startswith("pig beat lost ms=")]
    assert len(lost) == 1 and 10_000 <= int(lost[0].split("=")[1]) < 10_500, said
    i, j = said.index(lost[0]), said.index("pig alarm NOBEAT")
    assert said[i + 1:j] == ["pig ring PING"] * 4, said          # at 10, 15, 20, 25 s
    q = [l for l in said if l.startswith("pig quiet NOBEAT ms=")]
    assert len(q) == 1, said
    # silenced at ~39.8 s (# held 3 s from 36.8 s): the clock starts again, so nothing more rings before the end at 46 s
    assert said[said.index(q[0]) + 1:] == ["pig end rx=00 rings=01 bad=00"], said
    assert "log" not in tx
    # each ping: one short flash, not the strobe
    light = board.spans("light")
    pings = [(a, b) for a, b in light if a < 29_000_000]
    assert len(pings) == 4 and all(b - a < 200_000 for a, b in pings), pings
    assert [round(a / 5e6) for a, _ in pings] == [2, 3, 4, 5], pings
    # and a sound: the speaker on for each ping (under 2 s), then the alarm's long ring
    spk = board.spans("spk")
    assert len(spk) == 5 and all(b - a < 2_000_000 for a, b in spk[:4]), spk
    assert 29.5 < spk[4][0] / 1e6 < 31.5 and 39.5 < spk[4][1] / 1e6 < 41, spk
    # the screen: the radar icon from the loss on, NO BEAT, then HEARTBEAT? while it rings
    assert frames_radar("NO BEAT", "0 MIN")
    fr = frames_radar("HEARTBEAT?", "0 MIN")
    assert fr and fr[0]["text"][1] == "LAST NONE", [f["text"] for f in LAST["lcd"]["frames"]]
    assert fr[0]["text"][5] == "HOLD * 3S, THEN # 3S"


@need_clang
def test_heartbeat_is_quiet_and_keeps_the_watch_off():
    air = LinkAir([(2_000_000, pig(1, b"BEAT TEMP=21.50 U=F"), False),
                   (11_000_000, pig(2, b"BEAT TEMP=21.40 U=F"), False),
                   (20_000_000, pig(3, b"BEAT TEMP=21.30 U=F"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=28, **BEAT)
    assert "pig rx BEAT q=03 r=-40 w=1" in said, said
    assert not [l for l in said if l.startswith(("pig beat", "pig ring", "pig alarm"))], said
    assert said[-1] == "pig end rx=03 rings=00 bad=00" and ret == 0, said
    assert not board.spans("spk") and not board.spans("light")
    end = LAST["lcd"]["frames"][-1]
    assert end["text"][0] == "PIG RX 3  RINGS 0" and end["text"][1] == "HEARTBEAT OK" and end["wf"] == big_rows("LISTENING", ""), end["text"]


@need_clang
def test_heartbeat_after_a_loss_purrs_heartbeat_ok():
    air = LinkAir([(16_000_000, pig(1, b"BEAT TEMP=21.50 U=F"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=24, **BEAT)
    assert said.count("pig ring PING") == 2, said                # at 10 and 15 s
    i = said.index("pig beat ok")
    assert said[i + 1:i + 3] == ["pig rx BEAT q=01 r=-40 w=1", "pig t BEAT TEMP=21.50 U=F"], said
    assert said[i + 3] == "pig ring BEAT", said                  # the purr, once
    assert "pig ring PING" not in said[i:], said                 # the watch is quiet again
    assert said[-1] == "pig end rx=01 rings=01 bad=00", said
    assert frames_showing("HEARTBEAT", "OK")                     # and the radar icon gone
    assert not frames_radar("HEARTBEAT", "OK")
    # the purr: a low hum, under 2 s
    t_on, t_off = board.spans("spk")[-1]
    assert t_off - t_on < 2_000_000, (t_on, t_off)


@need_clang
def test_any_alert_counts_as_a_heartbeat():
    air = LinkAir([(8_000_000, pig(1, b"CLEAR TEMP=3.00 U=F"), False),
                   (16_000_000, pig(2, b"CLEAR TEMP=3.10 U=F"), False)])
    ret, said, *_ = play(air, PIG_SECONDS=24, **BEAT)
    assert not [l for l in said if l.startswith(("pig beat", "pig alarm"))], said
    assert "pig ring PING" not in said and said.count("pig ring CLEAR") == 2, said


# ---- the repeater battery (Jeff, 2026-12-15): the P4 reads its BMS over BLE; BATT LOW latches like
# ALERT, BATT OK rings once, and BEAT's B= shows the charge between alarms
@need_clang
def test_battery_low_latches_and_ok_rings_once():
    air = LinkAir([(2_000_000, pig(1, b"BATT LOW SOC=9 MIN=10 V=12.85"), False),
                   (22_000_000, pig(2, b"BATT OK SOC=16 MIN=10 V=13.20"), False)])
    ret, said, board, *_ = play(air, keypad=quiet_keys(12), PIG_SECONDS=30)
    assert "pig alarm BATT" in said and any(l.startswith("pig quiet BATT ms=") for l in said), said
    assert "pig ring BATTOK" in said and said[-1] == "pig end rx=02 rings=02 bad=00", said
    fr = frames_showing("BATTERY", "9%")
    assert fr and fr[0]["text"][1] == "MIN 10%  12.85V", [f["text"] for f in LAST["lcd"]["frames"]]
    assert fr[0]["text"][5] == "HOLD * 3S, THEN # 3S"
    ok = frames_showing("BATTERY", "OK 16%")
    assert ok and ok[0]["text"][1] == "MIN 10%  13.20V", [f["text"] for f in LAST["lcd"]["frames"]]


@need_clang
def test_battery_ok_while_low_rings_keeps_ringing():
    air = LinkAir([(2_000_000, pig(1, b"BATT LOW SOC=9 MIN=10"), False),
                   (8_000_000, pig(2, b"BATT OK SOC=16 MIN=10"), False)])
    ret, said, *_ = play(air, keypad=quiet_keys(16), PIG_SECONDS=10)
    assert said.count("pig alarm BATT") == 1 and any(l.startswith("pig quiet BATT ms=") for l in said), said
    fr = frames_showing("BATTERY", "OK 16%")
    assert fr and fr[0]["text"][1] == "RINGING: BATTERY LOW", [f["text"] for f in LAST["lcd"]["frames"]]


@need_clang
def test_beat_shows_the_battery():
    air = LinkAir([(2_000_000, pig(1, b"BEAT TEMP=21.50 U=F B=87"), False)])
    ret, said, board, *_ = play(air, PIG_SECONDS=8, **BEAT)
    assert not board.spans("spk") and said[-1] == "pig end rx=01 rings=00 bad=00", said
    assert LAST["lcd"]["frames"][-1]["text"][1] == "BATTERY 87%"
    # lost, then the radar screen keeps the last charge
    air = LinkAir([(2_000_000, pig(1, b"BEAT TEMP=21.50 U=F B=87"), False)])
    ret, said, *_ = play(air, PIG_SECONDS=16, **BEAT)
    fr = frames_radar("NO BEAT", "0 MIN")
    assert fr and fr[0]["text"][1] == "LAST NONE B=87%", [f["text"] for f in LAST["lcd"]["frames"]]


@need_clang
def test_battery_low_by_volts_shows_the_volts():
    """the BMS's charge can drift (12-15: 95% at 11.60 V), so the P4 also trips on the pack voltage
    (VMIN=): then the big line is the volts, the small one the limit and the charge"""
    air = LinkAir([(2_000_000, pig(1, b"BATT LOW SOC=95 V=11.60 VMIN=12.00"), False),
                   (22_000_000, pig(2, b"BATT OK SOC=96 V=12.60 VMIN=12.00"), False)])
    ret, said, *_ = play(air, keypad=quiet_keys(12), PIG_SECONDS=30)
    assert "pig alarm BATT" in said and "pig ring BATTOK" in said, said
    fr = frames_showing("BATTERY", "11.60V")
    assert fr and fr[0]["text"][1] == "VMIN 12.00V  95%", [f["text"] for f in LAST["lcd"]["frames"]]
    ok = frames_showing("BATTERY", "OK 12.60V")
    assert ok and ok[0]["text"][1] == "VMIN 12.00V  96%", [f["text"] for f in LAST["lcd"]["frames"]]

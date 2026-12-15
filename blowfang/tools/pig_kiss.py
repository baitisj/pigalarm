#!/usr/bin/env python3
"""Send a PigAlarm alert onto the 70 cm link from the bench, without the ESP32-P4 or the Mini's
NUS module: write it as a KISS data frame to a modem's TCP port, and the modem sends it as a
link packet (c/k6/mod/minilink.h) that a K6 running pigrx.c rings for. The relay's link runs at
1200 baud (pigrx.c PIG_BAUD, the Mini's LINK_BAUD), so the modem must too: --baud 1200.

    # the Pluto as the link's far end (tools/pluto_minilink.py) at the relay's 1200 baud,
    # in one shell:
    python3 tools/pluto_bench.py tnc --kiss-port 8130 --cmd-port 8330 --baud 1200 --minutes 10
    # and in another:
    python3 tools/pig_kiss.py ALERT TEMP=1.20 THRESH=2.00
    python3 tools/pig_kiss.py --port 8130 TEST TEMP=21.50

The data is pigmsg.h's: "PIG " and the PigAlarm line, upper case, at most 40 bytes. The modem
keeps the bench's rules (70 cm, its gain limit, AG7EW in Morse on every over).
SPDX-License-Identifier: MIT"""
import argparse
import socket

FEND, FESC, TFEND, TFESC = 0xC0, 0xDB, 0xDC, 0xDD
KINDS = ("ALERT", "FAULT", "CLEAR", "TEST")
ML_MAX = 40


def payload(words):
    """the link packet's data for a PigAlarm line (pigmsg.h pig_from_line)"""
    line = " ".join(words).strip().upper()
    if line.split(" ")[0] not in KINDS:
        raise SystemExit(f"pig_kiss: the line must start with one of {', '.join(KINDS)}")
    data = ("PIG " + line).encode("ascii", "replace")[:ML_MAX]
    return data.rstrip(b" ")


def kiss(data, port=0):
    out = bytearray([FEND, (port & 15) << 4])
    for b in data:
        out += bytes([FESC, TFEND]) if b == FEND else bytes([FESC, TFESC]) if b == FESC else bytes([b])
    out.append(FEND)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("line", nargs="+", help="the PigAlarm line, e.g. ALERT TEMP=1.20 THRESH=2.00")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8130, help="the modem's KISS TCP port (8130)")
    a = ap.parse_args()
    data = payload(a.line)
    with socket.create_connection((a.host, a.port), timeout=5) as s:
        s.sendall(kiss(data))
    print(f"pig_kiss: sent {data.decode()!r} to {a.host}:{a.port}")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Where each audio block's time goes, part by part, on both cores (a profiling build: OM_PROF=1 ./build.sh).

  fm1_parts.py [SECONDS] [idle] [nobudget]
                                    start the sums again, wait SECONDS (default 30) while you play, then print each
                                    part's average and longest, the first core's longest render part by part, and
                                    the second core's longest job part by part.
                                    idle: the pad isn't handed to the second core (it stays idle, the pad is
                                    silent), to see what the first core's parts cost without the second core
                                    reading the flash beside it.
                                    nobudget: Bowed's players without their budget of work a block (with it, the
                                    quietest held old notes, then rough stroke starts, then players letting go are
                                    dropped past it)

Run it from the repository (it uses tools/fm1_install.py). Needs mido with python-rtmidi.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, "tools")
from fm1_install import PORT_RE, MidoBackend, nd_build, pack7, pair_output, unpack7  # noqa: E402,F401

PARTS = [
    (0, "first", "the block's frame, the rest of it (fade, mix-in, counts)"),
    (12, "first", "  commands and macros"),
    (13, "first", "  the pad's controls (pad_follow)"),
    (14, "first", "  the hand-over"),
    (10, "first", "  the pad's last stage: width, diffusion, filter (Bowed: here, the block before's)"),
    (15, "first", "  the LFOs"),
    (1, "first", "the drones"),
    (3, "first", "the lead and the arp"),
    (4, "first", "the effects"),
    (5, "first", "waiting for the second core"),
    (6, "first", "after it: the pad's copy, feedback, low cuts, output"),
    (7, "first", "the first core's whole render"),
    (8, "second", "the second core's whole job"),
    (9, "second", "  the bodies"),
    (11, "second", "  the sends"),
]
COUNTS = [
    (16, "Bowed players' work asked (units: 53 a player, +27 rough start, +26 turn, +22 held old note)"),
    (19, "  done, after the budget"),
    (17, "strokes begun"),
    (18, "blocks with the macros recomputed (average: the share of blocks)"),
]


def ask(link, body):
    q = b"\xF0" + pack7(bytes([0x00, 0x59, 0x77, len(body), 0, 0]) + body + bytes([~sum(body) & 0xFF])) + b"\xF7"
    for _ in range(3):                  # (the first query after the port opens is often lost)
        link.drain()
        link.send(q)
        t = time.monotonic() + 1.0
        while True:
            left = t - time.monotonic()
            if left <= 0:
                break
            p = link.read(left)
            d = p and unpack7(p[1:-1])
            if d and len(d) == 39 and d[:3] == b"\x00\x59\x77" and ~sum(d[6:38]) & 0xFF == d[38]:
                return [int.from_bytes(d[6 + 4 * i:10 + 4 * i], "little") for i in range(8)]
    sys.exit("fm1_parts: no reply (a build without OM_PROF?)")


def main():
    args = sys.argv[1:]
    idle = "idle" in args
    budget = "nobudget" not in args
    secs = next((float(a) for a in args if a.replace(".", "", 1).isdigit()), 30.0)
    be = MidoBackend()
    ins = [n for n in be.input_names() if PORT_RE.search(n)]
    if not ins:
        sys.exit("fm1_parts: no FM-1 found")
    link = be.open(ins[0], pair_output(ins[0], [n for n in be.output_names() if PORT_RE.search(n)]))
    run(link, idle, budget, secs)
    sys.stdout.flush()
    os._exit(0)                         # (closing the MIDI port can hang after the second core retires)


def run(link, idle, budget, secs):
    flags = (1 if idle else 0) | (0 if budget else 2)
    ask(link, bytes([0, flags]))
    print(f"measuring {secs:.0f} s" + (" with the second core idle (the pad silent)" if idle else "")
          + ("" if budget else " without Bowed's budget") + "; play now")
    time.sleep(secs)
    N = 20                              # four rows of N words (average, longest, longest render, longest job), a header
    ws = sum((ask(link, bytes([p])) for p in range((4 * N + 8 + 7) // 8)), [])
    hdr = ws[4 * N:4 * N + 7]
    if hdr[6] != N:
        sys.exit("fm1_parts: the reply's layout isn't this script's (an older profiling build?)")
    avg, peak, top, top2 = ws[0:N], ws[N:2 * N], ws[2 * N:3 * N], ws[3 * N:4 * N]
    n, fl, max_us, late, wait_us, ms = hdr[:6]
    print(f"build     {nd_build(link) or '(this firmware does not say)'}")
    print(f"blocks    {n} measured" + (" (second core idle)" if fl & 1 else "") + (" (no budget)" if fl & 2 else ""))
    print(f"since the start: longest block {max_us} us of 5804, late {late}, the first core waited {wait_us} us at most")
    print()
    print(f"{'part':60s} {'average':>9s} {'longest':>9s} {'in longest render':>18s} {'in longest job':>15s}")
    for k, core, name in PARTS:
        if core == "second" and k == 8:
            print()
        print(f"{name:60s} {avg[k] / 10:7.0f} us {peak[k] / 10:7.0f} us {top[k] / 10:15.0f} us {top2[k] / 10:12.0f} us")
    print()
    for k, name in COUNTS:
        print(f"{name:88s} {avg[k] / 100:9.2f} avg {peak[k]:7d} most {top[k]:6d} {top2[k]:6d}")
    print()
    print("(us of the 5,804 us block; longest is each part's own longest, not all in one block; the last two columns")
    print(" are the first core's longest render and the second core's longest job, part by part)")


if __name__ == "__main__":
    main()

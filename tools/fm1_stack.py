#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""How deep the FM-1's first core's stacks have gone since power-on, over USB-MIDI (read-only).

  fm1_stack.py      print the program's and the interrupts' stack: bytes used at the deepest, of how many

Both stacks are marked at power-on; what is used is the part whose marks are gone. Play it hard first (every page,
a save, a backup, the screen reader), then ask: the number only grows. Needs mido with python-rtmidi.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fm1_cpu import ask  # noqa: E402
from fm1_install import PORT_RE, MidoBackend, pair_output  # noqa: E402


def main():
    be = MidoBackend()
    ins = [n for n in be.input_names() if PORT_RE.search(n)]
    if not ins:
        sys.exit("fm1_stack: no FM-1 MIDI port")
    link = be.open(ins[0], pair_output(ins[0], [n for n in be.output_names() if PORT_RE.search(n)]))
    try:
        d = ask(link, 0x78)
    finally:
        link.close()
    if d is None or len(d) != 32:
        sys.exit("fm1_stack: no reply (a firmware without the stack report)")
    used, size, iused, isize, ms = (int.from_bytes(d[4 * i:4 * i + 4], "little") for i in range(5))
    print(f"up          {ms / 1000:.0f} s")
    print(f"program     {used} B used of {size} ({100 * used / size:.0f} %)")
    print(f"interrupts  {iused} B used of {isize} ({100 * iused / isize:.0f} %)")


if __name__ == "__main__":
    main()

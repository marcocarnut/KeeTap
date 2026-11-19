#!/usr/bin/env python3
"""Beep the piezo on a PAD_PROBE build (app: make PAD_PROBE=1).

  beep.py HZ [MS]                 one beep (default 300 ms)
  beep.py sweep FROM TO STEP [MS] a beep at each frequency, a pause between,
                                  each printed as it plays
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tk


def beep(fd, hz, ms):
    r = tk.ask(fd, 0x7D, 0, 4, bytes([hz & 0xFF, hz >> 8, ms & 0xFF, ms >> 8]))
    if r[0] != 0x7D:
        sys.exit('not a PAD_PROBE build')


def main():
    a = sys.argv[1:]
    fd = os.open(tk.find(), os.O_RDWR)
    if a and a[0] == 'sweep':
        lo, hi, step = int(a[1]), int(a[2]), int(a[3])
        ms = int(a[4]) if len(a) > 4 else 300
        for n, hz in enumerate(range(lo, hi + 1, step), 1):
            print('%2d: %d Hz' % (n, hz), flush=True)
            beep(fd, hz, ms)
            time.sleep(ms / 1000 + 0.4)
    else:
        beep(fd, int(a[0]), int(a[1]) if len(a) > 1 else 300)


if __name__ == '__main__':
    main()

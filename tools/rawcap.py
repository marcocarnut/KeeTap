#!/usr/bin/env python3
"""Capture raw entropy samples from an RNG_PROBE build (app: make RNG_PROBE=1).

  rawcap.py survey                    every ADC MUX code, AVcc and 2.56 V
                                      references: spread of 256 conversions
  rawcap.py adc MUX REF N OUT         N conversions (16-bit LE) to OUT
                                      (REF: 0 AREF, 1 AVcc, 3 internal 2.56 V)
  rawcap.py wdt N OUT                 N watchdog intervals' low bytes to OUT
"""
import os
import statistics
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tk


def adc(fd, mux, ref, n):
    out = []
    while len(out) < n:
        r = tk.ask(fd, 0x7B, mux | (ref << 14), min(16, n - len(out)))
        if r[0] != 0x7B:
            sys.exit('not an RNG_PROBE build')
        out += [r[4 + 2 * i] | r[5 + 2 * i] << 8 for i in range(r[3])]
    return out


def wdt(fd, n, progress=True):
    out, t0 = bytearray(), time.time()
    while len(out) < n:
        r = tk.ask(fd, 0x7C)
        if r[0] != 0x7C:
            sys.exit('not an RNG_PROBE build')
        out += r[4:4 + r[3]]
        if r[3] < 16:
            time.sleep(0.2)
        if progress and len(out) and int(time.time() - t0) % 30 == 0:
            print('\r%d/%d' % (len(out), n), end='', flush=True)
    print()
    return bytes(out[:n])


def main():
    a = sys.argv[1:]
    fd = os.open(tk.find(), os.O_RDWR)
    if a[0] == 'survey':
        for ref, name in ((1, 'AVcc'), (3, '2.56V')):
            for mux in range(64):
                v = adc(fd, mux, ref, 256)
                sd = statistics.pstdev(v)
                if sd > 0.6 or mux in (0x1E, 0x1F):
                    print('%-5s MUX %02X: mean %7.1f  sd %6.2f  range %4d..%4d  distinct %3d'
                          % (name, mux, statistics.mean(v), sd, min(v), max(v), len(set(v))),
                          flush=True)
    elif a[0] == 'adc':
        v = adc(fd, int(a[1], 0), int(a[2]), int(a[3]))
        open(a[4], 'wb').write(b''.join(x.to_bytes(2, 'little') for x in v))
        print('%d samples: mean %.1f sd %.2f distinct %d' % (len(v), statistics.mean(v),
                                                             statistics.pstdev(v), len(set(v))))
    elif a[0] == 'wdt':
        b = wdt(fd, int(a[1]))
        open(a[2], 'wb').write(b)
        print('%d intervals: distinct low bytes %d' % (len(b), len(set(b))))


if __name__ == '__main__':
    main()

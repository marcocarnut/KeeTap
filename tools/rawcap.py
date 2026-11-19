#!/usr/bin/env python3
"""Capture raw entropy samples from an RNG_PROBE build (app: make RNG_PROBE=1).

  rawcap.py survey                    every ADC MUX code, AVcc and 2.56 V
                                      references: spread of 256 conversions
  rawcap.py adc MUX REF N OUT         N conversions (16-bit LE) to OUT
                                      (REF: 0 AREF, 1 AVcc, 3 internal 2.56 V)
  rawcap.py inplace N OUT             N of the pool's own bandgap samples (low
                                      bytes, as absorbed and health-tested)
  rawcap.py wdt OUT                   this boot's 128 watchdog intervals (low
                                      bytes), appended to OUT
  rawcap.py pool                      the pool's status and 16 bytes of output
"""
import os
import statistics
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tk


def ask(fd, cmd, addr=0, n=0):
    """A request whose answer echoes it: another program on the board (the
    udev rule's digimacro-host, a page) can slip its own request between
    our SET and GET, and we would read its answer. Retried a few times."""
    for _ in range(20):
        r = tk.ask(fd, cmd, addr, n)
        if r[0] == cmd and (r[1] | r[2] << 8) == addr:
            return r
        time.sleep(0.05)
    sys.exit('no answer to 0x%02X: not an RNG_PROBE build?' % cmd)


def adc(fd, mux, ref, n):
    out = []
    while len(out) < n:
        r = ask(fd, 0x7B, mux | (ref << 14), min(16, n - len(out)))
        out += [r[4 + 2 * i] | r[5 + 2 * i] << 8 for i in range(r[3])]
    return out


def inplace(fd, n):
    out = bytearray()
    while len(out) < n:
        r = ask(fd, 0x7A)
        out += r[4:4 + r[3]]
        if r[3] < 32:
            time.sleep(0.02)
    return bytes(out[:n])


def wdt(fd):
    return b''.join(ask(fd, 0x79, at)[4:36] for at in range(0, 128, 32))


STATUS = {1: 'ascon ok', 2: 'seeded', 4: 'BANDGAP FAILED', 8: 'watchdog failed'}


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
    elif a[0] == 'inplace':
        b = inplace(fd, int(a[1]))
        open(a[2], 'wb').write(b)
        print('%d samples: distinct %d' % (len(b), len(set(b))))
    elif a[0] == 'wdt':
        b = wdt(fd)
        open(a[1], 'ab').write(b)
        print('128 intervals appended: distinct low bytes %d' % len(set(b)))
    elif a[0] == 'pool':
        r = ask(fd, 0x78)
        print('status %#x: %s; output %s' % (r[4], ', '.join(v for k, v in STATUS.items() if r[4] & k),
                                            r[5:21].hex(' ') if any(r[5:21]) else '(none: not ready)'))


if __name__ == '__main__':
    main()

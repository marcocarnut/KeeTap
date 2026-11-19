#!/usr/bin/env python3
"""The app's tests (M2): TapKey's app (DigiMacro on the 32U4) under its core
in sim32u4, the pad driven through the simulator's FIFO and the typing read
off the keyboard's interrupt endpoint over USB/IP.

  test_app.py [-k NAME]
"""
import os
import sys
import time

import test_core as tc
from test_core import check, ask, Sim
from usbip import Gone

HERE = tc.HERE
APP = os.path.join(HERE, '../app/tapkey.hex')
PAD = 'pad 13 700 950'          # the Beetle's pad: ADC13 (D10)

USAGE = {4 + i: c for i, c in enumerate('abcdefghijklmnopqrstuvwxyz')}
USAGE.update({0x1E + i: c for i, c in enumerate('1234567890')})
USAGE.update({0x2C: ' ', 0x28: '\n'})


def entry(code, keys):
    """A table entry: the header for a code of dots and dashes, the
    keystrokes (bit 7: Shift), the terminator."""
    bits = 0
    for c in code:
        bits = bits << 1 | (c == '-')
    return bytes([(bits << 3) | (len(code) - 1)]) + bytes(keys) + b'\0'


def text(s):
    out = []
    for c in s:
        for u, ch in USAGE.items():
            if ch == c.lower():
                out.append(u | (0x80 if c.isupper() else 0))
    return out


def eeprom(*entries):
    ee = bytearray(b'\xff' * 1024)
    t = b''.join(entries) + b'\xff'
    ee[:len(t)] = t
    return bytes(ee)


class AppSim(Sim):
    def __init__(self, name, ee):
        super().__init__(name, ee, files=[APP])

    def pad(self, cmd):
        with open(self.fifo, 'w') as f:
            f.write(cmd + '\n')


def typed(b, quiet=1.5, limit=10.0):
    """Collect keyboard reports until quiet for that long: the text typed."""
    out, down = '', b''
    sq = getattr(b, 'kbd_sq', None) or b.interrupt_in()
    b.kbd_sq = sq                       # left waiting for the next call
    end = time.time() + limit
    while time.time() < end:
        r = b.poll_done(sq, quiet)
        if r is None:
            break
        rep = r[2]
        if len(rep) == 6 and rep[0] == 1:
            for k in rep[3:]:
                if k and k not in down and k in USAGE:
                    ch = USAGE[k]
                    out += ch.upper() if rep[1] & 0x22 else ch
            down = rep[3:]
        sq = b.kbd_sq = b.interrupt_in()
    return out


def s_tap_and_hold():
    ee = bytearray(eeprom(entry('.', text('Hello')), entry('-', text('ab'))))
    ee[0x3C0:0x3C8] = b'KEYBYTES'       # stands for the signer's key
    ee = bytes(ee)
    sim = AppSim('app', ee)
    try:
        sim.connect()
        sim.pad(PAD)
        b = sim.power()                 # the app seeds the pad at power-on
        r = ask(b, tc.INFO)
        check(r[12] == 1 and r[13] == 17, 'the app runs: version %d' % r[13])
        check(r[5] | r[6] << 8 == 512, "EEPROM size as DigiMacro's map: %d" % (r[5] | r[6] << 8))
        check(not r[7] & 1, 'the window is shut')
        check(ask(b, tc.READ, 0, 8)[0] == tc.REFUSED, 'READ with the window shut: refused')
        time.sleep(1.0)                 # the pad's average settles
        sim.pad('tap 120')
        t = typed(b)
        check(t == 'Hello', 'a tap (a dot) types "%s"' % t)
        sim.pad('tap 450')
        t = typed(b)
        check(t == 'ab', 'a long tap (a dash) types "%s"' % t)
        sim.pad('tap 120')
        time.sleep(0.25)
        sim.pad('tap 120')
        t = typed(b)
        check(t == '', 'a code not in the table ("..") types nothing ("%s")' % t)
        sim.pad('hold 4500')
        time.sleep(5.0)
        r = ask(b, tc.INFO)
        check(r[7] & 1, 'a four-second hold opens the window (state %#x)' % r[7])
        r = ask(b, tc.READ, 0, 8)
        check(r[0] == tc.READ and r[4:12] == ee[:8], 'READ in the window: the table')
        r = ask(b, tc.READ, 0x3C0, 8)
        check(r[0] == tc.READ and r[4:12] == b'\xff' * 8,
              'READ above 512 (the key slot): 0xFF, not the key (%s)' % r[4:12])
        ask(b, tc.WRITE, 0x3C0, 4, b'\x11\x22\x33\x44')
    finally:
        sim.stop()
    k = open(os.path.join(sim.dir, 'eeprom.bin'), 'rb').read()[0x3C0:0x3C8]
    check(k == b'KEYBYTES', 'WRITE above 512: the key slot untouched (%s)' % k)


def s_tone():
    """{tone}: a macro types, plays notes, types on; the table walk steps
    over the notes whatever their bytes (0x80, 0x01 look like escapes)."""
    tone = [0x81, 0xF0, 3, 69, 30, 0x80, 20, 0x80, 0x01]
    ee = eeprom(entry('.', text('a') + tone + text('b')), entry('-', text('c')))
    sim = AppSim('tone', ee)
    try:
        sim.connect()
        sim.pad(PAD)
        b = sim.power()
        time.sleep(1.0)
        sim.pad('tap 120')
        t0 = time.time()
        t = typed(b, quiet=2.0)
        check(t == 'ab', 'a{tone}b types "%s" around the notes' % t)
        sim.pad('tap 450')
        t = typed(b)
        check(t == 'c', 'the entry after the notes is found: "%s"' % t)
    finally:
        sim.stop()


SCENARIOS = [s_tap_and_hold, s_tone]


def main():
    want = sys.argv[sys.argv.index('-k') + 1] if '-k' in sys.argv else None
    for s in SCENARIOS:
        if want and want not in s.__name__:
            continue
        print(s.__name__)
        try:
            s()
        except (Gone, AssertionError, OSError) as e:
            check(False, 'scenario stopped: %r' % (e,))
    print('PASS' if not tc.fails else 'FAIL (%d)' % tc.fails)
    return 1 if tc.fails else 0


if __name__ == '__main__':
    sys.exit(main())

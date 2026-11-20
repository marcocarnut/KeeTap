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
        check(r[12] == 1 and r[13] == 23, 'the app runs: version %d' % r[13])
        ser = b.string(3)
        spelled = ''.join('%X%X' % (c & 15, c >> 4) for c in r[21:31])
        check(ser == spelled, 'INFO\'s serial bytes spell the USB serial: %s, %s' % (spelled, ser))
        check(r[5] | r[6] << 8 == 960, 'EEPROM size: table and settings, 960: %d' % (r[5] | r[6] << 8))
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
              'READ of the key area (0x3C0): 0xFF, not the key (%s)' % r[4:12])
        ask(b, tc.WRITE, 0x3C0, 4, b'\x11\x22\x33\x44')
        # a backup's restore, crossing the signer's own bytes into the trim
        ask(b, tc.WRITE, 0x39C, 22, bytes(range(1, 23)))
        r = ask(b, tc.READ, 0x39C, 22)
        check(r[4:8] == bytes(range(1, 5)) and r[4 + 4:4 + 20] == b'\xff' * 16
              and r[24:26] == bytes([21, 22]),
              "WRITE across 0x3A0..0x3AF: around it written, the signer's own skipped (%s)"
              % r[4:26].hex())
    finally:
        sim.stop()
    k = open(os.path.join(sim.dir, 'eeprom.bin'), 'rb').read()[0x3C0:0x3C8]
    check(k == b'KEYBYTES', 'WRITE to the key area: untouched (%s)' % k)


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


def totp_midstates(key):
    """{totp}'s 40 bytes for a key: the HMAC-SHA1 midstates after the ipad
    and opad blocks, each five little-endian words, h4 first (as
    ../../tinytotp/mkkey.py and DigiMacro's table.js make them)."""
    import struct

    def compress(h, block):
        w = list(struct.unpack('>16I', block))
        for t in range(16, 80):
            x = w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16]
            w.append(((x << 1) | (x >> 31)) & 0xFFFFFFFF)
        a, b, c, d, e = h
        rol = lambda x, n: ((x << n) | (x >> (32 - n))) & 0xFFFFFFFF
        for t in range(80):
            if t < 20: f, k = (b & c) | (~b & d), 0x5A827999
            elif t < 40: f, k = b ^ c ^ d, 0x6ED9EBA1
            elif t < 60: f, k = (b & c) | (b & d) | (c & d), 0x8F1BBCDC
            else: f, k = b ^ c ^ d, 0xCA62C1D6
            a, b, c, d, e = (rol(a, 5) + f + e + k + w[t]) & 0xFFFFFFFF, a, rol(b, 30), c, d
        return [(x + y) & 0xFFFFFFFF for x, y in zip(h, (a, b, c, d, e))]

    iv = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0]
    k = key.ljust(64, b'\0')
    out = b''
    for pad in (0x36, 0x5C):
        h = compress(iv, bytes(x ^ pad for x in k))
        out += b''.join(struct.pack('<I', x) for x in reversed(h))
    return list(out)


def xtea(v, k):
    """XTEA, 32 cycles, little-endian words, as app/xtea.S."""
    import struct
    v0, v1 = struct.unpack('<2I', v)
    kk = struct.unpack('<4I', k)
    m, sm, d = 0xFFFFFFFF, 0, 0x9E3779B9
    for _ in range(32):
        v0 = (v0 + ((((v1 << 4) ^ (v1 >> 5)) + v1) ^ (sm + kk[sm & 3]))) & m
        sm = (sm + d) & m
        v1 = (v1 + ((((v0 << 4) ^ (v0 >> 5)) + v0) ^ (sm + kk[(sm >> 11) & 3]))) & m
    return struct.pack('<2I', v0, v1)


def clock_set_at_second(b, t, verb=0x6C):
    """CLOCK (count 4), sent as a second of the computer's begins."""
    time.sleep(1 - time.time() % 1)
    return ask(b, verb, 0, 4, t.to_bytes(4, 'little'))


def s_totp():
    rfc = totp_midstates(b'12345678901234567890')    # RFC 6238's SHA-1 key
    totp = [0x80, 0x7F] + rfc
    ee = eeprom(entry('.', totp), entry('-', totp + text('x')))
    sim = AppSim('totp', ee)
    try:
        sim.connect()
        sim.pad(PAD)
        b = sim.power()
        time.sleep(1.0)
        r = ask(b, 0x6C)
        check(r[0] == 0x6C and r[10] == 0, 'CLOCK read, no gate: not set yet')
        sim.pad('tap 450')
        t = typed(b)
        check(t == '000000', 'no clock: {totp}x types "000000" and stops there ("%s")' % t)
        check(ask(b, 0x6C, 0, 4, (1111111111).to_bytes(4, 'little'))[0] == tc.REFUSED,
              'CLOCK set without the hold: refused')
        sim.pad('hold 4500')
        time.sleep(5.0)
        r = clock_set_at_second(b, 1111111111)
        check(r[0] == 0x6C, 'CLOCK set in the window')
        r = ask(b, 0x6C)
        tt = int.from_bytes(r[4:8], 'little')
        check(r[10] == 1 and 1111111111 <= tt <= 1111111112, 'CLOCK reads it back: %d' % tt)
        sim.pad('tap 120')
        t = typed(b)
        check(t == '050471', 'RFC 6238 at 1111111111: {totp} types "%s" (050471)' % t)
        # digimacro-host's way: KEYAUTH with the key and the time, no gate
        key = bytes(range(16))
        check(ask(b, tc.WRITE, 0x384, 8, xtea(bytes(8), key))[0] == tc.WRITE,
              "the secrets' check value written (0x384)")
        r = ask(b, 0x6A, 0, 20, key + (2000000000).to_bytes(4, 'little'))
        check(r[0] == 0x6A, 'KEYAUTH with the key and the time: taken')
        tt = int.from_bytes(ask(b, 0x6C)[4:8], 'little')
        check(2000000000 <= tt <= 2000000001, 'the clock follows it: %d' % tt)
        time.sleep(1.2)                         # past the wrong-key pause window
        r = ask(b, 0x6A, 0, 20, bytes(16) + (5).to_bytes(4, 'little'))
        tt = int.from_bytes(ask(b, 0x6C)[4:8], 'little')
        check(r[0] == tc.REFUSED and tt >= 2000000000, 'a wrong key: refused, the time not taken')
    finally:
        sim.stop()




def s_clock_trim():
    """The clock's trim (0x3B0, 0.01 ppm): none at first, set by WRITE in
    the window, reported by CLOCK with the learned error and the source."""
    sim = AppSim('trim', eeprom(entry('.', text('a'))))
    try:
        sim.connect()
        sim.pad(PAD)
        b = sim.power()
        r = ask(b, 0x6C)
        trim = int.from_bytes(bytes(r[11:13]), 'little', signed=True)
        check(trim == 0, 'no trim at first (%d)' % trim)
        time.sleep(1.0)
        # the simulator makes no USB frames (UDFNUM stays 0), as a host
        # asleep: app 22 took a stopped count for the frames agreeing
        check(ask(b, 0x6C)[15] == 0, 'no frames coming: the clock goes by the timer')
        check(ask(b, tc.WRITE, 0x3B0, 2, (-1234).to_bytes(2, 'little', signed=True))[0] == tc.REFUSED,
              'the trim: a WRITE, refused with the window shut')
        sim.pad('hold 4500')
        time.sleep(5.0)
        ask(b, tc.WRITE, 0x3B0, 2, (-1234).to_bytes(2, 'little', signed=True))
        r = ask(b, 0x6C)
        trim = int.from_bytes(bytes(r[11:13]), 'little', signed=True)
        check(trim == -1234, 'set in the window: -12.34 ppm (%d)' % trim)
        b = sim.power()
        r = ask(b, 0x6C)
        trim = int.from_bytes(bytes(r[11:13]), 'little', signed=True)
        check(trim == -1234, 'kept across a replug (%d)' % trim)
        sim.pad('hold 4500')
        time.sleep(5.0)
        ask(b, tc.WRITE, 0x3B0, 2, b'\xff\xff')
        r = ask(b, 0x6C)
        check(r[11] == 0 and r[12] == 0, 'cleared (0xFFFF): none')
    finally:
        sim.stop()


def learned(b):
    r = ask(b, 0x6C)
    u = lambda i: int.from_bytes(bytes(r[i:i + 4]), 'little')
    return dict(what=r[16], corr=int.from_bytes(bytes(r[17:19]), 'little', signed=True),
                err=int.from_bytes(bytes(r[19:23]), 'little', signed=True), span=u(23),
                since=u(27), on=r[31], timer=u(32),
                trim=int.from_bytes(bytes(r[11:13]), 'little', signed=True))


def s_clock_learn():
    """The trim, learned (app 23): each set that finds the clock running
    judges the interval since the one before. Six hours make a verdict
    that applies, which the host's test of clk_learn() covers; here, the
    plumbing, the verdicts that refuse, and sets too soon that leave the
    interval going (the simulator makes no frames,
    so its clock runs by the timer; the verdict on too short an interval
    comes before the one on that)."""
    sim = AppSim('learn', eeprom(entry('.', text('a'))))
    key = bytes(range(16))

    def keyset(t):
        time.sleep(1 - time.time() % 1)
        return ask(b, 0x6A, 0, 20, key + t.to_bytes(4, 'little'))[0]
    try:
        sim.connect()
        sim.pad(PAD)
        b = sim.power()
        lr = learned(b)
        check(lr['what'] == 0 and not lr['on'], 'at first: no verdict, no interval (%r)' % lr)
        sim.pad('hold 4500')
        time.sleep(5.0)
        ask(b, tc.WRITE, 0x384, 8, xtea(bytes(8), key))
        check(keyset(1500000000) == 0x6A, 'set by KEYAUTH')
        lr = learned(b)
        check(lr['what'] == 0 and lr['on'] == 1 and lr['since'] <= 1,
              'the first set: an interval begins, nothing judged (%r)' % lr)
        time.sleep(2.5)
        lr = learned(b)
        check(2 <= lr['since'] <= 3 and lr['timer'] >= 2000,
              'it counts, by the timer: the simulator makes no frames (%r)' % lr)
        keyset(1500000003)
        lr = learned(b)
        check(lr['what'] == 2 and lr['span'] == 3 and abs(lr['err']) < 1100 and lr['trim'] == 0
              and lr['since'] == 3 and lr['on'] == 1 and lr['timer'] >= 3000,
              'set again after 3 s: too short, the trim kept, the interval going on (%r)' % lr)
        # two seconds ahead of the board (a second has passed): the
        # interval owes the board them
        keyset(1500000006)
        lr = learned(b)
        check(lr['what'] == 2 and lr['span'] == 6 and lr['since'] == 6 and abs(lr['err']) < 2100,
              'and again at 6 s: still the one interval (%r)' % lr)
        keyset(1500005000)
        lr = learned(b)
        check(lr['what'] == 4 and lr['trim'] == 0, 'a jump of 5000 s: not the crystal (%r)' % lr)
        sim.pad('hold 4500')
        time.sleep(5.0)
        ask(b, tc.WRITE, 0x3B0, 2, (500).to_bytes(2, 'little', signed=True))
        lr = learned(b)
        check(lr['on'] == 0 and lr['trim'] == 500, 'the trim changed: the interval is void (%r)' % lr)
        ask(b, tc.WRITE, 0x384, 8, xtea(bytes(8), key))    # the same: nothing voided
        keyset(1500005010)
        lr = learned(b)
        check(lr['what'] == 5 and lr['on'] == 1 and lr['trim'] == 500,
              'the next set: judged changed, and a new interval (%r)' % lr)
        b = sim.power()
        lr = learned(b)
        check(lr['what'] == 0 and not lr['on'] and lr['trim'] == 500,
              'a replug: the trim kept, the rest gone (%r)' % lr)
    finally:
        sim.stop()


SCENARIOS = [s_tap_and_hold, s_tone, s_totp, s_clock_trim, s_clock_learn]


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

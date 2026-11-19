#!/usr/bin/env python3
"""The core's tests (M1): TapKey's core and test apps in simavr-softusb's
sim32u4, driven over USB/IP as Linux and the page would drive a board.

  test_core.py [-k NAME] [-v]

Each scenario starts from a fresh simulated chip (flash and EEPROM in files
under out/) and goes on across power cycles. The simulation runs at wall
clock speed, so the waits are real: the whole run takes a minute or two.
"""
import os
import signal
import subprocess
import sys
import time

from usbip import Board, Gone

HERE = os.path.dirname(os.path.abspath(__file__))
SIM = os.path.join(HERE, '../../simavr-softusb/harness/sim32u4')
CORE = os.path.join(HERE, '../core/tapkey-core.hex')
OUT = os.path.join(HERE, 'out')
VERBOSE = '-v' in sys.argv

INFO, UNLOCK, PAGE, FREAD, COMMIT = 0x40, 0x62, 0x65, 0x66, 0x67
READ, WRITE, UPDATE, TYPE, HANG, CRASH, SECS = 0x60, 0x61, 0x68, 0x70, 0x71, 0x72, 0x73
REFUSED = 0xEE
PASS_ADDR, KEY_ADDR = 0x1F4, 0x3C0

fails = 0


def check(ok, what):
    global fails
    print('  [%s] %s' % ('ok' if ok else 'FAIL', what))
    if not ok:
        fails += 1
    return ok


def ihex(path):
    img = bytearray()
    for line in open(path):
        b = bytes.fromhex(line.strip()[1:])
        n, a, t = b[0], b[1] << 8 | b[2], b[3]
        if t == 0:
            if len(img) < a + n:
                img.extend(b'\xff' * (a + n - len(img)))
            img[a:a + n] = b[4:4 + n]
    return bytes(img)


class Sim:
    """sim32u4 with the core, a flash and an EEPROM file, and a FIFO."""

    def __init__(self, name, eeprom=None, files=()):
        self.dir = os.path.join(OUT, name)
        os.makedirs(self.dir, exist_ok=True)
        self.flash = os.path.join(self.dir, 'flash.bin')
        self.eeprom = os.path.join(self.dir, 'eeprom.bin')
        self.fifo = os.path.join(self.dir, 'fifo')
        for f in (self.flash, self.eeprom, self.fifo):
            if os.path.exists(f):
                os.unlink(f)
        if eeprom is not None:
            open(self.eeprom, 'wb').write(eeprom)
        self.log = open(os.path.join(self.dir, 'sim.log'), 'w')
        self.p = subprocess.Popen([SIM, '-H', '0xD8', '-F', self.flash, '-e', self.eeprom,
                                   '-f', self.fifo, CORE] + list(files),
                                  stdout=self.log, stderr=subprocess.STDOUT)
        self.board = None

    def connect(self):
        if self.board:
            self.board.close()
        self.board = Board()
        self.board.enumerate()
        return self.board

    def power(self):
        """Unplug and plug in again; connect to the board that comes back."""
        if self.board:
            self.board.close()
            self.board = None
        with open(self.fifo, 'w') as f:
            f.write('power\n')
        time.sleep(0.5)
        return self.connect()

    def stop(self):
        if self.board:
            self.board.close()
        self.p.send_signal(signal.SIGTERM)
        self.p.wait(10)
        self.log.close()


def ask(b, cmd, addr=0, n=0, data=b''):
    """One request: SET_REPORT, then GET_REPORT; the report without its ID."""
    out = bytes([2, cmd, addr & 0xFF, addr >> 8, n]) + bytes(data).ljust(32, b'\0')
    st, _ = b.control(0x21, 0x09, 0x0302, 0, len(out), out)
    if st:
        raise Gone('SET_REPORT status %d' % st)
    st, r = b.control(0xA1, 0x01, 0x0302, 0, 37)
    if st:
        raise Gone('GET_REPORT status %d' % st)
    return r[1:] if r[0] == 2 else r


def tell(b, cmd):
    """A request with no answer to wait for: the app is about to stop
    serving USB (HANG, CRASH)."""
    out = bytes([2, cmd]) + bytes(35)
    b.control(0x21, 0x09, 0x0302, 0, len(out), out)


def info(b):
    r = ask(b, INFO)
    return r


def install(b, path, cut_after=None):
    """An app's pages, page 0 last, then COMMIT. Returns True if all taken.
    cut_after: stop after that many pages (no COMMIT)."""
    img = ihex(path)
    pages = [a for a in range(0, len(img), 128)]
    pages = pages[1:] + pages[:1]
    for i, a in enumerate(pages):
        if cut_after is not None and i == cut_after:
            return True
        page = img[a:a + 128].ljust(128, b'\xff')
        for q in range(4):
            r = ask(b, PAGE, a + 32 * q, 32, page[32 * q:32 * q + 32])
            if q < 3 and r[0] != PAGE:
                return False
        t = time.time()
        while r[0] == 0 and time.time() - t < 5:
            st, r = b.control(0xA1, 0x01, 0x0302, 0, 37)
            r = r[1:] if r[0] == 2 else r
        if r[0] != PAGE or (r[1] | r[2] << 8) != a:
            return False
    r = ask(b, COMMIT)
    return r[0] == COMMIT


def reconnect(sim, wait=0.5):
    """After a reset the board leaves the bus and comes back."""
    time.sleep(wait)
    return sim.connect()


def type_a(b):
    """TYPE, and the 'a' press and release on the interrupt endpoint."""
    sq = b.interrupt_in()
    ask(b, TYPE)
    got = []
    for _ in range(2):
        r = b.poll_done(sq, 3.0)
        if not r:
            break
        got.append(r[2])
        sq = b.interrupt_in()
    return got


# ---- scenarios ----

def s_core_alone_then_install():
    ee = bytearray(b'\xff' * 1024)
    ee[KEY_ADDR:KEY_ADDR + 64] = bytes(range(1, 65))   # a "key" the update must erase
    ee[0x100] = 0x42                                    # and something it must not
    sim = Sim('install', bytes(ee))
    try:
        b = sim.connect()
        check(b.string(2) == 'TapKey', 'product string "%s"' % b.string(2))
        check(b.string(1) == 'postcogito.org', 'maker "%s"' % b.string(1))
        ser = b.string(3)
        check(ser is not None and len(ser) == 20 and all(c in '0123456789ABCDEF' for c in ser),
              'serial from the signature row: %s' % ser)
        r = info(b)
        check(r[0] == INFO and r[1:3] == b'DM' and r[3] == 3 and r[4] == 6,
              'INFO: DM, protocol 3, core 6 (%s)' % r[:5].hex(' '))
        check(r[12] == 0 and r[13] == 0, 'INFO: no app (state %d, version %d)' % (r[12], r[13]))
        check(r[14] == 1 and (r[15] | r[16] << 8) == 0 and (r[17] | r[18] << 8) == 0x7000
              and r[19] == 128 and r[20] == 1,
              'INFO: api 1, app 0x0000..0x7000, pages of 128, board 1 (Beetle)')
        check(r[7] == 0x04, 'INFO: no password, so unlocked (state %#x)' % r[7])
        check(ask(b, FREAD, 0x7000, 32)[0] == REFUSED, 'FREAD refused: nothing reads flash')
        check(ask(b, 0x73)[0] == REFUSED, 'an app verb with no app: refused')
        check(ask(b, COMMIT)[0] == REFUSED, 'COMMIT with no update: refused')
        check(install(b, os.path.join(HERE, 'testapp1.hex')), 'update: testapp v1 taken and committed')
        b = reconnect(sim)
        r = info(b)
        check(r[12] == 1 and r[13] == 1 and r[5] == 0xA5,
              'the app runs: state %d, version %d, its mark %#x' % (r[12], r[13], r[5]))
        k = ask(b, READ, KEY_ADDR, 32)[4:36] + ask(b, READ, KEY_ADDR + 32, 32)[4:36]
        check(k == b'\xff' * 64, 'the key slot was erased by the update')
        check(ask(b, READ, 0x100, 1)[4] == 0x42, 'the rest of the EEPROM was not')
        got = type_a(b)
        check(len(got) == 2 and got[0][:4] == b'\x01\x00\x00\x04' and got[1][3] == 0,
              "keyboard reports: 'a' pressed and released (%s)" % ' '.join(g.hex() for g in got))
        t0 = ask(b, SECS)
        time.sleep(1)
        t1 = ask(b, SECS)
        d = (t1[4] | t1[5] << 8) - (t0[4] | t0[5] << 8)
        check(8 <= d <= 14, "the app's own timer runs: %d tenths in a second" % d)
    finally:
        sim.stop()


def s_window():
    sim = Sim('window')
    try:
        b = sim.connect()
        check(install(b, os.path.join(HERE, 'testapp1.hex')), 'testapp v1 installed')
        b = reconnect(sim)
        time.sleep(6.5)
        r = ask(b, PAGE, 0x100, 32, b'\xff' * 32)
        check(r[0] == REFUSED, 'PAGE after the six-second window: refused')
        check(ask(b, UPDATE)[0] == UPDATE, 'UPDATE: the app opens the window again')
        check(install(b, os.path.join(HERE, 'testapp2.hex')), 'testapp v2 taken in the reopened window')
        b = reconnect(sim)
        r = info(b)
        check(r[12] == 1 and r[13] == 2, 'v2 runs (state %d, version %d)' % (r[12], r[13]))
    finally:
        sim.stop()


def s_password_and_cutoff():
    sim = Sim('password')
    try:
        b = sim.connect()
        check(install(b, os.path.join(HERE, 'testapp1.hex')), 'testapp v1 installed')
        b = reconnect(sim)
        pw = b'open sesame'
        check(ask(b, WRITE, PASS_ADDR, 12, pw.ljust(12, b'\0'))[0] == WRITE, 'password set (by the app)')
        b = sim.power()
        r = info(b)
        check(r[7] == 0x02, 'INFO: a password, locked (state %#x)' % r[7])
        check(ask(b, PAGE, 0x100, 32, b'\xff' * 32)[0] == REFUSED, 'PAGE while locked: refused')
        check(ask(b, UNLOCK, 0, 5, b'guess')[0] == REFUSED, 'a wrong password: refused')
        check(ask(b, UNLOCK, 0, len(pw), pw)[0] == REFUSED, 'the right one within the second after: turned away')
        time.sleep(1.3)
        check(ask(b, UNLOCK, 0, len(pw), pw)[0] == UNLOCK, 'the right one after the second: unlocked')
        check(info(b)[7] == 0x06, 'INFO: a password, unlocked')
        # an update cut off by a power cut
        check(install(b, os.path.join(HERE, 'testapp2.hex'), cut_after=3), 'three pages of v2 taken')
        b = sim.power()
        r = info(b)
        check(r[12] == 0 and r[13] == 0, 'after the cut: core only, no app (state %d)' % r[12])
        check(ask(b, PAGE, 0x100, 32, b'\xff' * 32)[0] == REFUSED, 'core only, locked: PAGE refused')
        check(ask(b, UNLOCK, 0, len(pw), pw)[0] == UNLOCK, "core only: the core's own UNLOCK")
        check(install(b, os.path.join(HERE, 'testapp2.hex')), 'v2 installed in full')
        b = reconnect(sim)
        r = info(b)
        check(r[12] == 1 and r[13] == 2, 'v2 runs (state %d, version %d)' % (r[12], r[13]))
    finally:
        sim.stop()


def s_halted():
    sim = Sim('halted')
    try:
        b = sim.connect()
        check(install(b, os.path.join(HERE, 'testapp1.hex')), 'testapp v1 installed')
        b = reconnect(sim)
        tell(b, HANG)
        b = reconnect(sim, 3.5)
        r = info(b)
        check(r[12] == 0x04, 'a hung app: the watchdog resets, the core halts it (state %#x)' % r[12])
        b = sim.power()
        check(info(b)[12] == 1, 'a replug runs it again')
        tell(b, CRASH)
        b = reconnect(sim, 1.0)
        r = info(b)
        check(r[12] == 0x04, 'a crash into 0: halted (state %#x)' % r[12])
        b = sim.power()
        check(info(b)[12] == 1, 'a replug runs it again')
    finally:
        sim.stop()


SCENARIOS = [s_core_alone_then_install, s_window, s_password_and_cutoff, s_halted]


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
    print('PASS' if not fails else 'FAIL (%d)' % fails)
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())

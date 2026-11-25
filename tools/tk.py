#!/usr/bin/env python3
"""Talk to a TapKey board through /dev/hidraw: DigiMacro's feature-report
protocol (core/core.h), as the page speaks it.

  tk.py info            INFO, decoded
  tk.py ask CMD [ADDR [COUNT [HEXDATA]]]
                        any request; the answer in hex
  tk.py update APP.hex [--wipe-keys]
                        install an app: the window (reopened with UPDATE
                        if the app has one), pages with page 0 last, COMMIT.
                        It erases the SSH keys: refused while any are stored
                        unless --wipe-keys
  tk.py type            (test app) press and release 'a'
  tk.py secs            (test app) the tenths of a second it has counted

Finds the board by its USB ID (16c0:27db) and the vendor collection.
"""
import fcntl
import glob
import os
import sys
import time

VID, PID = 0x16C0, 0x27DB
VND = 2


def _ioc(nr, size):
    return (3 << 30) | (size << 16) | (ord('H') << 8) | nr


def find():
    for d in sorted(glob.glob('/sys/class/hidraw/hidraw*')):
        try:
            uevent = open(os.path.join(d, 'device/uevent')).read()
            rdesc = open(os.path.join(d, 'device/report_descriptor'), 'rb').read()
        except OSError:
            continue
        if ('HID_ID=0003:%08X:%08X' % (VID, PID)) in uevent and b'\x06\x00\xff' in rdesc:
            return '/dev/' + os.path.basename(d)
    sys.exit('no TapKey board found (16c0:27db with the vendor collection)')


def ask(fd, cmd, addr=0, n=0, data=b''):
    out = bytearray([VND, cmd, addr & 0xFF, addr >> 8, n]) + bytes(data).ljust(32, b'\0')
    fcntl.ioctl(fd, _ioc(0x06, len(out)), bytes(out))
    buf = bytearray([VND]) + bytearray(36)
    fcntl.ioctl(fd, _ioc(0x07, len(buf)), buf)
    return bytes(buf[1:]) if buf[0] == VND else bytes(buf)


STATES = {0: 'core only', 1: 'app running', 2: 'taking pages', 4: 'HALTED (core only)'}


def info(fd):
    r = ask(fd, 0x40)
    if r[0] != 0x40 or r[1:3] != b'DM':
        sys.exit('not a DigiMacro-protocol board: %s' % r.hex(' '))
    fuses = ' '.join('%02X' % f for f in r[8:12])
    print('protocol %d, core %d, api %d, board %d' % (r[3], r[4], r[14], r[20]))
    print('state: %s; app version %d' % (STATES.get(r[12], hex(r[12])), r[13]))
    print('app area 0x%04X..0x%04X, pages of %d' % (r[15] | r[16] << 8, r[17] | r[18] << 8, r[19]))
    print('fuses low high ext lock: %s' % fuses)
    if r[20] == 1 and r[13] >= 22 and r[12] & 1:    # app 22 says the chip's serial
        print('serial: %s' % ''.join('%X%X' % (c & 15, c >> 4) for c in r[21:31]))
    print('password: %s' % ('none' if not r[7] & 2 else 'set, ' + ('unlocked' if r[7] & 4 else 'locked')))
    print('app bytes [5..6]: %02x %02x' % (r[5], r[6]))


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


def update(fd, path):
    img = ihex(path)
    r = ask(fd, 0x40)
    if r[12] & 1:
        ask(fd, 0x68)               # UPDATE: reopen the window (refused if no such verb)
    pages = list(range(0, len(img), 128))
    pages = pages[1:] + pages[:1]   # page 0 last
    t0 = time.time()
    for a in pages:
        page = img[a:a + 128].ljust(128, b'\xff')
        for q in range(4):
            r = ask(fd, 0x65, a + 32 * q, 32, page[32 * q:32 * q + 32])
            if q < 3 and r[0] != 0x65:
                sys.exit('page 0x%04X refused (%s)' % (a, r[:4].hex(' ')))
        while r[0] == 0:            # being written
            buf = bytearray([VND]) + bytearray(36)
            fcntl.ioctl(fd, _ioc(0x07, len(buf)), buf)
            r = bytes(buf[1:]) if buf[0] == VND else bytes(buf)
        if r[0] != 0x65 or (r[1] | r[2] << 8) != a:
            sys.exit('page 0x%04X not written (%s)' % (a, r[:4].hex(' ')))
    r = ask(fd, 0x67)
    if r[0] != 0x67:
        sys.exit('COMMIT refused: the image does not check out')
    print('%d pages written in %.1f s, committed' % (len(pages), time.time() - t0))


def clock(fd):
    """CLOCK, read: the time, and how it is kept"""
    r = ask(fd, 0x6C)
    t = int.from_bytes(r[4:8], 'little')
    trim = int.from_bytes(r[11:13], 'little', signed=True)
    ppm = int.from_bytes(r[13:15], 'little', signed=True)
    print('clock %s%s.%03d, %s; trim %+.2f ppm; the timer runs %+d ppm (learned)'
          % ('' if r[10] else 'unset: ', time.strftime('%Y-%m-%d %H:%M:%S', time.gmtime(t)),
             r[8] | r[9] << 8, 'by the host\'s USB frames' if r[15] else 'by the timer',
             trim / 100, ppm))
    if len(r) >= 36 and (r[16] or r[31]):     # app 23: the trim, learned
        i32 = lambda i, sg=False: int.from_bytes(r[i:i + 4], 'little', signed=sg)
        corr = int.from_bytes(r[17:19], 'little', signed=True)
        err, span = i32(19, True), i32(23)
        what = LEARNED.get(r[16], 'verdict %d' % r[16])
        if r[16] in (1, 2, 3, 4) and span:     # 5 leaves the last figures standing
            what += ': off %+.3f s over %.1f h, %+.2f ppm' % (err / 1e3, span / 3600, err / 1e3 / span * 1e6)
        if r[16] == 1:
            what += ', trim moved %+.2f ppm' % (corr / 100)
        print('last set: %s' % what)
        if r[31]:
            print('since then: %.1f h, %.1f s of it by the timer (learns at the next set after 6 h)'
                  % (i32(27) / 3600, i32(32) / 1e3))


LEARNED = {0: 'none since power-on', 1: 'trim learned', 2: 'interval under 6 h, nothing learned',
           3: 'the host slept, nothing learned', 4: 'over 100 ppm off, nothing learned',
           5: 'the trim changed meanwhile, nothing learned'}


def main():
    a = sys.argv[1:] or ['info']
    path = find()
    fd = os.open(path, os.O_RDWR)
    if a[0] == 'info':
        print(path)
        info(fd)
    elif a[0] == 'ask':
        v = [int(x, 0) for x in a[1:4]]
        data = bytes.fromhex(a[4]) if len(a) > 4 else b''
        print(ask(fd, *v, data=data).hex(' '))
    elif a[0] == 'update':
        # the core erases the SSH keys (EEPROM 0x3C0) before the first page
        # (PLAN D9): not without saying so
        r = ask(fd, 0x50)
        if r[0] == 0x50 and r[4] and '--wipe-keys' not in a:
            sys.exit('slots %s hold SSH keys, which an update erases for good; '
                     'add --wipe-keys to go ahead' % bin(r[4]))
        update(fd, a[1])
    elif a[0] == 'type':
        print(ask(fd, 0x70).hex(' '))
    elif a[0] == 'clock':
        clock(fd)
    elif a[0] == 'trim':
        # tk.py trim PPM: the clock's trim, 0.01 ppm steps, positive runs it
        # faster; 'none' clears it. A WRITE: hold the pad, give the password.
        v = 0xFFFF if a[1] == 'none' else round(float(a[1]) * 100) & 0xFFFF
        r = ask(fd, 0x61, 0x3B0, 2, bytes([v & 0xFF, v >> 8]))
        if r[0] == 0xEE:
            sys.exit('refused: hold the pad to open the window (and give the password)')
        clock(fd)
    elif a[0] == 'secs':
        r = ask(fd, 0x73)
        print('%d tenths' % (r[4] | r[5] << 8))
    os.close(fd)


if __name__ == '__main__':
    main()

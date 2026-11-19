#!/usr/bin/env python3
"""TapKey's signer over /dev/hidraw (PLAN.md, M5): what the garmin daemon
will do, by hand.

  tksign.py DEV status
  tksign.py DEV share [FILE]            give the agent's share: 32 bytes in
                                        FILE, by default
                                        ~/.config/tapkey/<serial>.share,
                                        made (0600) if it doesn't exist
  tksign.py DEV keygen SLOT             a new key (the window open, the
                                        password given, the share given)
  tksign.py DEV pub SLOT [FILE]         the key as an OpenSSH public key
  tksign.py DEV sshsig SLOT FILE [NS]   FILE signed as OpenSSH's SSHSIG
                                        (namespace NS, default 'file') ->
                                        FILE.sig, for ssh-keygen -Y; waits
                                        for {sign SLOT} to be tapped

The host does the hashing; the board signs the 32-byte digest.
"""
import base64
import hashlib
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tk                                               # noqa: E402

REFUSED = 0xEE
SIGNER, SHARE, PUBKEY, KEYGEN, SIGN, RESULT, CANCEL = range(0x50, 0x57)
STATES = {0: 'ok', 1: 'refused at the board', 2: 'error', 3: 'busy', 4: 'timed out',
          5: 'locked (no key, or no share given)', 6: 'cancelled', 0x80: 'waiting for a tap'}


def serial(dev):
    """The board's USB serial (the chip's unique ID), from sysfs"""
    sys_dev = '/sys/class/hidraw/%s/device/uevent' % os.path.basename(dev)
    for line in open(sys_dev):
        if line.startswith('HID_UNIQ='):
            return line.strip().split('=', 1)[1]
    sys.exit('no serial for %s' % dev)


def share_path(dev):
    return os.path.expanduser('~/.config/tapkey/%s.share' % serial(dev))


def status(fd):
    r = tk.ask(fd, SIGNER)
    return dict(stored=r[4], ready=r[5], share=r[6], tuples=r[7], pool=r[8],
                pending=r[9], ms=r[10] | r[11] << 8)


def wait(fd, cond, secs=30):
    end = time.time() + secs
    while time.time() < end:
        st = status(fd)
        if cond(st):
            return st
        time.sleep(0.2)
    sys.exit('timed out: %r' % (st,))


def public(fd, slot):
    x, y = tk.ask(fd, PUBKEY, slot), tk.ask(fd, PUBKEY, slot | 1 << 8)
    if x[3] != 32:
        sys.exit('no key in slot %d, or not unlocked (give the share)' % slot)
    return bytes(x[4:36]) + bytes(y[4:36])


def sign(fd, slot, digest):
    rid = int.from_bytes(os.urandom(1), 'big')
    r = tk.ask(fd, SIGN, slot | rid << 8, 32, digest)
    if r[0] == REFUSED or r[4] != 0x80:
        sys.exit('not taken: %s' % STATES.get(r[4], r[4]))
    print('tap {sign %d} on the board...' % slot, file=sys.stderr)
    while True:
        r = tk.ask(fd, RESULT, rid << 8)
        if r[1] < 0x80:
            break
        time.sleep(0.2)
    if r[1] != 0:
        sys.exit(STATES.get(r[1], r[1]))
    s = tk.ask(fd, RESULT, 1 | rid << 8)
    return bytes(r[4:36]), bytes(s[4:36])


def sstr(b):
    return struct.pack('>I', len(b)) + b


def mpint(b):
    b = b.lstrip(b'\0')
    if b and b[0] & 0x80:
        b = b'\0' + b
    return sstr(b)


def pub_blob(xy):
    return sstr(b'ecdsa-sha2-nistp256') + sstr(b'nistp256') + sstr(b'\x04' + xy)


def sshsig(fd, slot, msg, ns):
    """OpenSSH's PROTOCOL.sshsig: the board signs SHA-256 of the blob."""
    xy = public(fd, slot)
    h = hashlib.sha512(msg).digest()
    blob = b'SSHSIG' + sstr(ns) + sstr(b'') + sstr(b'sha512') + sstr(h)
    r, s = sign(fd, slot, hashlib.sha256(blob).digest())
    sig = sstr(b'ecdsa-sha2-nistp256') + sstr(mpint(r) + mpint(s))
    out = (b'SSHSIG' + struct.pack('>I', 1) + sstr(pub_blob(xy)) + sstr(ns)
           + sstr(b'') + sstr(b'sha512') + sstr(sig))
    b64 = base64.b64encode(out).decode()
    return ('-----BEGIN SSH SIGNATURE-----\n'
            + '\n'.join(b64[i:i + 70] for i in range(0, len(b64), 70))
            + '\n-----END SSH SIGNATURE-----\n')


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    fd = os.open(sys.argv[1], os.O_RDWR)
    cmd, a = sys.argv[2], sys.argv[3:]
    if cmd == 'status':
        st = status(fd)
        print('slots stored %s, unlocked %s, share %s, tuples %d, pool %#x, request %s, last job %d ms'
              % (bin(st['stored']), bin(st['ready']), 'given' if st['share'] else 'not given',
                 st['tuples'], st['pool'], 'waiting' if st['pending'] else 'none', st['ms']))
    elif cmd == 'share':
        path = a[0] if a else share_path(sys.argv[1])
        if not os.path.exists(path):
            os.makedirs(os.path.dirname(path), mode=0o700, exist_ok=True)
            fd2 = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            os.write(fd2, os.urandom(32))
            os.close(fd2)
            print('new share in %s' % path)
        share = open(path, 'rb').read()
        if len(share) != 32:
            sys.exit('a share is 32 bytes')
        if tk.ask(fd, SHARE, 0, 32, share)[0] == REFUSED:
            sys.exit('refused: the board is bound to another share')
        st = wait(fd, lambda s: s['ready'] == s['stored'])
        print('share given; slots unlocked %s' % bin(st['ready']))
    elif cmd == 'keygen':
        slot = int(a[0])
        if tk.ask(fd, KEYGEN, slot)[0] == REFUSED:
            sys.exit('refused: hold the pad to open the window, give the password and the share')
        st = wait(fd, lambda s: s['ready'] & (1 << slot))
        print('key made in slot %d (%d ms)' % (slot, st['ms']))
    elif cmd == 'pub':
        slot = int(a[0])
        line = 'ecdsa-sha2-nistp256 %s tapkey-%d\n' % (base64.b64encode(pub_blob(public(fd, slot))).decode(), slot)
        if len(a) > 1:
            open(a[1], 'w').write(line)
        print(line, end='')
    elif cmd == 'sshsig':
        slot = int(a[0])
        ns = (a[2] if len(a) > 2 else 'file').encode()
        t = time.time()
        sig = sshsig(fd, slot, open(a[1], 'rb').read(), ns)
        open(a[1] + '.sig', 'w').write(sig)
        print('%s.sig written (%.1f s)' % (a[1], time.time() - t))
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()

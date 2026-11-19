#!/usr/bin/env python3
"""Drive a SIGNER_LAB build's lab verbs (0x70..0x74) over /dev/hidraw: a
simulated board attached with usbip, or a bench board. They sign with no
tap: lab builds only, never a real board.

  signlab.py DEV status
  signlab.py DEV keygen                 a new key (the old one is gone)
  signlab.py DEV pub [FILE]             the key as an OpenSSH public key
  signlab.py DEV sshsig FILE [NS]       FILE signed as OpenSSH's SSHSIG
                                        (namespace NS, default 'file') ->
                                        FILE.sig, for ssh-keygen -Y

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


def status(fd):
    r = tk.ask(fd, 0x71)
    return r[4], r[5], r[6], r[7] | r[8] << 8


def wait(fd, cond, secs=30):
    end = time.time() + secs
    while time.time() < end:
        st = status(fd)
        if cond(st):
            return st
        time.sleep(0.2)
    sys.exit('timed out: status %r' % (st,))


def public(fd):
    x, y = tk.ask(fd, 0x72, 0), tk.ask(fd, 0x72, 1)
    if x[3] != 32:
        sys.exit('no key: run keygen')
    return bytes(x[4:36]) + bytes(y[4:36])


def sign(fd, digest):
    wait(fd, lambda s: s[0] > 0)                        # a tuple ready
    r = tk.ask(fd, 0x73, 0, 32, digest)
    if r[0] == REFUSED:
        sys.exit('refused')
    s = tk.ask(fd, 0x74)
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


def sshsig(fd, msg, ns):
    """OpenSSH's PROTOCOL.sshsig: the board signs SHA-256 of the blob."""
    xy = public(fd)
    h = hashlib.sha512(msg).digest()
    blob = b'SSHSIG' + sstr(ns) + sstr(b'') + sstr(b'sha512') + sstr(h)
    r, s = sign(fd, hashlib.sha256(blob).digest())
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
        t, k, p, ms = status(fd)
        print('tuples %d, key %s, pool %#x, last job %d ms' % (t, 'yes' if k else 'no', p, ms))
    elif cmd == 'keygen':
        tk.ask(fd, 0x70)
        st = wait(fd, lambda s: s[1])
        print('key made in %d ms' % st[3])
    elif cmd == 'pub':
        line = 'ecdsa-sha2-nistp256 %s tapkey-lab\n' % base64.b64encode(pub_blob(public(fd))).decode()
        if a:
            open(a[0], 'w').write(line)
        print(line, end='')
    elif cmd == 'sshsig':
        ns = (a[1] if len(a) > 1 else 'file').encode()
        t = time.time()
        sig = sshsig(fd, open(a[0], 'rb').read(), ns)
        open(a[0] + '.sig', 'w').write(sig)
        print('%s.sig written (%.0f ms)' % (a[0], (time.time() - t) * 1000))
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()

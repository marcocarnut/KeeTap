#!/usr/bin/env python3
"""The signer's tests (M5) in sim32u4, on a SIGNER_LAB build with the
simulator's noise (lab verbs 0x70..0x74, which sign with no tap):

  - no key, no signature; the pool seeds and four tuples are precomputed;
  - keygen; the public key is a point on P-256;
  - signatures over random digests verify (the cryptography package), each
    from a fresh tuple; when the tuples run out, refused until refilled.
"""
import os
import sys
import time

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec, utils
from cryptography.exceptions import InvalidSignature

import test_core as tc
from test_core import check, ask, Sim
from usbip import Gone

HERE = tc.HERE
REFUSED = 0xEE


def status(b):
    r = ask(b, 0x71)
    return r[4], r[5], r[6], r[7] | r[8] << 8


def wait_for(b, cond, secs, what):
    end = time.time() + secs
    while time.time() < end:
        st = status(b)
        if cond(st):
            return st
        time.sleep(0.2)
    check(False, 'timed out waiting for %s: %r' % (what, st))
    return st


def public(b):
    x, y = ask(b, 0x72, 0), ask(b, 0x72, 1)
    if x[3] != 32:
        return None
    return ec.EllipticCurvePublicNumbers(int.from_bytes(x[4:36], 'big'),
                                         int.from_bytes(y[4:36], 'big'),
                                         ec.SECP256R1()).public_key()


def sign(b, digest):
    r = ask(b, 0x73, 0, 32, digest)
    if r[0] == REFUSED:
        return None
    s = ask(b, 0x74)
    return int.from_bytes(r[4:36], 'big'), int.from_bytes(s[4:36], 'big')


def s_sign_and_verify():
    sim = Sim('signer', files=[os.path.join(HERE, 'tapkey-signerlab.hex')])
    try:
        b = sim.connect()
        check(public(b) is None, 'no key yet: no public key')
        check(sign(b, os.urandom(32)) is None, 'and no signature')

        t0 = time.time()
        st = wait_for(b, lambda s: s[0] == 4, 60, 'four tuples')
        check(st[2] & 3 == 3, 'the pool seeded (status %#x)' % st[2])
        print('    four tuples in %.1f s (sim time), last %d ms (board time)' % (time.time() - t0, st[3]))
        check(600 < st[3] < 2000, 'a tuple, spread over the loop: %d ms' % st[3])

        ask(b, 0x70)
        st = wait_for(b, lambda s: s[1], 10, 'the key')
        print('    keygen %d ms' % st[3])
        pub = public(b)
        check(pub is not None, 'a public key on the curve')

        sigs = set()
        for i in range(4):
            digest = os.urandom(32)
            rs = sign(b, digest)
            check(rs is not None, 'signature %d given' % i)
            if rs is None:
                continue
            sigs.add(rs[0])
            try:
                pub.verify(utils.encode_dss_signature(*rs), digest,
                           ec.ECDSA(utils.Prehashed(hashes.SHA256())))
                ok = True
            except InvalidSignature:
                ok = False
            check(ok, 'signature %d verifies' % i)
        check(len(sigs) == 4, 'four different r: a fresh tuple each')

        if status(b)[0] == 0:
            check(sign(b, os.urandom(32)) is None, 'no tuple left: refused')
        st = wait_for(b, lambda s: s[0] >= 1, 10, 'a tuple again')
        digest = os.urandom(32)
        rs = sign(b, digest)
        check(rs is not None, 'refilled: signs again')
        pub.verify(utils.encode_dss_signature(*rs), digest,
                   ec.ECDSA(utils.Prehashed(hashes.SHA256())))
    finally:
        sim.stop()


SCENARIOS = [s_sign_and_verify]


def main():
    for s in SCENARIOS:
        print(s.__name__)
        try:
            s()
        except (Gone, AssertionError, OSError, InvalidSignature) as e:
            check(False, 'scenario stopped: %r' % (e,))
    print('PASS' if not tc.fails else 'FAIL (%d)' % tc.fails)
    return 1 if tc.fails else 0


if __name__ == '__main__':
    sys.exit(main())

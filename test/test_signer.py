#!/usr/bin/env python3
"""The signer's tests (M5) in sim32u4: the app built with the simulator's
noise (its ADC has none, and the pool rightly refuses to seed without),
the pad driven through the FIFO, signatures checked by OpenSSL.

  - nothing without the agent's share; KEYGEN needs the window too;
  - a request waits for a tap: {sign 0} signs, {refuse} refuses, a code
    for the other slot does nothing, CANCEL cancels, 30 s times out;
  - after a replug the key is locked until the same share comes again; a
    wrong share is refused; the key is the same one.
"""
import os
import sys
import time

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec, utils
from cryptography.exceptions import InvalidSignature

import test_core as tc
from test_core import check, ask
from test_app import AppSim, entry, eeprom, PAD, text, typed
from usbip import Gone

HERE = tc.HERE
APP = os.path.join(HERE, 'tapkey-sim.hex')
REFUSED = tc.REFUSED

SIGNER, SHARE, PUBKEY, KEYGEN, SIGN, RESULT, CANCEL = range(0x50, 0x57)
OK, DENIED, ERROR, BUSY, TIMEOUT, LOCKED, CANCELLED = range(7)
PENDING = 0x80

SIGN0 = [0x81, 0xEF, 1]                 # {sign 0}
SIGN1 = [0x81, 0xEF, 2]                 # {sign 1}
REFUSE = [0x81, 0xEE]                   # {refuse}


class SignerSim(AppSim):
    def __init__(self, name, ee):
        super(AppSim, self).__init__(name, ee, files=[APP])


def status(b):
    r = ask(b, SIGNER)
    return dict(stored=r[4], ready=r[5], share=r[6], tuples=r[7], pool=r[8],
                pending=r[9], ms=r[10] | r[11] << 8)


def wait_for(b, cond, secs, what):
    end = time.time() + secs
    while True:
        st = status(b)
        if cond(st) or time.time() > end:
            break
        time.sleep(0.2)
    check(cond(st), what + ' (%r)' % st)
    return st


def public(b, slot):
    x, y = ask(b, PUBKEY, slot | 0 << 8), ask(b, PUBKEY, slot | 1 << 8)
    if x[3] != 32:
        return None
    return ec.EllipticCurvePublicNumbers(int.from_bytes(x[4:36], 'big'),
                                         int.from_bytes(y[4:36], 'big'),
                                         ec.SECP256R1()).public_key()


def request(b, slot, rid, digest):
    return ask(b, SIGN, slot | rid << 8, 32, digest)[4]


def result(b, rid, secs=6.0):
    """The request's state once it stops waiting (or still PENDING), and
    r, s when OK."""
    end = time.time() + secs
    while True:
        r = ask(b, RESULT, 0 | rid << 8)
        if r[1] < PENDING or time.time() > end:
            break
        time.sleep(0.2)
    if r[1] != OK:
        return r[1], None
    s = ask(b, RESULT, 1 | rid << 8)
    return OK, (int.from_bytes(r[4:36], 'big'), int.from_bytes(s[4:36], 'big'))


def verifies(pub, digest, rs):
    try:
        pub.verify(utils.encode_dss_signature(*rs), digest,
                   ec.ECDSA(utils.Prehashed(hashes.SHA256())))
        return True
    except InvalidSignature:
        return False


def tap(sim, code):
    for c in code:
        sim.pad('tap %d' % (120 if c == '.' else 450))
        time.sleep(0.25 if c == '.' else 0.6)


def board(name):
    # what follows {sign N}/{refuse} plays only when they acted
    ee = eeprom(entry('.', SIGN0 + text('ok')), entry('-', REFUSE + text('no')),
                entry('..', SIGN1 + text('ok1')))
    sim = SignerSim(name, ee)
    sim.connect()
    sim.pad(PAD)
    return sim, sim.power()             # the app seeds the pad at power-on


def s_share_keygen_sign():
    share, wrong = os.urandom(32), os.urandom(32)
    sim, b = board('signer')
    try:
        st = status(b)
        check(not st['stored'] and not st['ready'] and not st['share'], 'a new board: no key, no share')
        check(public(b, 0) is None, 'no public key')
        check(request(b, 0, 1, os.urandom(32)) == LOCKED, 'a request: LOCKED')
        check(ask(b, KEYGEN, 0)[0] == REFUSED, 'KEYGEN with the window shut: refused')

        check(ask(b, SHARE, 0, 32, share)[0] != REFUSED, 'the first share binds the board')
        check(ask(b, KEYGEN, 0)[0] == REFUSED, 'KEYGEN with the share but the window shut: refused')
        time.sleep(1.0)
        sim.pad('hold 4500')
        time.sleep(5.0)
        check(ask(b, KEYGEN, 0)[0] != REFUSED, 'KEYGEN in the window, with the share')
        st = wait_for(b, lambda s: s['ready'] & 1 and s['tuples'] == 4, 30, 'the key made, four tuples ready')
        check(st['stored'] == 1, 'slot 0 stored')
        pub = public(b, 0)
        check(pub is not None, 'its public key')

        d = os.urandom(32)
        check(request(b, 0, 7, d) == PENDING, 'a request: PENDING')
        check(request(b, 0, 8, d) == BUSY, 'another meanwhile: BUSY')
        time.sleep(1.0)
        check(result(b, 7, 0)[0] == PENDING, 'no tap, no signature')
        t0 = time.time()
        tap(sim, '.')
        t = typed(b, quiet=1.0, limit=4.0)
        check(t == 'ok', 'the macro goes on after {sign 0}: "%s"' % t)
        st, rs = result(b, 7)
        check(st == OK and verifies(pub, d, rs), '{sign 0} tapped: a signature OpenSSL accepts')
        print('    tap to signature: %.1f s (the code ends after a pause)' % (time.time() - t0))

        d = os.urandom(32)
        request(b, 0, 9, d)
        tap(sim, '..')
        t = typed(b, quiet=1.0, limit=4.0)
        check(t == '', '{sign 1} with no slot-1 request: the macro stops ("%s")' % t)
        st = result(b, 9, 0)[0]
        check(st == PENDING, '{sign 1} for a slot-0 request: still waiting (%#x)' % st)
        tap(sim, '-')
        t = typed(b, quiet=1.0, limit=4.0)
        check(result(b, 9)[0] == DENIED and t == 'no', '{refuse}: DENIED, and the macro goes on ("%s")' % t)
        check(result(b, 8)[0] == ERROR, 'a result for another id: ERROR')

        request(b, 0, 10, d)
        ask(b, CANCEL, 0 | 10 << 8)
        check(result(b, 10, 0)[0] == CANCELLED, 'CANCEL: CANCELLED')
        tap(sim, '.')
        t = typed(b, quiet=1.0, limit=4.0)
        check(t == '' and result(b, 10, 0)[0] == CANCELLED,
              'a tap with nothing waiting: nothing, and nothing typed ("%s")' % t)

        # a replug: locked until the share comes again
        b = sim.power()
        st = wait_for(b, lambda s: s['pool'] & 2, 10, 'the pool seeded again')
        check(st['stored'] == 1 and not st['ready'] and not st['share'], 'replugged: stored, locked')
        check(request(b, 0, 11, d) == LOCKED, 'a request: LOCKED')
        check(ask(b, SHARE, 0, 32, wrong)[0] == REFUSED, 'a wrong share: refused')
        check(ask(b, SHARE, 0, 32, share)[0] != REFUSED, 'the right share: taken')
        wait_for(b, lambda s: s['ready'] & 1, 10, 'unlocked')
        pub2 = public(b, 0)
        check(pub2.public_numbers() == pub.public_numbers(), 'the same key as before')
        wait_for(b, lambda s: s['tuples'] >= 1, 10, 'a tuple')
        d = os.urandom(32)
        request(b, 0, 12, d)
        tap(sim, '.')
        st, rs = result(b, 12)
        check(st == OK and verifies(pub, d, rs), 'and it signs')
    finally:
        sim.stop()


def s_timeout():
    sim, b = board('signer-timeout')
    try:
        ask(b, SHARE, 0, 32, os.urandom(32))
        time.sleep(1.0)
        sim.pad('hold 4500')
        time.sleep(5.0)
        ask(b, KEYGEN, 1)
        wait_for(b, lambda s: s['ready'] & 2, 30, 'a key in slot 1')
        check(request(b, 1, 3, os.urandom(32)) == PENDING, 'a request for slot 1')
        t0 = time.time()
        st, _ = result(b, 3, 45)
        check(st == TIMEOUT, 'no tap: TIMEOUT after %.0f s' % (time.time() - t0))
    finally:
        sim.stop()


SCENARIOS = [s_share_keygen_sign, s_timeout]


def main():
    for s in SCENARIOS:
        print(s.__name__)
        try:
            s()
        except (Gone, AssertionError, OSError) as e:
            check(False, 'scenario stopped: %r' % (e,))
    print('PASS' if not tc.fails else 'FAIL (%d)' % tc.fails)
    return 1 if tc.fails else 0


if __name__ == '__main__':
    sys.exit(main())

#!/usr/bin/env python3
"""The RNG's tests (M4) in sim32u4, on RNG_PROBE builds (status and output
through 0x78):

  - as built for a board: the simulator's ADC has no noise, so the
    bandgap's health tests must fail and the pool must never give output;
  - with RNG_SIM_NOISE: the bandgap passes, the pool seeds and gives
    output, never the same twice.
"""
import os
import sys
import time

import test_core as tc
from test_core import check, ask, Sim
from usbip import Gone

HERE = tc.HERE


def pool(b):
    r = ask(b, 0x78)
    return r[4], r[5:21]


def s_fails_closed():
    sim = Sim('rng-real', files=[os.path.join(HERE, 'tapkey-rngprobe.hex')])
    try:
        b = sim.connect()
        time.sleep(2.0)
        st, out = pool(b)
        check(st & 0x01, 'Ascon self-test passes (status %#x)' % st)
        check(st & 0x04, 'a noiseless bandgap fails its health test')
        check(not any(out), 'and the pool gives nothing: %s' % out.hex())
    finally:
        sim.stop()


def s_seeds_and_gives():
    sim = Sim('rng-noise', files=[os.path.join(HERE, 'tapkey-rngsim.hex')])
    try:
        b = sim.connect()
        time.sleep(2.0)
        st, out = pool(b)
        # The simulator's watchdog alternates between a few values: patterned,
        # but the health tests only catch a dead source (stuck, or one value
        # everywhere), not a weak one -- that takes measuring (PLAN.md, M4).
        check(not st & 0x04 and st & 0x02, 'the noisy bandgap passes and seeds the pool (status %#x)' % st)
        seen = set()
        for _ in range(50):
            st, out = pool(b)
            seen.add(bytes(out))
        check(len(seen) == 50 and all(any(o) for o in seen), '50 outputs of 16 bytes, all different')
        bits = sum(bin(x).count('1') for o in seen for x in o)
        check(abs(bits / (50 * 128) - 0.5) < 0.03, 'about half the bits set: %.3f' % (bits / 6400))
    finally:
        sim.stop()


SCENARIOS = [s_fails_closed, s_seeds_and_gives]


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

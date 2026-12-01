#!/usr/bin/env python3
"""KeeTap as a random number generator: RANDOM (0x57, app 23) over
/dev/hidraw, 32 bytes a request, out as raw bytes.

  ktrand.py [-n BYTES] [-o FILE] [-q]

With no -n it goes on until stopped or until whatever reads it stops,
which is how PractRand wants it:

  ktrand.py | RNG_test stdin8 -tlmax 1GB

The rate goes to stderr every 10 s (-q: only at the end). The bytes come
from the same Ascon sponge as the signer's keys and nonces (app/rng.c),
after its permutation and with its ratchet; none of them is ever the
sponge's capacity, so they cannot tell anything about the signer's.

Each request is tagged, and an answer without the tag (another program
asking the board meanwhile -- the garmin daemon, the page) is asked again
rather than passed on. Anybody who can open the hidraw device could read
an answer back before the next request overwrites it: for an RNG on a
multi-user machine, mind who that is (the udev rule gives it to the user
at the seat).
"""
import os
import sys
import time

from tk import find, ask

RANDOM = 0x57
APP_RANDOM = 23


def main():
    a = sys.argv[1:]
    limit, out, quiet = None, sys.stdout.buffer, False
    try:
        while a:
            o = a.pop(0)
            if o == '-n':
                limit = int(float(a.pop(0)))
            elif o == '-o':
                out = open(a.pop(0), 'wb')
            elif o == '-q':
                quiet = True
            else:
                raise ValueError(o)
    except (ValueError, IndexError):
        sys.exit(__doc__.split('\n\n')[1])

    fd = os.open(find(), os.O_RDWR)
    info = ask(fd, 0x40)
    if info[20] != 1:
        sys.exit('not a KeeTap board (a DigiMacro?)')
    if not (info[12] & 1) or info[13] < APP_RANDOM:
        sys.exit('the board runs app %d: RANDOM needs app %d or later' % (info[13], APP_RANDOM))

    done, tag, t0 = 0, 0, time.time()
    last, waited = t0, None
    try:
        while limit is None or done < limit:
            tag = (tag + 1) & 0xFFFF
            r = ask(fd, RANDOM, tag)
            if r[0] != RANDOM or (r[1] | r[2] << 8) != tag:
                continue                    # somebody else's answer
            if r[3] != 32:                  # not seeded yet: a few s after power-on
                waited = waited or time.time()
                if time.time() - waited > 30:
                    sys.exit('the pool has not seeded in 30 s (see ktsign.py DEV status)')
                time.sleep(0.2)
                continue
            chunk = r[4:36] if limit is None else r[4:4 + min(32, limit - done)]
            out.write(chunk)
            done += len(chunk)
            now = time.time()
            if not quiet and now - last >= 10:
                last = now
                sys.stderr.write('%d bytes, %.0f bytes/s\n' % (done, done / (now - t0)))
        out.flush()
    except (BrokenPipeError, KeyboardInterrupt):
        try:
            sys.stdout = None               # no second complaint at exit
        except Exception:
            pass
    dt = time.time() - t0
    sys.stderr.write('%d bytes in %.1f s, %.0f bytes/s\n' % (done, dt, done / dt if dt else 0))
    os.close(fd)


if __name__ == '__main__':
    main()

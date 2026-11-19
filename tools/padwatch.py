#!/usr/bin/env python3
"""Watch the pad's live readings on a PAD_PROBE build (app: make PAD_PROBE=1).

  padwatch.py [SECONDS]     prints reading / average / touched, ~20 a second
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tk

fd = os.open(tk.find(), os.O_RDWR)
end = time.time() + (float(sys.argv[1]) if len(sys.argv) > 1 else 15)
lo = hi = None
while time.time() < end:
    r = tk.ask(fd, 0x7E)
    if r[0] != 0x7E:
        sys.exit('not a PAD_PROBE build')
    raw, base, t, d = r[4] | r[5] << 8, r[6] | r[7] << 8, r[8], r[9]
    lo = raw if lo is None else min(lo, raw)
    hi = raw if hi is None else max(hi, raw)
    bar = '#' * max(0, (raw - base) // 4)
    print('%4d  avg %4d  %s %s %s' % (raw, base, 'T' if t else '.', 'D' if d else '-', bar[:60]), flush=True)
    time.sleep(0.05)
print('reading range %d..%d' % (lo, hi))

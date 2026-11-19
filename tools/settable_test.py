#!/usr/bin/env python3
"""Wait for the window (a 4 s hold on the pad), then write a test table
('.' -> "Hello", '-' -> "TapKey works") and install an app.

  settable_test.py APP.hex [WAIT_SECONDS]
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tk

LETTERS = {c: 4 + i for i, c in enumerate('abcdefghijklmnopqrstuvwxyz')}


def keys(s):
    out = []
    for c in s:
        if c == ' ':
            out.append(0x2C)
        else:
            out.append(LETTERS[c.lower()] | (0x80 if c.isupper() else 0))
    return out


def entry(code, s):
    bits = 0
    for c in code:
        bits = bits << 1 | (c == '-')
    return bytes([(bits << 3) | (len(code) - 1)] + keys(s) + [0])


table = entry('.', 'Hello') + entry('-', 'TapKey works') + b'\xff'
fd = os.open(tk.find(), os.O_RDWR)
end = time.time() + (float(sys.argv[2]) if len(sys.argv) > 2 else 120)
print('waiting for a 4-second hold on the pad...', flush=True)
while time.time() < end:
    if tk.ask(fd, 0x40)[7] & 1:
        break
    time.sleep(0.2)
else:
    sys.exit('no hold seen')
print('window open', flush=True)
for at in range(0, len(table), 32):
    chunk = table[at:at + 32]
    r = tk.ask(fd, 0x61, at, len(chunk), chunk)
    if r[0] != 0x61:
        sys.exit('WRITE refused at %d' % at)
r = tk.ask(fd, 0x60, 0, len(table))
print('table written and read back: %s' % ('ok' if r[4:4 + len(table)] == table else 'MISMATCH'), flush=True)
tk.update(fd, sys.argv[1])
os.close(fd)
time.sleep(2)
fd = os.open(tk.find(), os.O_RDWR)
tk.info(fd)

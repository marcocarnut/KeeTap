#!/usr/bin/env python3
"""Wait for the window (a 4 s hold on the pad), then write a test table
('.' -> "Hello", '-' -> "TapKey works", '..' -> a tune) and install an app.

  settable_test.py APP.hex|- [WAIT_SECONDS]     (- : write the table only)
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


def ode():
    """{tone}: Ode to Joy's opening, two octaves up (the disc is weak low)."""
    E, F, G, D, C = 88, 89, 91, 86, 84
    notes = [E, E, F, G, G, F, E, D, C, C, D, E, E, D, D]
    lens = [22] * 12 + [33, 11, 44]
    out = []
    for n, d in zip(notes, lens):
        out += [n, d, 0x80, 3]          # a short rest: repeated notes apart
    return [0x81, 0xF0, len(out) // 2] + out


table = (entry('.', 'Hello') + entry('-', 'TapKey works')
         + bytes([0x01]) + bytes(ode()) + b'\0' + b'\xff')   # '..'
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
back = b''
for at in range(0, len(table), 32):        # READ answers 32 bytes at most
    n = min(32, len(table) - at)
    back += tk.ask(fd, 0x60, at, n)[4:4 + n]
print('table written and read back: %s' % ('ok' if back == table else 'MISMATCH'), flush=True)
if sys.argv[1] != '-':
    tk.update(fd, sys.argv[1])
os.close(fd)
time.sleep(2)
fd = os.open(tk.find(), os.O_RDWR)
tk.info(fd)

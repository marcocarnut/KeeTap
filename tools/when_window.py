#!/usr/bin/env python3
"""Wait for the window (a 4 s hold on the pad), then install an app.

  when_window.py APP.hex [WAIT_SECONDS]
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tk

fd = os.open(tk.find(), os.O_RDWR)
end = time.time() + (float(sys.argv[2]) if len(sys.argv) > 2 else 120)
print('waiting for a 4-second hold on the pad...', flush=True)
while time.time() < end:
    if tk.ask(fd, 0x40)[7] & 1:
        break
    time.sleep(0.2)
else:
    sys.exit('no hold seen')
tk.update(fd, sys.argv[1])
os.close(fd)
time.sleep(2)
fd = os.open(tk.find(), os.O_RDWR)
tk.info(fd)

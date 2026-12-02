# KeeTap

**English** · [Português](README.pt-BR.md)

A single-key USB device that takes morse code taps and signs SSH logins.

KeeTap is [DigiMacro](https://github.com/marcocarnut/DigiMacro)'s bigger
sibling. It runs on an ATmega32U4 (a DFRobot Beetle) instead of the ATtiny85
Digispark. Like DigiMacro, it acts as a
programmable keyboard and mouse, driven by morse code tapped on a touch pad
or by an infrared remote, and it can type your six-digit TOTP codes. KeeTap
adds:

- **An SSH signer.** Up to two ECDSA P-256 keys (`ecdsa-sha2-nistp256`),
  made on the board, that never leave it. The board signs only when someone
  taps a code whose macro says `{sign N}`. The keys are wrapped with a
  32-byte share kept on the computer, so the board alone is useless to a
  thief.
- **A random number generator.** An entropy pool fed by the chip's own
  noise (the bandgap reference, the watchdog oscillator's jitter), with
  health tests, through an Ascon sponge. The `RANDOM` request serves it
  (`tools/ktrand.py`).
- **A beeper** (`{tone}`), using the same piezo disc as the touch pad.
- **A clock that learns its drift.** Each time it is set, it compares
  itself with the computer's time and trims itself.
- **A bootloader of its own (the core).** The app is updated over USB from
  the configuration page, and the SSH keys are wiped on every update.

The same configuration page serves both boards:
**https://digimacro.postcogito.org** (Chrome or Edge on a computer).

**On Linux**, the board is root-only until a udev rule says otherwise, for
the page and for `keetap-agent` alike. KeeTap shares DigiMacro's USB ID, so
[DigiMacro's rule](https://github.com/marcocarnut/DigiMacro/blob/main/web/60-digimacro.rules)
covers it:

    sudo cp 60-digimacro.rules /etc/udev/rules.d/
    sudo udevadm control --reload

Then unplug the board and plug it back in. On Windows and macOS the page
needs nothing installed.

KeeTap was called TapKey until December 2026.

## Status

KeeTap works on real boards and is in daily use, but it is not released
yet. See [PLAN.md](PLAN.md) for the milestones and the decisions behind
them, and [FIDO2.md](FIDO2.md) for an idea under consideration.

## What's here

| | |
|---|---|
| [HARDWARE.md](HARDWARE.md) | the parts and the wiring |
| `core/` | the core: the bootloader in the boot section, the USB device, the update protocol |
| `app/` | the app: DigiMacro's firmware brought to the 32U4, plus the signer, the RNG and the clock |
| `app/ecc/` | micro-ecc with our AVR work: assembly P-256 reduction, Barrett reduction mod n, a compact multiply, a fixed-base comb (signing in 0.88 s) |
| `agent/` | `keetap-agent`, an SSH agent for KeeTap boards ([agent/README.md](agent/README.md)) |
| `tools/` | `kt.py` (information, the clock, updates), `ktsign.py` (the signer by hand), `ktrand.py` (random numbers) |
| `test/` | simulator tests for the core and the app |

## Building

You need `avr-gcc`, `avr-libc`, GNU make and Python 3.

    make                 # core/keetap-core.hex, app/keetap.hex
    make flash           # by ISP (USBasp): the core and the app, once
    make test            # the simulator tests and the agent's tests

The simulator tests use `sim32u4` from simavr-softusb, which they expect at
`../../simavr-softusb` (see `test/Makefile`). The agent's tests need only
OpenSSH.

Once the core is on the board, update the app from the configuration page
or with `tools/kt.py update app/keetap.hex --wipe-keys`. Updates **erase
the SSH keys** by design: new firmware receives the share, so it must not
find keys it could unwrap.

## USB IDs

For now KeeTap uses `16c0:27db`, the ID it shares with DigiMacro. Its own
ID from pid.codes is pending.

## Licence

Copyright © 2026 Marco Carnut.

The firmware, the agent and the tools are free software under the **GNU
General Public License, version 2**: see [LICENSE](LICENSE). The hardware
description ([HARDWARE.md](HARDWARE.md)) is under the **CERN Open Hardware
Licence Version 2 – Permissive**. You are free to use, build, modify and
share both.

Included work by others:

- [micro-ecc](https://github.com/kmackay/micro-ecc) by Kenneth MacKay, BSD
  2-clause (`app/ecc/`, with our AVR additions)
- [ascon-c](https://github.com/ascon/ascon-c), the Ascon permutation for
  AVR, CC0 (`app/ascon_permute.S`)

KeeTap builds on the author's own DigiMacro (GPLv2) and EPDPages.

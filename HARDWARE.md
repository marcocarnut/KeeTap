# KeeTap hardware

KeeTap is an off-the-shelf **DFRobot Beetle** (ATmega32U4, 16 MHz, USB) plus
at most two extra parts. There is no PCB of our own: this page is the whole
hardware design.

## Parts

| Part | What for | Needed? |
|---|---|---|
| DFRobot Beetle (DFR0282), or any ATmega32U4 board with the same pins | everything | yes |
| A piezo disc, bare (about 20–27 mm, the kind with an outer brass ring and an inner ceramic electrode) | the touch pad **and** the beeper | yes |
| An IR receiver module, 38 kHz, TSOP4838 or any of its kind (VS1838B and similar) | macros from a remote control that speaks NEC | optional |
| An AVR ISP programmer (USBasp or any clone, or an Arduino as ISP) | installing the core once | to build one |

## Wiring

| Beetle pin | AVR pin | Goes to |
|---|---|---|
| D10 | PB6 (ADC13, OC4B) | the piezo disc's **outer ring** (the brass): the pad you touch |
| D9 | PB5 (ADC12, /OC4B) | the piezo disc's **inner electrode** (the ceramic side) |
| RX | PD2 (INT2) | the IR receiver's output |
| 5V / GND | | the IR receiver's supply |
| D13 | PC7 | the Beetle's own LED (nothing to wire) |

The disc needs no other parts:

- **As a pad**, it is read through the ADC as a capacitive divider: the
  firmware charges it, shares the charge with the ADC's sample-and-hold, and
  a finger shows as a higher reading. The inner electrode floats while the
  pad is read and is held low between readings, which bleeds off the charge
  the piezo makes when it is pressed.
- **As a beeper**, Timer4 drives the two terminals in opposite phase, so the
  disc sees a square wave of about twice the supply (~10 V peak to peak).
  It is loudest near 3.5 kHz when taped to the board.

The IR receiver is optional; a board without one behaves the same.

A plain pushbutton from D10 to GND can stand in for the disc (no beeps).

## Building one

1. Solder the disc's two wires to D10 (ring) and D9 (centre). Tape or glue
   the disc to the back of the board, brass side out.
2. Optionally, wire the IR receiver: output to RX, supply to 5V and GND.
3. Install the core with an ISP programmer (`make flash` at the top of the
   repository; it replaces the Beetle's Caterina bootloader). After that,
   the app is installed and updated over USB from the configuration page.

## Licence

This hardware description is licensed under the **CERN Open Hardware
Licence Version 2 – Permissive** (CERN-OHL-P-2.0). The firmware and the host
software are under the GPL, version 2: see [LICENSE](LICENSE).

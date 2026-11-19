# TapKey — plan

A DigiMacro-style morse macro keyboard/mouse on an ATmega32U4 Beetle (DFRobot DFR0282, 16 MHz
crystal), with an on-device ECDSA P-256 key that signs SSH requests from the garmin agent's
daemon when the user taps a `{sign}` macro.

Status legend: `[x]` done · `[~]` in progress · `[ ]` to do · `(?)` needs a decision.
ECC work (benchmarks, asm generators, models, cross-checks) lives in `../microecc`; this repo
vendors its tested output.
Sibling projects referenced: `../microecc`, `../DigiMacro`, `../EPDPages`, `../DigisparkRNG`, `../garmin`,
`../tinytotp`, `../simavr-softusb`, `../microsha256` (empty so far).

---

## Decisions so far (and why)

| # | Decision | Why |
|---|---|---|
| D1 | ECC: micro-ecc + our AVR changes (asm P-256 reduction, Barrett mod n, compact block mult/square, fixed-base comb). Sign 0.88 s, keygen 0.84 s, ~13.3 KB signer-only. | M0 measurements, confirmed on hardware within 0.1 %. Karatsuba tried: not worth it (branch `karatsuba`). |
| D2 | The core **is the bootloader** (boot section), replacing Caterina. Base: EPDPages' 32U4 core, brought to DigiMacro parity. | On the 32U4, SPM only runs from the boot section, so DigiMacro's "core below the app" design can't write the app. Caterina also lets anyone read flash and EEPROM. |
| D3 | Installed by ISP (the user has a programmer; pins to be soldered on the Beetle). | Nothing on the chip can replace its own bootloader. |
| D4 | Keep hfuse `D8`: 4 KB boot section, BOOTRST, EESAVE **off**. App area 0x0000–0x6FFF (28 KB). | Room for the core to grow. A chip erase wipes the EEPROM. Only ISP can change fuses anyway. |
| D5 | **No FREAD** in the core. The core reads each page back after writing it and refuses on mismatch. | FREAD's only user was the ATtiny85 core updater (`web/coreupdate.js`). Without it, nothing can read flash over USB. |
| D6 | USB serial number = the chip's unique ID from its signature row (EPDPages' approach). | Stable, no entropy needed in the core, so the RNG lives entirely in the app. |
| D7 | The device looks like a DigiMacro to the existing page (same HID personality and protocol). The page learns to tell boards apart by INFO's board type, and gates `{sign}`/`{refuse}` on it. Own PIDs requested from pid.codes; develop with `16c0:27db` meanwhile. | Reuse the page. ATtiny85 boards in the field keep the old ID, so the gate must rely on INFO, not on the VID:PID. |
| D8 | No encrypted channel over USB. | Its threats (sniffing, MITM, a rogue central) are radio threats. Whether to keep a lightweight HMAC binding against other local processes is still open (Q3). |
| D9 | Key at rest: encrypted with a 32-byte share held by the agent (like the garmin watch, without a PIN). **Plus** the core wipes the key's EEPROM area on the first PAGE write of any app update. | The share protects a lost/stolen board and EEPROM dumps. The wipe protects against malicious firmware, which would otherwise receive the share at the next session. Cost: new firmware = new SSH key. |
| D10 | Nonces precomputed in RAM while idle: up to 4 tuples (k⁻¹, r, r·d), 96 B each. Signing after the tap = SHA-256 + one modular multiply (~ms). | Same scheme as the garmin watch (~115 ms after START there). RAM-only means a power cut can never cause nonce reuse. r·d needs the unlocked key. |
| D11 | The precompute is resumable: one comb row (~14 ms) per `app_loop` pass. | Keeps pad, IR and typing responsive. No batching needed at sign time. |
| D12 | Pins: piezo disk outer ring = touch pad on **D10** (PB6, ADC13, OC4B); inner terminal on **D9** (PB5, ADC12, OC4B inverse) — floating with its digital buffer off when idle, Timer4 complementary PWM to beep. IR receiver on **RX** (PD2/INT2). Status LED D13 (PC7). RNG ADC noise on ADC1−ADC0 (PF1/PF0, not broken out). | Touch uses EPDPages' ADC method, which needs ADC pins. Push-pull drive gives ~10 Vpp beeps. INT2 suits the NEC decoder. Leaves A0–A2, SCL/SDA and TX free. |
| D13 | App base = DigiMacro's **C** app (last C commit `6f530fe`), not the asm one. `{totp}` via tinytotp's PRECOMP asm (372 B). | The asm app is tied to ATtiny85 registers and its 4 KB limit. tinytotp already ran on a 32U4. |
| D14 | EEPROM layout B: table 0x000–0x37F (896 B), DigiMacro's 32 settings at 0x380 (same offsets as from its 0x1E0; password 0x394), TapKey's own settings 0x3A0–0x3BF, key area 0x3C0–0x3FF (two 32-byte slots). READ/WRITE reach 0x000–0x3BF only; INFO's EEPROM size says 960. | Room for more macros and settings; the key area stays unreachable over USB. The page keeps one base address per board. |
| D15 | `{tone}` = `0x81 F0 n` + n × (MIDI note 1..127 or rest ≥ 128, duration ×10 ms); `0x81 EF`/`EE` set aside for `{sign}`/`{refuse}`. Beeper: Timer4 push-pull on D10/D9, loudest ~3500 Hz on the taped disc. | Cheap note table (octaves are shifts); the table walk steps over the notes so their bytes are free. |
| D16 | Signing keys live in the key area's slots, never in the table; `{sign N}` names a slot. Precomputed tuples (k, k⁻¹, r) are key-independent; r·d is computed at sign time (~1 ms). | A key in the table would be readable over USB (behind a hold) and decryptable with the host's K: no stronger than a DigiMacro secret. |

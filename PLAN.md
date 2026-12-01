# KeeTap — plan

A DigiMacro-style morse macro keyboard/mouse on an ATmega32U4 Beetle (DFRobot DFR0282, 16 MHz
crystal), with an on-device ECDSA P-256 key that signs SSH requests from the garmin agent's
daemon when the user taps a `{sign}` macro.

Named TapKey until 2026-12-01; renamed KeeTap because Tapkey GmbH (Vienna) holds the TAPKEY
mark for access control. Internal identifiers keep the old name where existing boards, backups or
key files depend on it: the app header's magic `TK`, the C prefixes `TK_*`, the page's board id
`tapkey` in backup files, the `TAPKEY` line of the page's key file.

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
| D14 | EEPROM layout B: table 0x000–0x37F (896 B), DigiMacro's 32 settings at 0x380 (same offsets as from its 0x1E0; password 0x394), KeeTap's own settings 0x3A0–0x3BF, key area 0x3C0–0x3FF (two 32-byte slots). READ/WRITE reach 0x000–0x3BF only; INFO's EEPROM size says 960. | Room for more macros and settings; the key area stays unreachable over USB. The page keeps one base address per board. |
| D15 | `{tone}` = `0x81 F0 n` + n × (MIDI note 1..127 or rest ≥ 128, duration ×10 ms); `0x81 EF`/`EE` set aside for `{sign}`/`{refuse}`. Beeper: Timer4 push-pull on D10/D9, loudest ~3500 Hz on the taped disc. | Cheap note table (octaves are shifts); the table walk steps over the notes so their bytes are free. |
| D16 | Signing keys live in the key area's slots, never in the table; `{sign N}` names a slot. Precomputed tuples (k, k⁻¹, r) are key-independent; r·d is computed at sign time (~1 ms). | A key in the table would be readable over USB (behind a hold) and decryptable with the host's K: no stronger than a DigiMacro secret. |
| D17 | One page for both boards: DigiMacro's page, branch `keetap` in ../DigiMacro (board profiles from INFO, `{tone}`, KeeTap app updates, board-bound backups). | Reuse the page; DigiMacro boards keep every old behaviour. |
| D18 | The core stays as it is; the watchdog is sampled for entropy only at power-on, in `app_setup()`. Bandgap credited 1/4 bit/sample (assessed 0.79); differential channels never credited. | Sampling and supervising cannot share one watchdog without losing the reset when interrupts are off; a seeded, ratcheted pool needs no continuous watchdog. |
| D19 | Signer protocol over the vendor report, verbs 0x50–0x56: SIGNER (state), SHARE (32 B, no gate), PUBKEY, KEYGEN (both gates + share), SIGN (slot, id, 32-byte digest; no gate: the tap is the gate), RESULT, CANCEL. Slot i holds d XOR an Ascon keystream keyed by (share, slot, a counter bumped per keygen); `TK_OWN` holds an 8-byte share check and the counters. The first share binds a board with no key; then a wrong one is refused. A request beeps (again every 4 s), waits 30 s for `{sign N}` (`0x81 EF N+1`) or `{refuse}` (`0x81 EE`); statuses are the garmin agent's. | The host hashes (no SHA-256 on the board, which can't show what it signs anyway). Ascon is already on board for the pool. One request at a time keeps RAM and reasoning small. |
| D20 | The garmin daemon drives KeeTap as a second signing backend (garmin-c2's `keetap.py`): routed by key blob, never blocking its GLib loop, one share per board at `~/.config/keetap/<serial>.share`, slot names from its config, a desktop notification while the board waits. **KeeTap taps never approve upstream (gnome-keyring) keys**, and there's no per-request MAC. | KeeTap can't show what is being approved; the watch can. A MAC buys nothing against a same-uid process, which can read the share file; context (the notification) is the answer to a confused tap. |

---

## M0 — ECC feasibility  `[x]`

All in `../microecc`:
- [x] micro-ecc on simavr; patched its single-curve AVR asm crash (`bench/asm_avr-single-curve-fix.patch`)
- [x] asm P-256 reduction, Barrett mod n, compact block mult/square, fixed-base comb (`p256asm/`, `comb/`)
- [x] Verified: Python models, on-chip edge vectors, OpenSSL cross-checks (`xcheck/`)
- [x] Real Beetle within 0.1 % of the simulator (`hw/`). Original Beetle flash backed up in `hw/backup/`

## M1 — 32U4 core at DigiMacro parity  `[~]`

Start from `../EPDPages/boot` + `src/usbdev.c` (1.8 KB, polled USB, crash-safe trailer, constant-time password). Simulator first (`sim32u4`), then ISP onto the Beetle.

- [x] Core written from EPDPages' USB engine + DigiMacro's core logic (`core/`): 16 MHz, Beetle board ID in INFO [20]. 2,786 B of 4,064, RAM below 0x1D6
- [ ] USB personality as DigiMacro's (full-speed native USB instead of V-USB):
  - [x] HID interface: keyboard (report 1, with LED output report), vendor feature report 2 (36 B, usage page 0xFF00), mouse (report 3, relative) — DigiMacro's report descriptor byte for byte
  - [x] Vendor interface without endpoints, for WebUSB control transfers (Android Chrome)
  - [x] Drop CDC
  - [x] Serial = chip unique ID (D6) (simulator reads it as all F; check on hardware)
  - (?) Boot-protocol keyboard / 6KRO: later, if wanted
- [x] Core owns `main()`; app header (at 0x00AC, after the app's vector table; `app/apphdr.S`, `app/apphex.py`) with `app_setup` (before USB, 8 s watchdog), `app_loop`, `app_request`, magic, length, version, **API number**, CRC-16. The app keeps its own vector table (IVSEL = 0)
- [x] API table (16 slots, at 0x7FE0): `corePoll`, `hidReady`, `hidAwake`, `hidSend`, `hidRestart`, `hidReport`, `hidPassSet`, `hidUnlock`, `hidUnlocked`, `hidLock`, plus 32U4 extras later (e.g. frame counter / ms clock from `UDFNUM`; the simulator has no SOF)
- [x] Watchdog supervision: 8 s for setup, 2 s per loop iteration (refreshed by `corePoll`). A watchdog reset or a crash into address 0 → HALTED (core only)
- [x] Update window enforced in the core (6 s after plug-in, or reopened by the app via UPDATE behind hold and password)
- [x] Protocol verbs handled by the core: INFO (+ fuses and lock bits), RESTART, UNLOCK, SETPASS, PAGE (128-byte flash pages; 4 reports per page), COMMIT (two-phase, then watchdog soft reset), UPDATE. No FREAD (D5)
- [x] `quiet()` (interrupts off for good, watchdog off) before SPM; page read-back verify; armed SPM (DigiMacro's stray-jump guard)
- [x] Key-wipe hook: an update erases the key slot (EEPROM 0x3C0, 64 B) before its first page is written (D9)
- [x] Sim tests (`test/test_core.py`, USB/IP host in Python, no root): enumerate, strings, INFO, FREAD refused, update + commit, key wipe, keyboard reports, window + reopen, password (wrong / turned away / right), update cut off by power, HALTED (hang, crash), replug
- [ ] Host-side unit tests + ABI checker (port `DigiMacro/core/test`, `tools/checkcore.py`)
- [x] Size check in the build: fits below the table; no .data (no C runtime); RAM below APP_RAM
- [x] Hardware (2026-11-18, DigiISP as usbasp-clone, `make flash`): core + test app installed over Caterina, fuses kept FF/D8/CB, lock bits open. Enumerates full speed as KeeTap / postcogito.org, serial = chip ID (`2344C474639351A07729`); INFO right; update over hidraw (`tools/kt.py update`: 7 pages in 0.1 s, committed, v2 runs); hung app → watchdog → HALTED → recovered by an update from core only
- [ ] An app update from the DigiMacro page (needs the page's 128-byte-page support: M3)

**Done when:** a dummy app is installed and runs through the core on a real Beetle from the DigiMacro page, and all sim tests pass. (All but "from the page" done: that moves to M3.)

## M2 — App: DigiMacro on the 32U4  `[~]`

- [x] Port the C app (`6f530fe`; `app/keetap.c`, `app/hidusb.c`: DigiMacro's files with only the hardware patched; READ/WRITE confined to the 512-byte map, so never the key slot): table walk and escapes, playback, morse decoder, lockout, secrets (XTEA-CTR), power-on macro, IR NEC decoder (INT2), `app_request` verbs, LEARN, KEYAUTH/PROVE
- [x] Touch pad: EPDPages' ADC method and thresholds on the piezo's outer ring (D10), inner terminal floating (D9, DIDR set). On hardware (2026-11-19, 15 mm disc taped to the chip, no series resistor): idle 544–563, a finger +54..+467 (median +407) against a threshold of ~+38; taps, dashes and a 6 s hold all register. `make PAD_PROBE=1` + `tools/padwatch.py` for tuning **Fixed 2026-11-19:** released touches sometimes stayed down (dot read as dash, an unasked window, a dot read as `..`): idle readings cluster at ~-6 and ~+17 (to +28), and EPDPages' release threshold (+18) sat inside the upper cluster. Now press at average+1/8 (~+72), release at +1/16 (~+36); the inner terminal is held low between readings to bleed piezo charge. Re-measured: no stuck touches, taps +421 median.
- [x] Beeper: Timer4 complementary PWM on D9/D10 (~10 Vpp); loudest ~3500 Hz on the taped disc; the pad's readings start over after a beep. `{tone}` (D15) plays melodies from macros (on hardware: Ode to Joy)
- [x] EEPROM map for 1 KB: layout B (D14)
- [x] Clock and `{totp}` as DigiMacro 19 (app version 19): clock off the crystal (keeps time while the host sleeps), CLOCK 0x6C (read ungated; set behind hold + password), KEYAUTH with the time; `{totp}` = `0x80 7F` + 40 bytes of midstates, HMAC-SHA1 in C (`sha1_block` ~1.2 KB; tinytotp's 372-byte asm could replace it if flash gets tight). Sim: RFC 6238 vector, no-clock `000000` stop, KEYAUTH time.
- [x] Lock the clock to USB frames (`UDFNUM`): the resonator runs +880 ppm, so the clock counts the host's frames, the timer (corrected by the error learned against them) while the host sleeps. **App 23 (2026-11-20):** frames judged over 16 ms or more -- app 22 took a stopped count (a host asleep, or the simulator, which makes no frames) for agreement a tick at a time, and its clock stood still
- [x] The trim (0x3B0, 0.01 ppm), learned (app 23, `app/clocklearn.h`): the overnight run (`keetap-drift-1.txt`, 9.5 h, host awake) found the board -18.4 ppm against NTP and 0.0 against the laptop's raw clock -- the laptop's crystal, not the board's, so the trim is per host. Each set of a running clock judges the interval since the first set: after 6 h (the host awake: the timer under 0.1% of it), a correction of up to 100 ppm is applied to the trim; sets too soon carry their offset and leave the interval going (the page sets the clock whenever it opens). The page shows it and sets the trim by hand; `kt.py clock` too. Host test `test/test_clocklearn.c`. **To do on the board:** check that it learns about +18.4 ppm after a night plugged in, and that a suspend gives the "host slept" verdict with the clock still running
- [x] Sim test `test/test_app.py`: tap/dash typing, unknown code, hold → window, READ/WRITE never reach the key slot
- [ ] Reuse DigiMacro's scenario tests where possible (`test/diff/scenarios.py`) against `sim32u4`

**Done when:** the DigiMacro page programs the Beetle, and the macros, IR, TOTP and beeps work on hardware.

## M3 — Page and IDs  `[ ]`

- [x] Page recognises the board from INFO (D17, branch `keetap` in ../DigiMacro; not merged or deployed): profiles, `{tone}` for KeeTap only, KeeTap app updates, board-bound backups; DigiMacro's test suite passes
- [ ] Enable `{sign}`/`{refuse}` there when they exist
- [x] `{secret}` on KeeTap: digimacro-host knows KeeTap by its names and 20-digit serial, and takes its serial's line or the `TAPKEY` line (the page's key file) it proves it holds (DigiMacro fb9a035)
- [ ] Encode `{sign}`/`{refuse}` as new escapes (pick unused `81 xx` codes); the ATtiny85 app must treat them as no-ops or never receive them
- [ ] Apply to pid.codes for PIDs (DigiMacro ATtiny85 and Beetle); page accepts old and new IDs
- [ ] App update flow for 128-byte pages and the Beetle's layout

## M4 — RNG  `[x]`

- [x] Measured (2026-11-19, `make RNG_PROBE=1` + `tools/rawcap.py`, SP 800-90B `ea_non_iid` from ../DigisparkRNG): bandgap vs AVcc (MUX 0x1E) **0.79** bits/sample; temperature sensor 0.37; differential 0x0F 2.79 and 0x3C 1.82, but those ride on unconnected pins (environment-dependent: never credited). Floating single-ended inputs swing with settling transients.
- [x] The watchdog cannot be sampled continuously: the core's `corePoll()` `wdr` keeps restarting it. Sampled at power-on instead, borrowed in `app_setup()` (core unchanged, D18).
- [x] `app/rng.c`: Ascon sponge (ascon-c avr_lowsize, CC0), self-test; bandgap batches of 16 (after a discard) from the loop, credited 1/4 bit, health tests RCT 52 / APT 374 (H = 0.79, α = 2⁻⁴⁰); boot watchdog seed of 128 intervals credited 1/2 bit only if all pass (RCT 81 / APT 432 for H = 0.5), bounded wait; 512 credited bits to seed; squeeze on demand, ratchet after every request; fail closed.
- [x] Sim tests (`test/test_rng.py`): noiseless ADC → bandgap health failure → no output; with `RNG_SIM_NOISE` → seeded, 50 distinct outputs, ~50 % ones. (The sim's watchdog is patterned yet passes health tests: they catch dead sources, not weak ones.)
- [x] Re-measured in place on the board (app 20, 1M of the pool's own bandgap samples as absorbed): **1.36** bits/sample. Credit stays 1/4.
- [x] Boot watchdog intervals over 10 power-ons (1,280, too few for a firm figure): **3.19** bits/interval. Credit stays 1/2.
- [x] RANDOM (0x57, app 23, no gate): 32 bytes of the pool's output a request, the same squeeze and ratchet as the signer's (never the capacity), nothing until seeded; `tools/ktrand.py` streams it (`ktrand.py | RNG_test stdin8`). Round trips measured on app 22: 1.3 ms, ~24 KB/s before Ascon's own time
- [ ] PractRand over `ktrand.py` on the board
- [ ] Hedged nonces: as built (M5), k comes from the pool alone, since the tuples are computed before any key or message is known (D16). Hedging with the key would tie tuples to a slot; to decide.

## M5 — Signer, device side  `[~]`

- [x] ~~SHA-256 on the board~~: the host hashes, the board signs the 32-byte digest (D19)
- [x] Key: generated on device from the pool (M4), stored wrapped with the agent's share (D9, D19); public key export
- [x] Precompute: the comb in steps (`uECC_comb_start/step/finish` in ../microecc), a column per `app_loop` pass (D11); tuples (1/k, r) in RAM, four ahead (D10, D16); each wiped after use. The comb waits while a code is being tapped (its 13 ms steps stretched the pad's filter: `..` read as `-`)
- [x] Sign: s = k⁻¹(e + r·d) mod n, r, s ≠ 0; `{sign N}` / `{refuse}` act on the request waiting, otherwise do nothing
- [x] Protocol over the HID vendor report (D19); beep on a request, every 4 s while it waits; 30 s → TIMEOUT
- [x] Simulator: `test/test_signer.py` (share binding, keygen gates, sign/refuse/wrong slot/cancel/timeout, replug and unlock, OpenSSL verifies); kernel-attached via usbip, `ssh-keygen -Y verify` accepts its SSHSIG signatures (`tools/ktsign.py`)
- [x] On the Beetle (2026-11-19): keygen 1.1 s; a tapped SSHSIG verified by `ssh-keygen -Y verify`; through the garmin daemon too (M6). `{sign N}`/`{refuse}` stop the macro when nothing waits (app 21). App 21's install erased that first key, as D9 says: an update means a new key
- [x] The page (DigiMacro branch `keetap`, fb9a035): `{sign N}`/`{refuse}` for KeeTap boards only (D7); an SSH keys section (state, fingerprints, OpenSSH line, keygen in an empty slot once the agent gave the share); the firmware dialog names the keys an update erases and wants a box ticked; ships app 21

## M6 — Signer, daemon side (`../garmin`)  `[ ]`

- [ ] `UsbTransport` (hidraw) next to `BleTransport`; selected by config
- [x] Standalone agent for people without the watch (2026-11-25): `agent/` (keetap-agent), the garmin agent's KeeTap half without GLib/GUdev/watch; same share file; tested with fake boards behind a real ssh-agent and OpenSSH's tools; `keetap-agent keys` checked against the real board. **To do:** one real signature with a tap; decide whether the garmin agent imports this package instead of its own copy (that session's call)
- [ ] Show the request on the laptop (user, server, forwarded, requesting command) as a notification. Port the watch's KNOWN/NEW/KEY CHANGED host enrollment to the daemon
- [ ] Share creation at pairing and delivery at each session
- [ ] Several devices at once (watch + Beetle), optional
- [ ] KATs: fixed-k ECDSA vector (`bench/tools/gen_ecdsa.py`), end-to-end with `ssh`

## M7 — Hardening and release  `[ ]`

- [ ] Final lock bits (block ISP read-back and SPM writes into the boot section), fuses check in INFO
- [ ] HARDENED_MODE for the Beetle: threat model, what the share/wipe/password/lock bits do and don't cover
- [ ] Final PIDs in the core before the last ISP install
- [ ] Install guide (ISP), README, page docs

---

## Budgets (estimates)

**Flash** — core: ≤ 4 KB boot section. App (28 KB):
| Part | KB |
|---|---|
| ECC (keygen, sign, comb, no verify/ECDH) | ~13.3 |
| DigiMacro app logic (C) | ~4–5 |
| SHA-256 | ~1–1.5 |
| Ascon RNG + health tests | ~1.5 |
| Signer protocol, key wrap, precompute | ~1.5 |
| tinytotp | 0.4 |
| **Total** | **~22–23** (5–6 KB spare) |

**RAM** (2.5 KB): ECC stack peak ~1 KB; nonce tuples 384 B; Ascon pool ~120 B; USB state, report buffers, macro playback, clock: TBD in M1/M2.

## Open questions

- Q1 (?) Exact lock-bit value (M7).
- Q2 EEPROM map: layout B (D14).
- Q3 No MAC binding (D20): a same-uid process can read the share; hidraw permissions keep other users out.
- Q4 Series resistor on the piezo's inner terminal: none fitted (no small one at hand); the disc is taped firmly to the chip, which also helps it sound.
- Q5 (?) Should the core also erase the secrets' check value (8 bytes) on an app update, so new firmware cannot pass PROVE and get the host's K? Protects every {secret}; costs re-registering the host key after each update. The user is thinking it over.

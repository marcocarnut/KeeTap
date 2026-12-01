# FIDO2 on KeeTap: draft idea, under consideration

**Status:** a draft, not a decision. Nothing here is planned yet. It records
what it would take for KeeTap to act as a FIDO2 security key, so that the
one choice that can't wait (the USB descriptors in the core, below) is made
knowingly.

## In short

KeeTap could work as a basic **FIDO2 security key**: a second factor for
sites such as Google or GitHub, with a tap as the user-presence check. It
fits the design well. It **can't be a passkey device** (no discoverable
credentials, no PIN), and it **doesn't fit in today's spare flash** without
giving something up. RAM is a harder limit than flash.

## What already fits

- **The tap is user presence.** A `{fido}` macro (or `{sign}`) approves,
  `{refuse}` refuses, the same flow as SSH.
- **The crypto is the same.** FIDO's main algorithm, ES256, is the P-256
  ECDSA we already have, with key generation on the board and the
  precomputed signing values. Those values don't depend on the key, so FIDO
  signatures would also be near-instant.
- **Ascon** derives the credentials. A credential ID is a nonce plus a tag
  computed with a master secret and the site's hash (rpIdHash); the key is
  derived again at each use. Nothing per site is stored in EEPROM.
- **Signature counter:** CTAP allows it to stay at 0, which saves EEPROM
  wear.
- **Attestation:** "packed" self-attestation, signed with the credential's
  own key. AAGUID all zeros. No certificate needed.

## What's missing (rough flash estimates)

| Part | KB |
|---|---|
| CTAPHID framing: channels, INIT, PING, CBOR, CANCEL, KEEPALIVE, ERROR | ~0.7 |
| Streaming CBOR reader and writer: makeCredential, getAssertion, getInfo, reset | ~1.5 |
| SHA-256 on the board (today the host hashes for SSH; FIDO needs the board to hash the site's name and the data it signs) | ~0.6–1.0 |
| Credential derivation and wrapping | ~0.3 |
| authData, COSE key, DER signatures, self-attestation | ~0.6 |
| **Total** | **~4–4.5** |

The app had **2,980 bytes spare** when this was written (app 23: 25,692
used of 28,672), so about 1.5 KB short.

Left out entirely:

- **clientPIN** (PIN support): ECDH, AES-256-CBC and HMAC-SHA256, about
  2.5–3 KB more.
- **Discoverable credentials (passkeys):** about 100 bytes of EEPROM each,
  and the macro table already uses most of the EEPROM.
- **CTAP1/U2F:** needs an X.509 attestation certificate and APDU parsing.

So: a second factor, not passwordless login. Sites that insist on passkeys
(`residentKey: required`) wouldn't accept it.

## Making room

- **Drop the fixed-base comb** (its 512-byte table plus code): about 2.6 KB.
  The ECC code shrinks from 13.3 to 10.7 KB; key generation goes from 0.84 s
  to about 2.3 s. Signing stays instant, because the precomputed values are
  still made in the background, only more slowly. Since signing no longer
  waits on the comb, it's the most expendable big part.
- **tinytotp's assembly HMAC-SHA1** in place of the C SHA-1: about 0.8 KB.
- Both together: about 6.4 KB spare, enough for the minimal FIDO2 above
  with a little left over.

## RAM is the harder problem

- Of 2,560 bytes, static data takes 1,238 and the ECC stack about 1 KB:
  some 300 bytes are free.
- A browser's makeCredential can be several hundred bytes (user names, a
  list of algorithms, an exclude list), so the board can't buffer whole
  messages.
- It would parse the CBOR as each 64-byte packet arrives, and stream its
  answer out the same way (about 280 bytes for makeCredential; the length
  can be computed up front).
- CTAP requires the platform to send map keys in canonical order, which
  makes this possible: the site's name, then the client data hash, then the
  allow list arrive in that order, so each can be hashed or checked on the
  fly.
- This is the hardest part of the engineering, and it is new code, not
  reuse.

## The core (ISP-only)

- FIDO needs **its own HID interface**: usage page 0xF1D0, 64-byte
  interrupt IN and OUT endpoints.
- It can't share the configuration interface: Chrome's WebHID blocks the
  FIDO usage page, and the OS FIDO stacks look for it.
- Room is not a problem: the core uses 2,818 of its 4,096 bytes, and the
  board uses one endpoint today.
- The core should present the FIDO interface **only when the app's header
  says it speaks FIDO**. A FIDO interface that never answers would make
  browsers hang.
- On Linux, systemd's `60-fido-id.rules` grants the seat's user access to
  FIDO devices by their usage page, with no udev rule of our own.

**The decision that can't wait:** whether that switch goes into the core
before the final ISP core (the one with the pid.codes IDs) is burned. It is
cheap in core flash, and saves a second ISP pass on every board later.

## Security trade-offs

- **No host share.** FIDO credentials have to work on any computer, so
  their master secret would live on the board alone. Unlike the SSH keys,
  someone who steals the board could use it, though they would still need
  the site's password and a tap, as with any YubiKey. That makes the lock
  bits (M7) mandatory, and READ and backups must skip the secret.
- **Updates wipe every site registration.** A firmware update erases the
  master secret, as it does the SSH keys (D9). Losing every site is harsher
  than re-adding a key to `authorized_keys`. YubiKeys avoid this by never
  updating at all.
- **A secret tap code as built-in user verification** is a possible later
  idea: it would act like a PIN entered on the device and remove the need
  for clientPIN, but it needs a retry lockout and carries spec risk.

## SSH, as a bonus

OpenSSH's `ecdsa-sk` keys work over CTAP2 through libfido2, so SSH would
work on any machine without our agent. You would lose the agent's
description of what each tap approves and its FORWARDED warning, so both
paths would stay.

## If we go this way

- A milestone after shipping (M8), prototyped in simavr, tested with
  python-fido2 and libfido2's `fido2-token`, then webauthn.io in Chrome and
  Firefox.
- Order: core switch and descriptors; CTAPHID with PING and getInfo;
  makeCredential and getAssertion; room-making as needed; lock bits.

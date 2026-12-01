# keetap-agent

An SSH agent for KeeTap boards. A board holds up to two ECDSA P-256 keys,
made on the board, and never lets them out. It signs only when somebody taps
a code whose macro says `{sign N}`, where N is the key's slot. `{refuse}`
refuses.

The agent sits in front of the agent you already have (GNOME's, or
`ssh-agent`): your other keys keep working as before, and a tap never
approves any of them.

Linux only for now: it talks to the boards through `/dev/hidraw`.

## Install

    pip install --user ./agent          # or: pip install --user './agent[verify]'
    cp agent/systemd/keetap-agent.service ~/.config/systemd/user/
    systemctl --user daemon-reload && systemctl --user enable --now keetap-agent

Then point SSH at it, in `~/.profile` or your shell's rc file:

    export SSH_AUTH_SOCK="$XDG_RUNTIME_DIR/keetap-agent.sock"

The board needs the udev rule that lets the user at the seat open it, which
is DigiMacro's `web/60-digimacro.rules`. `[verify]` adds `cryptography`, so
that every signature is checked before it is handed to SSH.

Or run it by hand: `python3 -m keetap_agent` from this directory prints the
`SSH_AUTH_SOCK=` line to use.

## Use

1. Plug the board in. The first time, the agent makes this computer's
   **share** for it (see below).
2. Make a key on the configuration page, under *SSH keys*.
3. `keetap-agent keys` (or `ssh-add -L`) prints the public key. Put it in
   the server's `~/.ssh/authorized_keys`.
4. Put `{sign 0}` in a macro (for slot 0), for example on code `.`.
5. `ssh` to the server: a notification says what the tap would approve, such
   as a login as some user on some host, asked by `ssh`. Tap the code
   within 30 seconds.

Requests that come through a forwarded agent are marked FORWARDED in the
notification: something on the remote host is asking. Approve those only if
you expected them.

## The share

A board keeps its keys wrapped with 32 bytes that it never stores itself,
the share. This computer keeps the share in
`~/.config/keetap/<serial>.share` and gives it to the board at every
plug-in. A board with no keys takes the first share it gets and is bound to
it.

- **Back the share up.** Without it the board's keys can never be used
  again, and there is nothing to recover them from.
- **Using the board on several computers:** copy the share file to each of
  them, mode 600. A board whose keys were made under another computer's
  share stays locked, and the agent says which file to copy.
- **From TapKey's days:** shares used to live in `~/.config/tapkey/`.
  Copy them to `~/.config/keetap/`, mode 600.
- **The garmin watch agent uses the same file.** Either agent can serve
  the board, but run only one of them at a time.

## What the board does not protect against

The share protects the keys against someone who takes the board without
this computer. It does not protect against someone who has both. A program
running as you can ask for signatures, but each one still needs a tap.

Updating the board's firmware erases its keys, by design: new firmware
receives the share, so it must not find keys it could unwrap.

## Tests

    python3 agent/test_agent.py

These run the agent with fake boards, in front of a real `ssh-agent`, and
use OpenSSH's own `ssh-add` and `ssh-keygen -Y sign`/`verify`.

#!/usr/bin/env python3
"""tapkey-agent's tests: the agent as it runs, in front of a real ssh-agent,
asked by OpenSSH's own ssh-add and ssh-keygen -Y sign/verify, with fake
boards in place of hidraw. A fake board speaks the signer's protocol
(app/hidusb.c, app/signer.c) with real P-256 keys, and its "tap" is the
test's say: sign, refuse, or nothing.

  python3 agent/test_agent.py
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tapkey_agent import sshwire as W                       # noqa: E402
from tapkey_agent.agent import AgentServer                  # noqa: E402
from tapkey_agent.boards import Boards                      # noqa: E402
import tapkey_agent.boards as boards_mod                    # noqa: E402
from tapkey_agent.loop import Loop                          # noqa: E402

fails = 0


def check(ok, what):
    global fails
    print("  [%s] %s" % ("ok" if ok else "FAIL", what))
    fails += not ok


REFUSED = 0xEE
OK, DENIED, ERROR, BUSY, TIMEOUT, LOCKED, CANCELLED = range(7)
PENDING = 0x80


class FakeBoard:
    """The board, as far as the agent can tell"""

    def __init__(self, serial, kind=1, app=23):
        self.serial, self.kind, self.app = serial, kind, app
        self.bound = None           # the share it is bound to
        self.share = None           # given since plugged in
        self.keys = {}              # slot -> private key
        self.req = None             # [slot, rid, digest, state, sig]
        self.tap = None             # what a tap does: 'sign', 'refuse', or None
        self.tap_after = 0.5
        self.asked_sign = 0

    def plug(self):
        self.share, self.req = None, None

    def keygen(self, slot):
        assert self.share is not None
        self.keys[slot] = ec.generate_private_key(ec.SECP256R1())

    def pub64(self, slot):
        n = self.keys[slot].public_key().public_numbers()
        return n.x.to_bytes(32, "big") + n.y.to_bytes(32, "big")

    def answer(self, cmd, a1, a2, data):
        r = bytearray(36)
        r[0], r[1], r[2] = cmd, a1, a2
        if cmd == 0x40:                                     # INFO
            r[1:3] = b"DM"
            r[3] = 3
            r[12], r[13], r[20] = 1, self.app, self.kind
            spelled = bytes.fromhex(self.serial)            # spelled low digit first
            r[21:31] = bytes(((b & 15) << 4) | (b >> 4) for b in spelled)
        elif cmd == 0x50:                                   # SIGNER
            stored = sum(1 << s for s in self.keys)
            r[4], r[5], r[6] = stored, stored if self.share is not None else 0, self.share is not None
        elif cmd == 0x51:                                   # SHARE
            if self.bound is None or not self.keys:
                self.bound = data
            if data != self.bound:
                r[0] = REFUSED
            else:
                self.share = data
        elif cmd == 0x52:                                   # PUBKEY
            if self.share is not None and a1 in self.keys:
                r[3] = 32
                r[4:36] = self.pub64(a1)[32 * a2:32 * a2 + 32]
        elif cmd == 0x54:                                   # SIGN
            self.asked_sign += 1
            if self.share is None or a1 not in self.keys:
                r[4] = LOCKED
            elif self.req and self.req[3] == PENDING:
                r[4] = BUSY
            else:
                self.req = [a1, a2, bytes(data), PENDING, None, time.monotonic()]
                r[4] = PENDING
        elif cmd == 0x55:                                   # RESULT
            q = self.req
            if not q or q[1] != a2:
                r[1] = ERROR
            else:
                if q[3] == PENDING and self.tap and time.monotonic() - q[5] > self.tap_after:
                    if self.tap == "sign":
                        der = self.keys[q[0]].sign(q[2], ec.ECDSA(utils.Prehashed(hashes.SHA256())))
                        rr, ss = utils.decode_dss_signature(der)
                        q[3], q[4] = OK, rr.to_bytes(32, "big") + ss.to_bytes(32, "big")
                    else:
                        q[3] = DENIED
                r[1] = q[3]
                if q[3] == OK:
                    r[3] = 32
                    r[4:36] = q[4][32 * a1:32 * a1 + 32]
        elif cmd == 0x56:                                   # CANCEL
            if self.req and self.req[1] == a2 and self.req[3] == PENDING:
                self.req[3] = CANCELLED
        else:
            r[0] = REFUSED
        return bytes(r)


class FakeTransport:
    def __init__(self):
        self.plugged = {}           # path -> FakeBoard
        self.fds = {}

    def plug(self, path, board):
        board.plug()
        self.plugged[path] = board

    def unplug(self, path):
        self.plugged.pop(path, None)

    def candidates(self):
        return {p: b.serial for p, b in self.plugged.items()}

    def open(self, path):
        fd = len(self.fds) + 100
        self.fds[fd] = path
        return fd

    def close(self, fd):
        self.fds.pop(fd, None)

    def ask(self, fd, cmd, a1=0, a2=0, data=b""):
        b = self.plugged.get(self.fds.get(fd))
        if b is None:
            raise OSError(19, "No such device")
        return b.answer(cmd, a1, a2, data)


def run(*cmd, sock, inp=None):
    env = dict(os.environ, SSH_AUTH_SOCK=sock)
    return subprocess.run(cmd, env=env, input=inp, capture_output=True, timeout=60)


def wait(cond, secs=5.0):
    end = time.monotonic() + secs
    while not cond() and time.monotonic() < end:
        time.sleep(0.05)
    return cond()


def main():
    tmp = tempfile.mkdtemp(prefix="tapkey-agent-test-")
    shares, cache = os.path.join(tmp, "shares"), os.path.join(tmp, "cache", "keys.json")
    sock = os.path.join(tmp, "agent.sock")

    # the agent already running, with an ordinary key
    up = subprocess.run(["ssh-agent", "-a", os.path.join(tmp, "up.sock")], capture_output=True, text=True)
    up_pid = int(up.stdout.split("SSH_AGENT_PID=")[1].split(";")[0])
    upsock = os.path.join(tmp, "up.sock")
    subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "ordinary", "-f",
                    os.path.join(tmp, "ord")], check=True)
    run("ssh-add", os.path.join(tmp, "ord"), sock=upsock)

    t = FakeTransport()
    notes = []
    loop = Loop()
    boards = Boards(loop, t, share_dir=shares, cache=cache, notifier=lambda s, b: notes.append((s, b)))
    server = AgentServer(loop, sock, boards, upsock)
    boards.start()
    th = threading.Thread(target=loop.run, daemon=True)
    th.start()
    try:
        print("a new board: a share made for it, no keys yet")
        a = FakeBoard("2344C474639351A07729")
        t.plug("/dev/hidrawA", a)
        sh = os.path.join(shares, a.serial + ".share")
        check(wait(lambda: os.path.exists(sh)), "the share made")
        check(os.stat(sh).st_mode & 0o777 == 0o600 and os.path.getsize(sh) == 32, "32 bytes, mode 600")
        check(a.bound == open(sh, "rb").read(), "and given: the board is bound to it")
        lst = run("ssh-add", "-L", sock=sock).stdout.decode()
        check("ordinary" in lst and "tapkey" not in lst, "listed: the other agent's key only")

        print("a key made (on the page), the board plugged in again")
        a.keygen(0)
        t.unplug("/dev/hidrawA")
        time.sleep(1.5)
        t.plug("/dev/hidrawA", a)
        check(wait(lambda: any(p for _, _, p in boards.identities())), "unlocked with the same share")
        lines = run("ssh-add", "-L", sock=sock).stdout.decode().splitlines()
        check(len(lines) == 2 and lines[0].endswith("tapkey-7729-0") and lines[1].endswith("ordinary"),
              "listed: the TapKey key first, then the other's (%r)" % [l[-14:] for l in lines])
        pub = os.path.join(tmp, "tk.pub")
        with open(pub, "w") as f:
            f.write(lines[0] + "\n")
        check(lines[0].split()[1] == W.authorized_keys_line(a.pub64(0), "x").split()[1],
              "the board's public key")

        print("signing, tapped: ssh-keygen -Y sign, verified by ssh-keygen -Y verify")
        a.tap = "sign"
        data = os.path.join(tmp, "data")
        with open(data, "wb") as f:
            f.write(b"hello, tapkey\n")
        r = run("ssh-keygen", "-Y", "sign", "-f", pub, "-n", "file", data, sock=sock)
        check(r.returncode == 0 and os.path.exists(data + ".sig"), "signed (%s)" % r.stderr.decode().strip()[-80:])
        with open(os.path.join(tmp, "allowed"), "w") as f:
            f.write("me " + lines[0] + "\n")
        r = run("ssh-keygen", "-Y", "verify", "-f", os.path.join(tmp, "allowed"), "-I", "me", "-n", "file",
                "-s", data + ".sig", sock=sock, inp=open(data, "rb").read())
        check(r.returncode == 0, "and it verifies (%s)" % r.stdout.decode().strip())
        check(notes and "sign 0" in notes[-1][0] and "namespace file" in notes[-1][1]
              and "ssh-keygen" in notes[-1][1], "the notification said what: %r" % (notes[-1:],))

        print("refused on the board; not tapped in time")
        a.tap = "refuse"
        os.unlink(data + ".sig")
        r = run("ssh-keygen", "-Y", "sign", "-f", pub, "-n", "file", data, sock=sock)
        check(r.returncode != 0 and not os.path.exists(data + ".sig"), "{refuse}: no signature")
        a.tap = None
        boards_mod.SIGN_TIMEOUT = 2
        r = run("ssh-keygen", "-Y", "sign", "-f", pub, "-n", "file", data, sock=sock)
        boards_mod.SIGN_TIMEOUT = 40
        check(r.returncode != 0 and a.req[3] == CANCELLED, "no tap: given up on, and cancelled on the board")

        print("the other agent's key: passed through, no tap")
        n = a.asked_sign
        r = run("ssh-keygen", "-Y", "sign", "-f", os.path.join(tmp, "ord.pub"), "-n", "file", data, sock=sock)
        check(r.returncode == 0 and a.asked_sign == n, "signed by the other agent, the board not asked")

        print("unplugged: listed last, and refused at once")
        t.unplug("/dev/hidrawA")
        check(wait(lambda: not any(p for _, _, p in boards.identities())), "gone")
        lines = run("ssh-add", "-L", sock=sock).stdout.decode().splitlines()
        check(len(lines) == 2 and lines[0].endswith("ordinary") and lines[1].endswith("tapkey-7729-0"),
              "the other's key first now")
        t0 = time.monotonic()
        os.path.exists(data + ".sig") and os.unlink(data + ".sig")
        r = run("ssh-keygen", "-Y", "sign", "-f", pub, "-n", "file", data, sock=sock)
        check(r.returncode != 0 and time.monotonic() - t0 < 3, "no signature, no wait")

        print("a board with keys made under another computer's share")
        b = FakeBoard("AAAABBBBCCCCDDDDEEEE")
        b.bound = b.share = os.urandom(32)
        b.keygen(1)
        n = len(notes)
        t.plug("/dev/hidrawB", b)
        check(wait(lambda: len(notes) > n), "a notification")
        check(not os.path.exists(os.path.join(shares, b.serial + ".share")), "no share made for it")
        check("copy" in notes[-1][1] and b.serial in notes[-1][1], "saying to copy it: %r" % (notes[-1],))
        check(not any(s == b.serial for s, _, _ in boards.known), "its key not listed")

        print("a share file that is not the board's: refused, nothing listed")
        c = FakeBoard("1111222233334444555F")
        c.bound = os.urandom(32)
        c.share = c.bound
        c.keygen(0)
        with open(os.path.join(shares, c.serial + ".share"), "wb") as f:
            f.write(os.urandom(32))
        os.chmod(os.path.join(shares, c.serial + ".share"), 0o600)
        t.plug("/dev/hidrawC", c)
        time.sleep(1.5)
        check(c.serial not in [s for s, _, _ in boards.known], "not unlocked")

        print("a DigiMacro on the same USB ID: left alone")
        d = FakeBoard("99999999999999999999", kind=0, app=19)
        t.plug("/dev/hidrawD", d)
        time.sleep(1.5)
        check(d.bound is None and d.serial not in boards.boards, "never given a share")

        print("the agent restarted: the keys it knew, listed while the board is away")
        b2 = Boards(Loop(), FakeTransport(), share_dir=shares, cache=cache, notifier=lambda *x: None)
        check([(s, n) for s, n, _ in b2.known] == [(a.serial, 0)], "from its cache")
    finally:
        loop.stop()
        th.join(3)
        server.close()
        subprocess.run(["kill", str(up_pid)])
        shutil.rmtree(tmp, ignore_errors=True)
    print("PASS" if not fails else "FAIL (%d)" % fails)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())

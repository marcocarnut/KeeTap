"""The KeeTap boards behind the agent: found, unlocked with this computer's
share, and asked to sign -- one request at a time, as a board takes them.

The share. A board keeps its keys wrapped with 32 bytes it is given at
every plug-in and never stores: the share, in ~/.config/keetap/<serial>.share
(the garmin agent's place too, so either agent can serve a board). A board
with no keys takes the first share it is given and is bound to it; this
agent makes one for a board it has none for, as long as the board holds no
key yet. A board holding keys made under a share this computer does not
have stays locked: that share is on another computer, to be copied here.
Lose the file and the keys are lost with it.

Signing. The request goes to the board, a notification says what it would
approve (the board itself shows nothing), and the board waits for a tapped
code whose macro says {sign N}; RESULT is polled until it answers, the board
gives up (30 s), or this agent does.
"""
import collections
import hashlib
import json
import logging
import os
import subprocess
import time

from . import sshwire as W
from .hidraw import INFO, REFUSED, BOARD_KEETAP, serial_of

log = logging.getLogger("keetap")

SIGNER, SHARE, PUBKEY, KEYGEN, SIGN, RESULT, CANCEL = range(0x50, 0x57)
PENDING = 0x80
STATES = {0: "signed", 1: "refused on the board", 2: "error", 3: "busy", 4: "not tapped in time",
          5: "locked (no key, or no share)", 6: "cancelled"}
SLOTS = 2
SIGN_TIMEOUT = 40           # the board gives up after 30 s
UNLOCK_TIMEOUT = 10         # public keys are ready about a second after the share
POLL = 0.2
SCAN = 1.0                  # how often to look for boards come and gone
APP_SERIAL = 22             # the first app to say its serial in INFO


def config_dir():
    return os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config"), "keetap")


def cache_path():
    return os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"),
                        "keetap-agent", "keys.json")


def notify(summary, body):
    try:
        subprocess.Popen(["notify-send", "-a", "KeeTap", "-t", str(SIGN_TIMEOUT * 1000), summary, body],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError:
        pass


def verify(pub64, digest, sig64):
    """The board's signature checked before it is handed out (a slip in the
    protocol, not trust in the board): with `cryptography`, if it is there."""
    try:
        from cryptography.hazmat.primitives import hashes
        from cryptography.hazmat.primitives.asymmetric import ec, utils
    except ImportError:
        return True
    pub = ec.EllipticCurvePublicNumbers(int.from_bytes(pub64[:32], "big"), int.from_bytes(pub64[32:], "big"),
                                        ec.SECP256R1()).public_key()
    try:
        pub.verify(utils.encode_dss_signature(int.from_bytes(sig64[:32], "big"),
                                              int.from_bytes(sig64[32:], "big")),
                   digest, ec.ECDSA(utils.Prehashed(hashes.SHA256())))
        return True
    except Exception:
        return False


class Board:
    def __init__(self, serial, path, fd):
        self.serial, self.path, self.fd = serial, path, fd
        self.keys = {}              # slot -> 64-byte public key, once unlocked
        self.ready = False


class Request:
    def __init__(self, serial, slot, pub, data, what, reply):
        self.serial, self.slot, self.pub, self.data, self.what, self.reply = serial, slot, pub, data, what, reply
        self.rid = None
        self.deadline = None


class Boards:
    def __init__(self, loop, transport, share_dir=None, cache=None, notifier=notify):
        self.loop, self.t = loop, transport
        self.share_dir = share_dir or config_dir()
        self.cache = cache or cache_path()
        self.notify = notifier
        self.boards = {}            # serial -> Board, plugged in
        self.paths = {}             # hidraw path -> serial, or None: not a KeeTap
        self.known = []             # [(serial, slot, pub64)], kept across plug-ins and restarts
        self.queue = collections.deque()
        self.active = None
        self.load_cache()

    def start(self):
        self.scan()

    # ---- the keys, as the agent lists them ----
    def load_cache(self):
        try:
            with open(self.cache) as f:
                self.known = [(k["serial"], k["slot"], bytes.fromhex(k["pub"])) for k in json.load(f)]
        except (OSError, ValueError, KeyError, TypeError):
            self.known = []

    def save_cache(self):
        os.makedirs(os.path.dirname(self.cache), exist_ok=True)
        with open(self.cache, "w") as f:
            json.dump([{"serial": s, "slot": n, "pub": p.hex()} for s, n, p in self.known], f, indent=1)

    @staticmethod
    def name(serial, slot):
        return f"keetap-{serial[-4:]}-{slot}"

    def identities(self):
        """[(blob, comment, present)]"""
        return [(W.key_blob(p), self.name(s, n), self.present(s, n, p)) for s, n, p in self.known]

    def present(self, serial, slot, pub):
        b = self.boards.get(serial)
        return bool(b and b.ready and b.keys.get(slot) == pub)

    def find(self, blob):
        return next(((s, n, p) for s, n, p in self.known if W.key_blob(p) == blob), None)

    # ---- boards come and go ----
    def scan(self):
        try:
            found = self.t.candidates()
        except OSError:
            found = {}
        for path in [p for p in self.paths if p not in found]:
            serial = self.paths.pop(path)
            if serial and self.boards.get(serial) and self.boards[serial].path == path:
                self.drop(serial, "unplugged")
        for path, uniq in found.items():
            if path not in self.paths:
                self.paths[path] = self.add(path, uniq)
        self.loop.call_later(SCAN, self.scan)

    def add(self, path, uniq):
        try:
            fd = self.t.open(path)
        except OSError as e:
            log.warning("%s: %s (the udev rule gives the user at the seat access)", path, e.strerror)
            return None
        try:
            info = self.t.ask(fd, INFO)
        except OSError as e:
            log.warning("%s: %s", path, e)
            self.t.close(fd)
            return None
        if info[1:3] != b"DM" or info[20] != BOARD_KEETAP:
            self.t.close(fd)                            # a DigiMacro: not ours
            return None
        serial = serial_of(info) or uniq
        if not serial:
            log.warning("a KeeTap at %s with no serial: ignored", path)
            self.t.close(fd)
            return None
        if info[13] < 21:
            log.warning("KeeTap %s runs app %d, which has no signer", serial, info[13])
        if serial in self.boards:
            self.drop(serial, "replaced")
        b = self.boards[serial] = Board(serial, path, fd)
        log.info("KeeTap %s plugged in (%s, app %d)", serial, path, info[13])
        self.unlock(b)
        return serial

    def drop(self, serial, why):
        b = self.boards.pop(serial, None)
        if b is None:
            return
        log.info("KeeTap %s %s", serial, why)
        self.t.close(b.fd)
        if self.active and self.active.serial == serial:
            self.finish(None)

    def ask(self, b, *a, **k):
        try:
            return self.t.ask(b.fd, *a, **k)
        except OSError as e:
            log.error("KeeTap %s: %s", b.serial, e)
            self.drop(b.serial, "lost")
            return None

    # ---- the share ----
    def share_for(self, b):
        """This computer's share for the board, made if the board can still
        take a new one; None if not, having said why."""
        path = os.path.join(self.share_dir, f"{b.serial}.share")
        try:
            st = os.stat(path)
            with open(path, "rb") as f:
                share = f.read()
        except FileNotFoundError:
            r = self.ask(b, SIGNER)
            if r is None:
                return None
            if r[4]:
                log.error("KeeTap %s holds keys made under a share this computer does not have: "
                          "copy %s.share from the computer that has it into %s", b.serial, b.serial, self.share_dir)
                self.notify(f"KeeTap {b.serial[-4:]} is locked",
                            f"Its keys were made with another computer's share: copy {b.serial}.share "
                            f"into {self.share_dir}")
                return None
            share = os.urandom(32)
            os.makedirs(self.share_dir, mode=0o700, exist_ok=True)
            tmp = path + ".new"
            fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(fd, "wb") as f:
                f.write(share)
                f.flush()
                os.fsync(f.fileno())
            os.rename(tmp, path)
            log.info("KeeTap %s: a new share made, %s -- keep it safe: its keys need it", b.serial, path)
            return share
        except OSError as e:
            log.error("KeeTap %s: %s: %s", b.serial, path, e.strerror)
            return None
        if st.st_mode & 0o077:
            log.warning("KeeTap %s: %s can be read by others; chmod 600 it", b.serial, path)
        if len(share) != 32:
            log.error("KeeTap %s: %s is not 32 bytes", b.serial, path)
            return None
        return share

    def unlock(self, b):
        share = self.share_for(b)
        if share is None:
            return
        r = self.ask(b, SHARE, data=share)
        if r is None:
            return
        if r[0] == REFUSED:
            log.error("KeeTap %s refused this computer's share: it is bound to another one", b.serial)
            return
        end = time.monotonic() + UNLOCK_TIMEOUT

        def poll():
            if self.boards.get(b.serial) is not b:
                return
            r = self.ask(b, SIGNER)
            if r is None:
                return
            stored, ready = r[4], r[5]
            if ready != stored and time.monotonic() < end:
                self.loop.call_later(POLL, poll)
                return
            for slot in range(SLOTS):
                if ready & (1 << slot):
                    x, y = self.ask(b, PUBKEY, slot, 0), self.ask(b, PUBKEY, slot, 1)
                    if x is None or y is None:
                        return
                    if x[3] == 32 and y[3] == 32:
                        b.keys[slot] = x[4:36] + y[4:36]
            b.ready = True
            if not b.keys:
                log.warning("KeeTap %s has no keys yet: make one on the page (SSH keys)", b.serial)
            for slot, pub in sorted(b.keys.items()):
                log.info("KeeTap %s slot %d: %s", b.serial, slot, W.fingerprint(W.key_blob(pub)))
            mine = [(b.serial, n, p) for n, p in sorted(b.keys.items())]
            known = [k for k in self.known if k[0] != b.serial] + mine
            if known != self.known:
                self.known = known
                self.save_cache()
            self.pump()
        self.loop.call_later(POLL, poll)

    # ---- signing: one request at a time, as the board takes them ----
    def sign(self, blob, data, what, reply):
        k = self.find(blob)
        if k is None or not self.present(*k):
            log.info("a request for %s, which is not plugged in", k and self.name(k[0], k[1]))
            return reply(None)
        log.info("a request for %s: %s", self.name(k[0], k[1]), what)
        self.queue.append(Request(k[0], k[1], k[2], data, what, reply))
        self.pump()

    def pump(self):
        while self.active is None and self.queue:
            req = self.queue.popleft()
            b = self.boards.get(req.serial)
            if b is None or b.keys.get(req.slot) != req.pub:
                req.reply(None)
                continue
            req.rid = os.urandom(1)[0]
            r = self.ask(b, SIGN, req.slot, req.rid, hashlib.sha256(req.data).digest())
            if r is None or r[0] == REFUSED or r[4] != PENDING:
                log.info("KeeTap %s did not take the request: %s", req.serial,
                         "gone" if r is None else "refused" if r[0] == REFUSED else STATES.get(r[4], hex(r[4])))
                req.reply(None)
                continue
            self.active = req
            req.deadline = time.monotonic() + SIGN_TIMEOUT
            self.notify(f"KeeTap: tap {{sign {req.slot}}} to approve", req.what)
            self.loop.call_later(POLL, lambda req=req: self.poll(req))

    def poll(self, req):
        if self.active is not req:
            return
        b = self.boards.get(req.serial)
        if b is None:
            return self.finish(None)
        r = self.ask(b, RESULT, 0, req.rid)
        if r is None:
            return
        state = r[1]
        if state >= PENDING:
            if time.monotonic() < req.deadline:
                self.loop.call_later(POLL, lambda: self.poll(req))
                return
            log.info("KeeTap %s: no tap in time; cancelled", req.serial)
            self.ask(b, CANCEL, 0, req.rid)
            return self.finish(None)
        if state != 0 or r[3] != 32:
            log.info("KeeTap %s: %s", req.serial, STATES.get(state, hex(state)))
            return self.finish(None)
        s = self.ask(b, RESULT, 1, req.rid)
        if s is None:
            return
        sig = r[4:36] + s[4:36]
        if s[3] != 32 or not verify(req.pub, hashlib.sha256(req.data).digest(), sig):
            log.error("KeeTap %s gave a signature that does not verify: dropped", req.serial)
            return self.finish(None)
        log.info("KeeTap %s signed", req.serial)
        self.finish(W.signature_blob(sig))

    def finish(self, sig_blob):
        req, self.active = self.active, None
        if req:
            req.reply(sig_blob)
        self.loop.call_soon(self.pump)

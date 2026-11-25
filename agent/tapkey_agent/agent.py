"""OpenSSH's agent protocol, in front of the agent already running (gnome-
keyring's, ssh-agent), so a TapKey adds keys rather than replacing them.

- REQUEST_IDENTITIES: the TapKey keys plugged in, then the other agent's,
  then TapKey keys not plugged in (a server that takes an ordinary key does
  not stall on a board that is not there)
- SIGN_REQUEST for a TapKey key: the board, after a tap
- anything else (other keys, ssh-add, lock, extensions): to the other agent
  as it came. A tap never approves the other agent's keys.

Talking to the other agent never blocks: it may be waiting on a passphrase.
From the garmin agent's sshagent.py (../garmin), less the watch.
"""
import logging
import os
import socket
import struct

from . import sshwire as W

log = logging.getLogger("agent")

FAILURE, SUCCESS = 5, 6
REQUEST_IDENTITIES, IDENTITIES_ANSWER = 11, 12
SIGN_REQUEST, SIGN_RESPONSE = 13, 14
EXTENSION = 27
MAX_MSG = 256 * 1024
UPSTREAM_TIMEOUT = 120


class Upstream:
    def __init__(self, loop, path):
        self.loop, self.path = loop, path

    def request(self, payload, cb):
        """cb(the answer, or None)"""
        if not self.path:
            return cb(None)
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(self.path)
            s.sendall(struct.pack(">I", len(payload)) + payload)
            s.setblocking(False)
        except OSError as e:
            log.warning("the other agent (%s): %s", self.path, e)
            return cb(None)
        buf = bytearray()
        done = []

        def finish(resp):
            if done:
                return
            done.append(1)
            timer.cancel()
            self.loop.remove_reader(s)
            s.close()
            cb(resp)

        def readable(_):
            try:
                data = s.recv(65536)
            except BlockingIOError:
                return
            except OSError:
                data = b""
            if not data:
                return finish(None)
            buf.extend(data)
            if len(buf) >= 4:
                (n,) = struct.unpack(">I", buf[:4])
                if len(buf) >= 4 + n:
                    finish(bytes(buf[4:4 + n]))

        timer = self.loop.call_later(UPSTREAM_TIMEOUT, lambda: finish(None))
        self.loop.add_reader(s, readable)


def parse_identities(resp):
    if not resp or resp[0] != IDENTITIES_ANSWER:
        return []
    try:
        r = W.Reader(resp[1:])
        return [(r.string(), r.string().decode(errors="replace")) for _ in range(r.u32())]
    except ValueError:
        return []


def peer_info(conn):
    pid, uid, _gid = struct.unpack("3i", conn.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED,
                                                         struct.calcsize("3i")))
    try:
        with open(f"/proc/{pid}/cmdline", "rb") as f:
            argv = [a.decode(errors="replace") for a in f.read().split(b"\0") if a]
    except OSError:
        argv = []
    return uid, argv


class Client:
    def __init__(self, server, conn):
        self.server, self.conn = server, conn
        self.buf = b""
        self.busy = False           # one request at a time, as ssh asks them
        # set for good once ssh binds this connection as a forwarded agent: a
        # remote peer cannot clear it (OpenSSH binds before relaying anything)
        self.forwarded = False
        _uid, self.argv = peer_info(conn)
        conn.setblocking(False)
        server.loop.add_reader(conn, self.readable)

    def close(self):
        if self.conn is not None:
            self.server.loop.remove_reader(self.conn)
            self.conn.close()
            self.conn = None

    def send(self, payload):
        if self.conn is None:
            return
        try:
            self.conn.setblocking(True)
            self.conn.sendall(struct.pack(">I", len(payload)) + payload)
            self.conn.setblocking(False)
        except OSError:
            self.close()
        self.busy = False
        self.process()

    def fail(self):
        self.send(bytes([FAILURE]))

    def readable(self, _):
        try:
            data = self.conn.recv(65536)
        except BlockingIOError:
            return
        except OSError:
            data = b""
        if not data:
            return self.close()
        self.buf += data
        self.process()

    def process(self):
        while not self.busy and self.conn is not None and len(self.buf) >= 4:
            (n,) = struct.unpack(">I", self.buf[:4])
            if n > MAX_MSG:
                return self.close()
            if len(self.buf) < 4 + n:
                return
            msg, self.buf = self.buf[4:4 + n], self.buf[4 + n:]
            self.busy = True
            self.handle(msg)

    def what(self, data):
        """What a tap would approve, for the notification"""
        dest = "" if self.forwarded else W.ssh_destination(self.argv)
        cmd = os.path.basename(self.argv[0]) if self.argv else "a program"
        s = W.describe_sign_data(data) + (f" on {dest}" if dest else "") + f", asked by {cmd}"
        return s + (" through a FORWARDED agent" if self.forwarded else "")

    def handle(self, msg):
        if not msg:
            return self.fail()
        t = msg[0]
        boards, upstream = self.server.boards, self.server.upstream
        mine = boards.identities()
        blobs = {b for b, _, _ in mine}
        relay = lambda r: self.send(r or bytes([FAILURE]))

        if t == EXTENSION:
            try:
                r = W.Reader(msg[1:])
                if r.string() == b"session-bind@openssh.com":
                    r.string(), r.string(), r.string()
                    fwd = r.byte() != 0
                    if fwd and not self.forwarded:
                        log.info("a FORWARDED agent connection (%s)", " ".join(self.argv[:3]))
                    self.forwarded = self.forwarded or fwd
                    return self.send(bytes([SUCCESS]))
            except ValueError:
                return self.fail()

        if t == REQUEST_IDENTITIES:
            def got(resp):
                up = [(b, c) for b, c in parse_identities(resp) if b not in blobs]
                ids = ([(b, c) for b, c, p in mine if p] + up + [(b, c) for b, c, p in mine if not p])
                out = bytes([IDENTITIES_ANSWER]) + struct.pack(">I", len(ids))
                for blob, comment in ids:
                    out += W.ssh_string(blob) + W.ssh_string(comment.encode())
                self.send(out)
            return upstream.request(msg, got)

        if t == SIGN_REQUEST:
            try:
                r = W.Reader(msg[1:])
                blob, data, _flags = r.string(), r.string(), r.u32()
            except ValueError:
                return self.fail()
            if blob not in blobs:
                return upstream.request(msg, relay)

            def reply(sig_blob):
                if sig_blob is None:
                    self.fail()
                else:
                    self.send(bytes([SIGN_RESPONSE]) + W.ssh_string(sig_blob))
            return boards.sign(blob, data, self.what(data), reply)

        return upstream.request(msg, relay)


class AgentServer:
    def __init__(self, loop, path, boards, upstream_path=None):
        self.loop, self.path, self.boards = loop, path, boards
        if upstream_path and os.path.exists(path) and os.path.realpath(upstream_path) == os.path.realpath(path):
            upstream_path = None
        self.upstream = Upstream(loop, upstream_path)
        log.info("the other agent: %s", upstream_path or "none")
        if os.path.exists(path):
            os.unlink(path)
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        old = os.umask(0o177)
        try:
            self.sock.bind(path)
        finally:
            os.umask(old)
        self.sock.listen(8)
        loop.add_reader(self.sock, self.accept)
        log.info("listening on %s", path)

    def accept(self, _):
        conn, _ = self.sock.accept()
        uid, argv = peer_info(conn)
        if uid != os.getuid():
            log.warning("turned away a client of uid %d", uid)
            conn.close()
        else:
            Client(self, conn)

    def close(self):
        self.loop.remove_reader(self.sock)
        self.sock.close()
        try:
            os.unlink(self.path)
        except OSError:
            pass

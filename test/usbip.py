"""A minimal USB/IP host for tests: imports sim32u4's board and makes control
and interrupt transfers, as the kernel's vhci-hcd would -- no root needed.
After simavr-softusb's harness/usbip_client.py."""
import socket
import struct
import time

BUSID = b'sim32u4-1'


class Gone(Exception):
    """The board left the bus (a replug, a reset) or never came."""


class Board:
    def __init__(self, host='127.0.0.1', port=3240, timeout=20.0):
        self.seq = 0
        self.done = {}                  # seq -> (cmd, status, data)
        self._in = {}                   # seq -> an IN transfer
        end = time.time() + timeout
        while True:
            try:
                self.s = self._import(host, port)
                return
            except (OSError, Gone, EOFError):
                if time.time() > end:
                    raise Gone('no board to import')
                time.sleep(0.2)

    def _recv(self, n):
        b = b''
        while len(b) < n:
            c = self.s.recv(n - len(b))
            if not c:
                raise Gone('connection closed')
            b += c
        return b

    def _import(self, host, port):
        s = socket.create_connection((host, port), timeout=10)
        s.sendall(struct.pack('>HHI', 0x0111, 0x8003, 0) + BUSID.ljust(32, b'\0'))
        self.s = s
        h = self._recv(8)
        if struct.unpack('>I', h[4:8])[0] != 0:
            s.close()
            raise Gone('import refused')
        self._recv(312)
        return s

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass

    def submit(self, ep, dirin, setup=b'\0' * 8, data=b'', length=None, interval=0):
        self.seq += 1
        if length is None:
            length = len(data)
        h = struct.pack('>IIIII', 1, self.seq, 1 << 16 | 1, 1 if dirin else 0, ep)
        h += struct.pack('>IiiiI', 0, length, 0, 0, interval) + setup
        self._in[self.seq] = dirin
        self.s.sendall(h + (b'' if dirin else data))
        return self.seq

    def _one(self):
        h = self._recv(48)
        cmd, sq = struct.unpack('>II', h[:8])
        status, actual = struct.unpack('>ii', h[20:28])
        body = self._recv(actual) if cmd == 3 and actual > 0 and self._in.get(sq) else b''
        self.done[sq] = (cmd, status, body)

    def wait(self, sq, timeout=10.0):
        self.s.settimeout(timeout)
        try:
            while sq not in self.done:
                self._one()
        except socket.timeout:
            raise Gone('no answer to request %d' % sq)
        return self.done.pop(sq)

    def control(self, rtype, req, value, index, length, data=b'', timeout=10.0):
        setup = struct.pack('<BBHHH', rtype, req, value, index, length)
        dirin = bool(rtype & 0x80)
        sq = self.submit(0, dirin, setup, data, length)
        cmd, status, body = self.wait(sq, timeout)
        return status, body

    def interrupt_in(self, ep=1, length=8, interval=10):
        return self.submit(ep, True, length=length, interval=interval)

    def poll_done(self, sq, timeout):
        """The answer to a waiting request, or None after timeout."""
        try:
            return self.wait(sq, timeout)
        except Gone:
            return None

    # ---- as Linux enumerates a HID keyboard ----
    def enumerate(self):
        st, dev = self.control(0x80, 6, 0x0100, 0, 64)
        assert st == 0 and len(dev) == 18, ('device descriptor', st, dev)
        st, d = self.control(0x80, 6, 0x0200, 0, 9)
        total = d[2] | d[3] << 8
        st, cfg = self.control(0x80, 6, 0x0200, 0, total)
        assert st == 0 and len(cfg) == total, 'configuration'
        st, _ = self.control(0x00, 9, 1, 0, 0)
        assert st == 0, 'SET_CONFIGURATION'
        st, _ = self.control(0x21, 0x0A, 0, 0, 0)
        assert st == 0, 'SET_IDLE'
        st, rep = self.control(0x81, 6, 0x2200, 0, 255)
        assert st == 0, 'report descriptor'
        st, _ = self.control(0x21, 0x09, 0x0201, 0, 2, b'\x01\x00')
        assert st == 0, 'lock lights'
        return dev, cfg, rep

    def string(self, i):
        st, d = self.control(0x80, 6, 0x0300 | i, 0x0409, 255)
        return d[2::2].decode('ascii', 'replace') if st == 0 else None

"""KeeTap boards over Linux's hidraw: finding them and asking them.

The protocol is DigiMacro's feature report, as KeeTap's tools/kt.py speaks
it: one 36-byte report a request, [cmd][a1][a2][count][32 bytes], answered
by the next GET_REPORT. A board keeps one answer at a time, so an answer to
another program's request (the page, digimacro-host) is asked again.

Boards are found by scanning /sys/class/hidraw: the boards' USB IDs, the
vendor collection, and INFO saying KeeTap ([20] = 1) -- a DigiMacro shares
the ID. No udev bindings, so nothing to install for it.
"""
import errno
import fcntl
import glob
import os

# The boards' USB IDs: the shared V-USB keyboard one for now; the pid.codes
# one joins it when it comes (as the page's BOARD_IDS, table.js)
BOARD_IDS = [(0x16C0, 0x27DB)]
REPORT_ID = 2
REFUSED = 0xEE
INFO = 0x40
BOARD_KEETAP = 1


def _ioc(nr, size):
    return (3 << 30) | (size << 16) | (ord("H") << 8) | nr


def ask(fd, cmd, a1=0, a2=0, data=b""):
    out = bytes([REPORT_ID, cmd, a1, a2, len(data)]) + bytes(data).ljust(32, b"\0")
    for _ in range(3):
        fcntl.ioctl(fd, _ioc(0x06, len(out)), out)             # HIDIOCSFEATURE
        buf = bytearray([REPORT_ID]) + bytearray(36)
        fcntl.ioctl(fd, _ioc(0x07, len(buf)), buf)             # HIDIOCGFEATURE
        r = bytes(buf[1:]) if buf[0] == REPORT_ID else bytes(buf)
        if r[0] in (cmd, REFUSED):
            return r
    raise OSError(errno.EIO, "the answers keep being another program's")


def serial_of(info):
    """The chip's serial from INFO (app 22 on), as the USB descriptor spells it"""
    if info[13] < 22:
        return ""
    return "".join("%X%X" % (c & 15, c >> 4) for c in info[21:31])


class HidrawTransport:
    """What the agent needs of the boards; tests put a fake in its place."""

    def candidates(self):
        """{path: uevent HID_UNIQ} of the hidraw nodes that could be boards"""
        found = {}
        for d in glob.glob("/sys/class/hidraw/hidraw*"):
            try:
                with open(os.path.join(d, "device/uevent")) as f:
                    uevent = f.read()
                with open(os.path.join(d, "device/report_descriptor"), "rb") as f:
                    rdesc = f.read()
            except OSError:
                continue
            if not any("HID_ID=0003:%08X:%08X" % i in uevent for i in BOARD_IDS):
                continue
            if b"\x06\x00\xff" not in rdesc:            # not the vendor collection
                continue
            uniq = next((l[9:] for l in uevent.splitlines() if l.startswith("HID_UNIQ=")), "")
            found["/dev/" + os.path.basename(d)] = uniq
        return found

    def open(self, path):
        return os.open(path, os.O_RDWR | os.O_CLOEXEC)

    def close(self, fd):
        try:
            os.close(fd)
        except OSError:
            pass

    def ask(self, fd, cmd, a1=0, a2=0, data=b""):
        return ask(fd, cmd, a1, a2, data)

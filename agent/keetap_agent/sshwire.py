"""OpenSSH's encodings, as the agent needs them: ecdsa-sha2-nistp256 public
keys and signatures, the agent protocol's strings, and a short account of
what a request asks to sign, for the notification. From the garmin agent's
sshkeys.py (../garmin), which it was written for first."""
import base64
import hashlib
import struct

KEY_TYPE = b"ecdsa-sha2-nistp256"
CURVE = b"nistp256"


def ssh_string(b: bytes) -> bytes:
    return struct.pack(">I", len(b)) + b


def mpint(x: int) -> bytes:
    if x == 0:
        return ssh_string(b"")
    return ssh_string(x.to_bytes((x.bit_length() + 8) // 8, "big"))    # a spare bit: positive


def key_blob(pub64: bytes) -> bytes:
    return ssh_string(KEY_TYPE) + ssh_string(CURVE) + ssh_string(b"\x04" + pub64)


def signature_blob(sig64: bytes) -> bytes:
    r, s = int.from_bytes(sig64[:32], "big"), int.from_bytes(sig64[32:], "big")
    return ssh_string(KEY_TYPE) + ssh_string(mpint(r) + mpint(s))


def fingerprint(blob: bytes) -> str:
    return "SHA256:" + base64.b64encode(hashlib.sha256(blob).digest()).decode().rstrip("=")


def authorized_keys_line(pub64: bytes, comment: str) -> str:
    return f"{KEY_TYPE.decode()} {base64.b64encode(key_blob(pub64)).decode()} {comment}"


class Reader:
    def __init__(self, data: bytes):
        self.data, self.pos = data, 0

    def take(self, n: int) -> bytes:
        if self.pos + n > len(self.data):
            raise ValueError("truncated")
        b = self.data[self.pos:self.pos + n]
        self.pos += n
        return b

    def u32(self) -> int:
        return struct.unpack(">I", self.take(4))[0]

    def byte(self) -> int:
        return self.take(1)[0]

    def string(self) -> bytes:
        return self.take(self.u32())


def describe_sign_data(data: bytes) -> str:
    """What is being signed: a login (user, method) or an SSHSIG (namespace)."""
    try:
        r = Reader(data)
        if data.startswith(b"SSHSIG"):
            r.take(6)
            return f"a signature, namespace {r.string().decode(errors='replace')}"
        r.string()                      # the session id
        if r.byte() != 50:              # SSH_MSG_USERAUTH_REQUEST
            raise ValueError
        user = r.string().decode(errors="replace")
        r.string()                      # the service
        return f"login as {user}"
    except (ValueError, IndexError):
        return "something unrecognised"


SSH_OPTS_WITH_ARG = "BbcDEeFIiJLlmOoPpQRSWw"


def ssh_destination(argv) -> str:
    """The host an ssh command line goes to, as well as can be told ('' if not ssh)."""
    if not argv or argv[0].rsplit("/", 1)[-1] != "ssh":
        return ""
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--":
            i += 1
            break
        if a.startswith("-") and len(a) > 1:
            for j, ch in enumerate(a[1:], 1):
                if ch in SSH_OPTS_WITH_ARG:
                    if j == len(a) - 1:
                        i += 1          # its value is the next argument
                    break
            i += 1
            continue
        break
    if i >= len(argv):
        return ""
    dest = argv[i]
    if dest.startswith("ssh://"):
        dest = dest[6:]
    dest = dest.rsplit("@", 1)[-1]
    if dest.startswith("["):
        dest = dest[1:].split("]", 1)[0]
    elif dest.count(":") == 1:
        dest = dest.split(":", 1)[0]
    return dest

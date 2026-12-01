"""keetap-agent: an SSH agent for KeeTap boards.

  keetap-agent [-a SOCKET] [--upstream SOCKET|none] [-v]
        run it: the KeeTap keys of the boards plugged in, in front of the
        agent already running ($SSH_AUTH_SOCK when it starts), whose keys
        it passes through. Point SSH_AUTH_SOCK at SOCKET to use it.
  keetap-agent keys
        the public keys of the boards plugged in, as authorized_keys lines
        (giving them this computer's share, making one for a new board)

SOCKET is $XDG_RUNTIME_DIR/keetap-agent.sock unless given. A request for a
KeeTap key shows a notification saying what it would approve; tap the code
whose macro says {sign N} (N the key's slot) to sign, {refuse} not to.
"""
import argparse
import logging
import os
import signal
import sys
import time

from . import sshwire as W
from .agent import AgentServer
from .boards import Boards, UNLOCK_TIMEOUT
from .hidraw import HidrawTransport
from .loop import Loop


def default_socket():
    run = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
    return os.path.join(run, "keetap-agent.sock")


def keys(args):
    loop = Loop()
    boards = Boards(loop, HidrawTransport(), notifier=lambda *a: None)
    boards.start()
    end = time.monotonic() + UNLOCK_TIMEOUT + 2
    while time.monotonic() < end:
        loop.run_once(0.2)
        if boards.boards and all(b.ready for b in boards.boards.values()):
            break
    if not boards.boards:
        sys.exit("no KeeTap plugged in (or no access: see the udev rule)")
    for b in boards.boards.values():
        if not b.ready:
            print(f"# KeeTap {b.serial}: locked (see above)", file=sys.stderr)
        for slot, pub in sorted(b.keys.items()):
            print(W.authorized_keys_line(pub, boards.name(b.serial, slot)))


def run(args):
    path = args.socket or default_socket()
    upstream = None if args.upstream == "none" else (args.upstream or os.environ.get("SSH_AUTH_SOCK"))
    loop = Loop()
    boards = Boards(loop, HidrawTransport())
    server = AgentServer(loop, path, boards, upstream)
    boards.start()
    signal.signal(signal.SIGTERM, lambda *a: loop.stop())
    signal.signal(signal.SIGINT, lambda *a: loop.stop())
    print(f"SSH_AUTH_SOCK={path}; export SSH_AUTH_SOCK;", flush=True)
    try:
        loop.run()
    finally:
        server.close()


def main(argv=None):
    p = argparse.ArgumentParser(prog="keetap-agent", description=__doc__.split("\n\n")[0],
                                formatter_class=argparse.RawDescriptionHelpFormatter, epilog=None)
    p.add_argument("command", nargs="?", default="run", choices=["run", "keys"])
    p.add_argument("-a", "--socket", help="where to listen (default $XDG_RUNTIME_DIR/keetap-agent.sock)")
    p.add_argument("--upstream", help="the agent to pass other keys through to (default "
                                      "$SSH_AUTH_SOCK; 'none' for none)")
    p.add_argument("-v", "--verbose", action="store_true")
    args = p.parse_args(argv)
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(name)s: %(message)s", stream=sys.stderr)
    (keys if args.command == "keys" else run)(args)


if __name__ == "__main__":
    main()

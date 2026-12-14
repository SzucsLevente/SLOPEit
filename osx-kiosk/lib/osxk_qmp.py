"""A small QMP (QEMU Machine Protocol) client over a UNIX socket."""

import json
import socket
import time


class QMPError(Exception):
    pass


class QMP:
    def __init__(self, path, timeout=5.0):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(timeout)
        self.sock.connect(path)
        self.buf = b""
        greeting = self._recv()
        if "QMP" not in greeting:
            raise QMPError(f"unexpected greeting: {greeting}")
        self.cmd("qmp_capabilities")

    def _recv(self):
        while True:
            line, sep, rest = self.buf.partition(b"\n")
            if sep:
                self.buf = rest
                msg = json.loads(line)
                if "event" in msg:
                    continue
                return msg
            chunk = self.sock.recv(65536)
            if not chunk:
                raise QMPError("connection closed")
            self.buf += chunk

    def cmd(self, name, **args):
        req = {"execute": name}
        if args:
            req["arguments"] = args
        self.sock.sendall(json.dumps(req).encode() + b"\n")
        resp = self._recv()
        if "error" in resp:
            raise QMPError(f"{name}: {resp['error'].get('desc', resp['error'])}")
        return resp.get("return")

    def close(self):
        self.sock.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def alive(path):
    """True if a QEMU answers on the QMP socket."""
    try:
        with QMP(path, timeout=2.0):
            return True
    except (OSError, QMPError, ValueError):
        return False


def wait_gone(path, timeout):
    """Wait until QEMU has exited (the socket stops answering). True if it did."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not alive(path):
            return True
        time.sleep(1)
    return not alive(path)

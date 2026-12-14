"""Read the OSK0/OSK1 keys from the Apple SMC of the Mac this runs on.

QEMU's isa-applesmc device needs these 64 characters for Mac OS X to boot.
They are read from this machine's own SMC and never stored outside
/etc/osx-kiosk, so the project does not carry or distribute them.

Two methods, tried in order:
1. the Linux applesmc driver's sysfs key enumeration;
2. the SMC's I/O ports (0x300/0x304) through /dev/port, the same protocol the
   applesmc driver uses (drivers/hwmon/applesmc.c).
"""

import glob
import os
import time

SYSFS_GLOB = "/sys/devices/platform/applesmc.*"

DATA_PORT = 0x300
CMD_PORT = 0x304
READ_CMD = 0x10
ST_AWAITING_DATA = 0x01
ST_IB_CLOSED = 0x02
ST_BUSY = 0x04


class SMCError(Exception):
    pass


def _valid(key):
    return len(key) == 64 and all(32 <= b < 127 for b in key)


def read_sysfs():
    for dev in glob.glob(SYSFS_GLOB):
        try:
            with open(os.path.join(dev, "key_count"), encoding="ascii") as f:
                count = int(f.read().strip())
        except (OSError, ValueError):
            continue
        found = {}
        for i in range(count):
            try:
                with open(os.path.join(dev, "key_at_index"), "w", encoding="ascii") as f:
                    f.write(str(i))
                with open(os.path.join(dev, "key_at_index_name"), encoding="ascii") as f:
                    name = f.read().strip()
                if name in ("OSK0", "OSK1"):
                    with open(os.path.join(dev, "key_at_index_data"), "rb") as f:
                        found[name] = f.read()[:32]
            except OSError:
                continue
            if len(found) == 2:
                break
        key = found.get("OSK0", b"") + found.get("OSK1", b"")
        if _valid(key):
            return key.decode("ascii")
    return None


class _Ports:
    def __init__(self):
        self.fd = os.open("/dev/port", os.O_RDWR)

    def inb(self, port):
        return os.pread(self.fd, 1, port)[0]

    def outb(self, value, port):
        os.pwrite(self.fd, bytes([value]), port)

    def close(self):
        os.close(self.fd)


def _wait(ports, val, mask, tries=200):
    delay = 0.00001
    for _ in range(tries):
        if ports.inb(CMD_PORT) & mask == val:
            return
        time.sleep(delay)
        delay = min(delay * 2, 0.01)
    raise SMCError("SMC timeout")


def _send_byte(ports, value, port):
    _wait(ports, 0, ST_IB_CLOSED)
    _wait(ports, ST_BUSY, ST_BUSY)
    ports.outb(value, port)


def _send_command(ports, cmd):
    _wait(ports, 0, ST_IB_CLOSED)
    ports.outb(cmd, CMD_PORT)


def _read_key(ports, name, length):
    try:
        _wait(ports, 0, ST_BUSY, tries=20)
    except SMCError:
        _send_command(ports, READ_CMD)
        _wait(ports, 0, ST_BUSY)
    _send_command(ports, READ_CMD)
    for ch in name.encode("ascii"):
        _send_byte(ports, ch, DATA_PORT)
    _send_byte(ports, length, DATA_PORT)
    out = bytearray()
    for _ in range(length):
        _wait(ports, ST_AWAITING_DATA | ST_BUSY, ST_AWAITING_DATA | ST_BUSY)
        out.append(ports.inb(DATA_PORT))
    for _ in range(16):
        time.sleep(0.00001)
        if not ports.inb(CMD_PORT) & ST_AWAITING_DATA:
            break
        ports.inb(DATA_PORT)
    _wait(ports, 0, ST_BUSY)
    return bytes(out)


def read_ports():
    try:
        ports = _Ports()
    except OSError as exc:
        raise SMCError(f"/dev/port: {exc}") from exc
    try:
        key = _read_key(ports, "OSK0", 32) + _read_key(ports, "OSK1", 32)
    finally:
        ports.close()
    if not _valid(key):
        raise SMCError("the SMC returned no valid OSK key")
    return key.decode("ascii")


def read_osk():
    key = read_sysfs()
    if key:
        return key, "applesmc sysfs"
    return read_ports(), "/dev/port"

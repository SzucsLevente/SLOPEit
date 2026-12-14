"""Minimal GPT reader and writer for disk image files.

Only what osx-kiosk needs: write a protective MBR plus primary and backup GPT
around partitions whose data is placed separately, and read the partition
entries of an existing image. 512-byte logical sectors.
"""

import struct
import uuid
import zlib

SECTOR = 512
ENTRY_COUNT = 128
ENTRY_SIZE = 128
ENTRIES_SECTORS = ENTRY_COUNT * ENTRY_SIZE // SECTOR  # 32

TYPE_ESP = uuid.UUID("C12A7328-F81F-11D2-BA4B-00A0C93EC93B")
TYPE_HFSPLUS = uuid.UUID("48465300-0000-11AA-AA11-00306543ECAC")

_HEADER = struct.Struct("<8sIIIIQQQQ16sQIII")  # 92 bytes
_ENTRY = struct.Struct("<16s16sQQQ72s")         # 128 bytes


class Partition:
    def __init__(self, first_lba, last_lba, type_guid, name="", part_guid=None, attributes=0):
        self.first_lba = first_lba
        self.last_lba = last_lba
        self.type_guid = type_guid
        self.name = name
        self.part_guid = part_guid or uuid.uuid4()
        self.attributes = attributes

    @property
    def offset(self):
        return self.first_lba * SECTOR

    @property
    def size(self):
        return (self.last_lba - self.first_lba + 1) * SECTOR


def _entries_blob(partitions):
    blob = bytearray(ENTRY_COUNT * ENTRY_SIZE)
    for i, p in enumerate(partitions):
        name = p.name.encode("utf-16-le")[:72].ljust(72, b"\0")
        _ENTRY.pack_into(blob, i * ENTRY_SIZE, p.type_guid.bytes_le, p.part_guid.bytes_le,
                         p.first_lba, p.last_lba, p.attributes, name)
    return bytes(blob)


def _header(current, backup, first_usable, last_usable, disk_guid, entries_lba, entries_crc):
    fields = [b"EFI PART", 0x00010000, _HEADER.size, 0, 0, current, backup,
              first_usable, last_usable, disk_guid.bytes_le, entries_lba,
              ENTRY_COUNT, ENTRY_SIZE, entries_crc]
    raw = _HEADER.pack(*fields)
    fields[3] = zlib.crc32(raw) & 0xFFFFFFFF
    return _HEADER.pack(*fields).ljust(SECTOR, b"\0")


def first_usable_lba():
    return 2 + ENTRIES_SECTORS


def last_usable_lba(total_sectors):
    return total_sectors - 2 - ENTRIES_SECTORS


def write(path, total_sectors, partitions, disk_guid=None):
    """Write MBR + GPT structures into an existing file of total_sectors sectors."""
    if len(partitions) > ENTRY_COUNT:
        raise ValueError("too many partitions")
    lo, hi = first_usable_lba(), last_usable_lba(total_sectors)
    for p in partitions:
        if not lo <= p.first_lba <= p.last_lba <= hi:
            raise ValueError(f"partition {p.name!r} ({p.first_lba}-{p.last_lba}) outside {lo}-{hi}")
    disk_guid = disk_guid or uuid.uuid4()
    entries = _entries_blob(partitions)
    entries_crc = zlib.crc32(entries) & 0xFFFFFFFF
    backup_entries_lba = total_sectors - 1 - ENTRIES_SECTORS

    mbr = bytearray(SECTOR)
    size = min(total_sectors - 1, 0xFFFFFFFF)
    # status, CHS first, type 0xEE, CHS last, LBA first, sectors
    mbr[446:462] = struct.pack("<B3sB3sII", 0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff", 1, size)
    mbr[510:512] = b"\x55\xaa"

    primary = _header(1, total_sectors - 1, lo, hi, disk_guid, 2, entries_crc)
    backup = _header(total_sectors - 1, 1, lo, hi, disk_guid, backup_entries_lba, entries_crc)

    with open(path, "r+b") as f:
        f.seek(0)
        f.write(mbr)
        f.write(primary)
        f.write(entries)
        f.seek(backup_entries_lba * SECTOR)
        f.write(entries)
        f.write(backup)


def read(path):
    """Return the partitions of a GPT disk image, or None if it has no valid GPT."""
    with open(path, "rb") as f:
        f.seek(SECTOR)
        hdr = f.read(_HEADER.size)
        if len(hdr) < _HEADER.size or hdr[:8] != b"EFI PART":
            return None
        fields = list(_HEADER.unpack(hdr))
        crc = fields[3]
        fields[3] = 0
        if zlib.crc32(_HEADER.pack(*fields)) & 0xFFFFFFFF != crc:
            return None
        entries_lba, count, esize = fields[10], fields[11], fields[12]
        f.seek(entries_lba * SECTOR)
        blob = f.read(count * esize)
    parts = []
    for i in range(count):
        t, u, first, last, attrs, name = _ENTRY.unpack_from(blob, i * esize)
        if t == b"\0" * 16:
            continue
        parts.append(Partition(first, last, uuid.UUID(bytes_le=t),
                               name.decode("utf-16-le").rstrip("\0"),
                               uuid.UUID(bytes_le=u), attrs))
    return parts

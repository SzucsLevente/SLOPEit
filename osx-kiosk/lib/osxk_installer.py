"""Turn a Mac OS X install DVD image into a disk image OpenCore can boot.

Accepted input: a raw DVD image (.iso/.cdr, made with dd from the disc), a
DMG (converted with dmg2img first), an image with an Apple Partition Map or a
GPT, or a bare HFS+ volume. The HFS+ volume holding the installer is copied
into a new GPT disk image as a single "Apple HFS+" partition, which OVMF and
OpenCore can read regardless of the original disc's 2048-byte sectors.
"""

import os
import shutil
import struct
import subprocess
import tempfile

import osxk_gpt

HFS_SIGS = {b"H+": "HFS+", b"HX": "HFSX", b"BD": "HFS (wrapper)"}


class InstallerError(Exception):
    pass


class Volume:
    def __init__(self, offset, size, kind, source):
        self.offset, self.size, self.kind, self.source = offset, size, kind, source


def _sig_at(f, offset):
    f.seek(offset + 1024)
    return HFS_SIGS.get(f.read(2))


def _hfs_volume_size(f, offset):
    """Size of the HFS+ volume from its header (blockSize * totalBlocks)."""
    f.seek(offset + 1024)
    hdr = f.read(512)
    if hdr[:2] in (b"H+", b"HX"):
        block_size, total_blocks = struct.unpack(">II", hdr[40:48])
        return block_size * total_blocks
    return None


def _apm_volumes(f, file_size):
    f.seek(0)
    if f.read(2) != b"ER":
        return []
    found = []
    # Map entries can be at 512- or 2048-byte strides (CD images); their
    # start/size fields are in units we cannot know for sure, so try both
    # and keep the reading where an HFS signature is actually there.
    for stride in (512, 2048):
        for index in range(1, 64):
            f.seek(stride * index)
            entry = f.read(512)
            if entry[:2] != b"PM":
                if index > 1:
                    break
                continue
            map_entries, start, count = struct.unpack(">III", entry[4:16])
            ptype = entry[48:80].split(b"\0")[0].decode("ascii", "replace")
            if ptype not in ("Apple_HFS", "Apple_HFSX"):
                continue
            for unit in (512, 2048):
                off, size = start * unit, count * unit
                if off + 1026 > file_size:
                    continue
                kind = _sig_at(f, off)
                if kind:
                    found.append(Volume(off, min(size, file_size - off), kind, f"APM ({ptype})"))
                    break
        if found:
            return found
    return found


def find_volume(path):
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        candidates = []
        parts = osxk_gpt.read(path)
        if parts:
            for p in parts:
                kind = _sig_at(f, p.offset)
                if kind:
                    candidates.append(Volume(p.offset, p.size, kind, f"GPT ({p.name or p.type_guid})"))
        if not candidates:
            candidates = _apm_volumes(f, size)
        if not candidates:
            kind = _sig_at(f, 0)
            if kind:
                candidates = [Volume(0, size, kind, "bare volume")]
        if not candidates:
            raise InstallerError(f"{path}: no HFS+ volume found (not a Mac OS X install image?)")
        # The installer is the largest HFS volume on the disc.
        vol = max(candidates, key=lambda v: v.size)
        hfs_size = _hfs_volume_size(f, vol.offset)
        if hfs_size and hfs_size <= vol.size:
            vol.size = hfs_size
        return vol


def dmg_to_raw(src, dst):
    if shutil.which("dmg2img") is None:
        raise InstallerError("dmg2img is needed for .dmg files (apt install dmg2img)")
    res = subprocess.run(["dmg2img", "-i", src, "-o", dst], stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True)
    if res.returncode != 0:
        raise InstallerError(f"dmg2img failed:\n{res.stdout}")


def _copy_range(src_path, offset, size, dst_path, dst_offset, progress=None):
    chunk = 4 << 20
    zero = bytes(chunk)
    done = 0
    with open(src_path, "rb") as src, open(dst_path, "r+b") as dst:
        src.seek(offset)
        while done < size:
            data = src.read(min(chunk, size - done))
            if not data:
                raise InstallerError("input ended early")
            if data != zero[:len(data)]:          # keep the output sparse
                dst.seek(dst_offset + done)
                dst.write(data)
            done += len(data)
            if progress:
                progress(done, size)


def make_disk(vol_path, vol, out_path, name="Mac OS X Install DVD", progress=None):
    sectors = (vol.size + osxk_gpt.SECTOR - 1) // osxk_gpt.SECTOR
    first = 2048
    total = first + sectors + 2048 + 34
    tmp = out_path + ".tmp"
    with open(tmp, "wb") as f:
        f.truncate(total * osxk_gpt.SECTOR)
    part = osxk_gpt.Partition(first, first + sectors - 1, osxk_gpt.TYPE_HFSPLUS, name)
    osxk_gpt.write(tmp, total, [part])
    _copy_range(vol_path, vol.offset, vol.size, tmp, part.offset, progress)
    os.replace(tmp, out_path)


def prepare(src, out_path, progress=None, log=print):
    with tempfile.TemporaryDirectory(prefix="osxk-inst-", dir=os.path.dirname(os.path.abspath(out_path))) as tmp:
        path = src
        if src.lower().endswith(".dmg"):
            path = os.path.join(tmp, "converted.raw")
            log(f"DMG -> raw: {src}")
            dmg_to_raw(src, path)
        vol = find_volume(path)
        log(f"Found: {vol.kind} volume, {vol.size / 1e9:.2f} GB, from {vol.source}")
        if vol.kind.startswith("HFS (wrapper)"):
            log("Warning: an old HFS wrapper volume; OpenCore may not boot it.")
        make_disk(path, vol, out_path, progress=progress)
    return vol


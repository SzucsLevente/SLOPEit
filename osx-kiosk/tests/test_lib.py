#!/usr/bin/python3
"""Unit tests for the osx-kiosk Python library (no root, no KVM, no Mac needed).

  python3 osx-kiosk/tests/test_lib.py [-v]

With OSXK_TEST_OPENCORE=<extracted OpenCore release> it also builds an
OpenCore image and checks its config.plist.
"""

import os
import plistlib
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.realpath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "lib"))

import osxk_config  # noqa: E402
import osxk_gpt  # noqa: E402
import osxk_installer  # noqa: E402
import osxk_opencore  # noqa: E402


def fake_hfs(size, block=4096, sig=b"H+"):
    """Bytes that look like an HFS+ volume: signature and size in the header."""
    data = bytearray(size)
    data[1024:1026] = sig
    struct.pack_into(">II", data, 1024 + 40, block, size // block)
    data[size // 2] = 0x5A  # a non-zero byte in the middle to check the copy
    return bytes(data)


def apm_image(volume, stride, unit, vol_offset):
    """An Apple Partition Map image: DDM, map entry, Apple_HFS entry, volume."""
    img = bytearray(vol_offset + len(volume))
    img[0:2] = b"ER"
    struct.pack_into(">H", img, 2, stride)

    def entry(index, start, count, ptype):
        off = stride * index
        img[off:off + 2] = b"PM"
        struct.pack_into(">III", img, off + 4, 2, start, count)
        img[off + 48:off + 48 + len(ptype)] = ptype

    entry(1, 1, 63, b"Apple_partition_map")
    entry(2, vol_offset // unit, len(volume) // unit, b"Apple_HFS")
    img[vol_offset:] = volume
    return bytes(img)


class TempDir(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="osxk-test-")

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def path(self, name):
        return os.path.join(self.tmp, name)


class ConfigTest(TempDir):
    def test_defaults_without_file(self):
        cfg = osxk_config.load(self.path("missing.conf"))
        self.assertEqual(cfg["SMBIOS_MODEL"], "MacPro3,1")

    def test_load_and_update(self):
        p = self.path("c.conf")
        with open(p, "w") as f:
            f.write("# comment\nRESOLUTION=1440x900\nBOOT_ARGS=\"-v keepsyms=1\"  # verbose\nCUSTOM=x\n")
        cfg = osxk_config.load(p)
        self.assertEqual(cfg["RESOLUTION"], "1440x900")
        self.assertEqual(cfg["BOOT_ARGS"], "-v keepsyms=1")
        osxk_config.update(p, {"RESOLUTION": "1280x800", "NEWKEY": "a b"})
        with open(p) as f:
            text = f.read()
        self.assertIn("# comment", text)
        self.assertIn("CUSTOM=x", text)
        cfg = osxk_config.load(p)
        self.assertEqual(cfg["RESOLUTION"], "1280x800")
        self.assertEqual(cfg["NEWKEY"], "a b")

    def test_bad_line(self):
        p = self.path("bad.conf")
        with open(p, "w") as f:
            f.write("not a setting\n")
        with self.assertRaises(osxk_config.ConfigError):
            osxk_config.load(p)


class GPTTest(TempDir):
    def test_roundtrip(self):
        p = self.path("d.img")
        total = 8192
        with open(p, "wb") as f:
            f.truncate(total * 512)
        parts = [osxk_gpt.Partition(2048, 4095, osxk_gpt.TYPE_ESP, "EFI"),
                 osxk_gpt.Partition(4096, total - 34, osxk_gpt.TYPE_HFSPLUS, "Mac")]
        osxk_gpt.write(p, total, parts)
        back = osxk_gpt.read(p)
        self.assertEqual([(q.first_lba, q.last_lba, q.type_guid, q.name) for q in back],
                         [(q.first_lba, q.last_lba, q.type_guid, q.name) for q in parts])

    def test_out_of_range(self):
        p = self.path("d.img")
        with open(p, "wb") as f:
            f.truncate(4096 * 512)
        with self.assertRaises(ValueError):
            osxk_gpt.write(p, 4096, [osxk_gpt.Partition(10, 4095, osxk_gpt.TYPE_ESP)])

    @unittest.skipUnless(shutil.which("sfdisk"), "sfdisk not installed")
    def test_sfdisk_accepts(self):
        p = self.path("d.img")
        with open(p, "wb") as f:
            f.truncate(8192 * 512)
        osxk_gpt.write(p, 8192, [osxk_gpt.Partition(2048, 8158, osxk_gpt.TYPE_HFSPLUS, "Mac")])
        out = subprocess.run(["sfdisk", "--verify", p], capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stdout + out.stderr)


class InstallerTest(TempDir):
    VOL = 4 * 1024 * 1024

    def check(self, image_bytes, expect_offset, expect_source):
        src = self.path("in.iso")
        with open(src, "wb") as f:
            f.write(image_bytes)
        vol = osxk_installer.find_volume(src)
        self.assertEqual(vol.offset, expect_offset)
        self.assertEqual(vol.size, self.VOL)
        self.assertTrue(vol.source.startswith(expect_source), vol.source)
        out = self.path("out.img")
        osxk_installer.prepare(src, out, log=lambda *_: None)
        parts = osxk_gpt.read(out)
        self.assertEqual(len(parts), 1)
        self.assertEqual(parts[0].type_guid, osxk_gpt.TYPE_HFSPLUS)
        self.assertEqual(parts[0].size, self.VOL)
        with open(out, "rb") as f, open(src, "rb") as g:
            f.seek(parts[0].offset)
            g.seek(expect_offset)
            self.assertEqual(f.read(self.VOL), g.read(self.VOL))

    def test_apm_512(self):
        self.check(apm_image(fake_hfs(self.VOL), 512, 512, 32768), 32768, "APM")

    def test_apm_cd_2048(self):
        self.check(apm_image(fake_hfs(self.VOL), 2048, 2048, 2048 * 40), 2048 * 40, "APM")

    def test_apm_stride_512_unit_2048(self):
        self.check(apm_image(fake_hfs(self.VOL), 512, 2048, 2048 * 40), 2048 * 40, "APM")

    def test_bare_volume(self):
        self.check(fake_hfs(self.VOL), 0, "bare")

    def test_gpt_input(self):
        src = self.path("g.img")
        total = 2048 + self.VOL // 512 + 2048
        with open(src, "wb") as f:
            f.truncate(total * 512)
        osxk_gpt.write(src, total, [osxk_gpt.Partition(2048, 2048 + self.VOL // 512 - 1,
                                                       osxk_gpt.TYPE_HFSPLUS, "Install")])
        with open(src, "r+b") as f:
            f.seek(2048 * 512)
            f.write(fake_hfs(self.VOL))
        with open(src, "rb") as f:
            self.check(f.read(), 2048 * 512, "GPT")

    def test_not_a_mac_image(self):
        src = self.path("junk.iso")
        with open(src, "wb") as f:
            f.write(bytes(1 << 20))
        with self.assertRaises(osxk_installer.InstallerError):
            osxk_installer.find_volume(src)

    @unittest.skipUnless(shutil.which("mkfs.hfsplus"), "hfsprogs not installed")
    def test_real_hfsplus(self):
        vol = self.path("vol.hfs")
        with open(vol, "wb") as f:
            f.truncate(self.VOL * 8)
        subprocess.run(["mkfs.hfsplus", "-v", "Test", vol], check=True, capture_output=True)
        found = osxk_installer.find_volume(vol)
        self.assertEqual(found.kind, "HFS+")
        self.assertEqual(found.size, self.VOL * 8)


class OpenCoreConfigTest(unittest.TestCase):
    SAMPLE = {
        "#WARNING - 1": "x",
        "ACPI": {"Add": [{"Path": "SSDT.aml"}], "Delete": [], "Patch": [], "Quirks": {}},
        "Booter": {"MmioWhitelist": [], "Patch": [], "Quirks": {}},
        "DeviceProperties": {"Add": {"x": {}}, "Delete": {}},
        "Kernel": {"Add": [{"BundlePath": "Lilu.kext"}], "Block": [], "Emulate": {}, "Force": [],
                   "Patch": [], "Quirks": {}, "Scheme": {}},
        "Misc": {"BlessOverride": [], "Boot": {}, "Debug": {}, "Entries": [], "Security": {},
                 "Serial": {}, "Tools": [{"Path": "OpenShell.efi", "Enabled": False},
                                          {"Path": "ResetSystem.efi", "Enabled": False}]},
        "NVRAM": {"Add": {osxk_opencore.APPLE_NVRAM: {"prev-lang:kbd": b"ru", "boot-args": "-v"}},
                  "Delete": {osxk_opencore.APPLE_NVRAM: ["boot-args"]}},
        "PlatformInfo": {"Generic": {}},
        "UEFI": {"Drivers": [{"Path": "OpenRuntime.efi", "Enabled": True, "Arguments": "",
                              "Comment": "", "LoadEarly": False}], "Output": {}},
    }

    def opts(self, **kw):
        cfg = dict(osxk_config.DEFAULTS, SMBIOS_UUID="3b6e4f4e-6a1c-4f5e-9a51-0e4c9f1d2a11")
        cfg.update(kw)
        return osxk_opencore.opts_from_config(cfg)

    def test_config(self):
        c = osxk_opencore.make_config(self.SAMPLE, self.opts())
        self.assertNotIn("#WARNING - 1", c)
        self.assertEqual(c["ACPI"]["Add"], [])
        self.assertEqual(c["Kernel"]["Add"], [])
        self.assertTrue(c["Booter"]["Quirks"]["AllowRelocationBlock"])
        self.assertEqual(c["Misc"]["Security"]["SecureBootModel"], "Disabled")
        self.assertEqual(c["Misc"]["Security"]["ScanPolicy"], 0)
        self.assertEqual([d["Path"] for d in c["UEFI"]["Drivers"]], osxk_opencore.DRIVERS)
        self.assertEqual([t["Path"] for t in c["Misc"]["Tools"]], ["OpenShell.efi"])
        self.assertEqual(c["PlatformInfo"]["Generic"]["SystemProductName"], "MacPro3,1")
        self.assertEqual(c["PlatformInfo"]["Generic"]["ROM"], bytes.fromhex("525400123456"))
        nv = c["NVRAM"]["Add"][osxk_opencore.APPLE_NVRAM]
        self.assertNotIn("prev-lang:kbd", nv)
        self.assertEqual(nv["boot-args"], "")
        self.assertEqual(c["UEFI"]["Output"]["Resolution"], "1280x800")
        plistlib.dumps(c)  # serialisable

    def test_install_mode(self):
        cfg = dict(osxk_config.DEFAULTS, PICKER="hide")
        o = osxk_opencore.opts_from_config(cfg, install_mode=True)
        self.assertEqual(o["boot_args"], "-v")
        self.assertTrue(o["show_picker"])
        self.assertEqual(o["timeout"], 0)
        o = osxk_opencore.opts_from_config(cfg)
        self.assertFalse(o["show_picker"])


@unittest.skipUnless(os.environ.get("OSXK_TEST_OPENCORE"), "OSXK_TEST_OPENCORE not set")
class OpenCoreImageTest(TempDir):
    def test_build(self):
        oc = os.environ["OSXK_TEST_OPENCORE"]
        cfg = dict(osxk_config.DEFAULTS)
        opts = osxk_opencore.opts_from_config(cfg)
        out = self.path("oc.img")
        self.assertTrue(osxk_opencore.ensure_image(oc, opts, out))
        self.assertFalse(osxk_opencore.ensure_image(oc, opts, out))
        opts["boot_args"] = "-v"
        self.assertTrue(osxk_opencore.ensure_image(oc, opts, out))
        parts = osxk_gpt.read(out)
        self.assertEqual(parts[0].type_guid, osxk_gpt.TYPE_ESP)
        env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
        img = f"{out}@@{parts[0].offset}"
        listing = subprocess.run(["mdir", "-/", "-b", "-i", img, "::/EFI"], env=env,
                                 capture_output=True, text=True, check=True).stdout
        for f in ["BOOT/BOOTx64.efi", "BOOT/.contentVisibility", "OC/OpenCore.efi",
                  "OC/config.plist", "OC/Drivers/OpenHfsPlus.efi", "OC/Tools/OpenShell.efi"]:
            self.assertIn("::/EFI/" + f, listing)
        plist = subprocess.run(["mtype", "-i", img, "::/EFI/OC/config.plist"], env=env,
                               capture_output=True, check=True).stdout
        c = plistlib.loads(plist)
        self.assertEqual(c["NVRAM"]["Add"][osxk_opencore.APPLE_NVRAM]["boot-args"], "-v")


if __name__ == "__main__":
    unittest.main()

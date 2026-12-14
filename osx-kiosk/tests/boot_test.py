#!/usr/bin/python3
"""Boot the OpenCore image in QEMU and take screenshots (no Mac, no KVM needed).

  python3 tests/boot_test.py /path/to/extracted/OpenCore-1.0.8-RELEASE [outdir]

Builds a test installer disk (an Apple Partition Map image with a real HFS+
volume, made with mkfs.hfsplus from hfsprogs), prepares it with
osxk-prepare-installer, starts osxk-start in install mode under TCG and
screenshots: the OpenCore picker, the auxiliary entries, and the UEFI shell's
filesystem map (FS1 there = OpenHfsPlus read the installer disk).
"""

import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.realpath(__file__))
ROOT = os.path.join(HERE, "..")
sys.path.insert(0, os.path.join(ROOT, "lib"))
sys.path.insert(0, HERE)

import osxk_qmp  # noqa: E402
import test_lib  # noqa: E402

KEYMAP = {" ": "spc", "-": "minus", ".": "dot", "\n": "ret"}


def keys(q, *names):
    q.cmd("send-key", keys=[{"type": "qcode", "data": n} for n in names])
    time.sleep(0.4)


def type_text(q, text):
    for ch in text:
        if ch == ":":
            keys(q, "shift", "semicolon")
        else:
            keys(q, KEYMAP.get(ch, ch))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    oc_dir = os.path.abspath(sys.argv[1])
    out = os.path.abspath(sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "out"))
    os.makedirs(out, exist_ok=True)
    if not shutil.which("mkfs.hfsplus"):
        print("mkfs.hfsplus is needed (apt install hfsprogs)")
        return 2
    accel = "kvm" if os.access("/dev/kvm", os.W_OK) else "tcg"
    wait = 15 if accel == "kvm" else 50

    with tempfile.TemporaryDirectory(prefix="osxk-boot-") as tmp:
        vol = os.path.join(tmp, "vol.hfs")
        with open(vol, "wb") as f:
            f.truncate(300 << 20)
        subprocess.run(["mkfs.hfsplus", "-v", "Mac OS X Install DVD", vol], check=True,
                       stdout=subprocess.DEVNULL)
        with open(vol, "rb") as f, open(os.path.join(tmp, "dvd.iso"), "wb") as g:
            g.write(test_lib.apm_image(f.read(), 2048, 2048, 2048 * 64))
        os.unlink(vol)
        for d in ("state", "run"):
            os.makedirs(os.path.join(tmp, d))
        osk = os.path.join(tmp, "osk")
        with open(osk, "w") as f:
            f.write("0" * 64 + "\n")
        conf = os.path.join(tmp, "test.conf")
        with open(conf, "w") as f:
            f.write(f"STATE_DIR={tmp}/state\nRUN_DIR={tmp}/run\nDISK_IMAGE={tmp}/sys.qcow2\n"
                    f"INSTALL_IMAGE={tmp}/installer.img\nOSK_FILE={osk}\nOPENCORE_DIR={oc_dir}\n"
                    "CPU_MODEL=Penryn,vendor=GenuineIntel\nMEMORY_MB=1024\n")
        env = dict(os.environ, OSXK_CONFIG=conf)
        subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", f"{tmp}/sys.qcow2", "8G"], check=True)
        subprocess.run([os.path.join(ROOT, "bin", "osxk-prepare-installer"), f"{tmp}/dvd.iso"],
                       env=env, check=True)

        vm = subprocess.Popen([os.path.join(ROOT, "bin", "osxk-start"), "--install",
                               "--accel", accel, "--display", "none"], env=env)
        sock = os.path.join(tmp, "run", "qmp.sock")
        try:
            for _ in range(60):
                if os.path.exists(sock):
                    break
                time.sleep(1)
            time.sleep(wait)
            with osxk_qmp.QMP(sock) as q:
                q.cmd("screendump", filename=f"{out}/1-picker.png", format="png")
                keys(q, "spc")
                time.sleep(3)
                q.cmd("screendump", filename=f"{out}/2-auxiliary.png", format="png")
                keys(q, "ret")                      # 1. UEFI Shell
                time.sleep(wait / 2)
                type_text(q, "map\n")
                time.sleep(5)
                q.cmd("screendump", filename=f"{out}/3-shell-map.png", format="png")
                type_text(q, "vol fs1:\n")
                time.sleep(5)
                q.cmd("screendump", filename=f"{out}/4-installer-volume.png", format="png")
                q.cmd("quit")
        finally:
            try:
                vm.wait(timeout=20)
            except subprocess.TimeoutExpired:
                vm.kill()
    print(f"Screenshots in {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

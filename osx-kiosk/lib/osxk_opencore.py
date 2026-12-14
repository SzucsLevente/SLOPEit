"""Build the OpenCore boot disk image the Mac OS X virtual machine starts from.

The config.plist is derived from OpenCore's own Docs/Sample.plist with every
hardware-specific entry removed and the settings for Mac OS X 10.5/10.6 under
QEMU + OVMF applied. The image is a small GPT disk holding one FAT32 EFI
system partition, made with mkfs.fat and mtools (no root, no loop devices).
"""

import copy
import hashlib
import json
import os
import plistlib
import shutil
import subprocess
import tempfile
import uuid

import osxk_gpt

DRIVERS = ["OpenRuntime.efi", "OpenHfsPlus.efi", "OpenPartitionDxe.efi", "ResetNvramEntry.efi"]
TOOLS = ["OpenShell.efi"]
APPLE_NVRAM = "7C436110-AB2A-4BBB-A880-FE41995C9F82"

ESP_MIB = 64
DISK_MIB = ESP_MIB + 2


class BuildError(Exception):
    pass


def _driver_entry(template, path):
    entry = copy.deepcopy(template)
    entry.update({"Path": path, "Enabled": True, "Arguments": "", "Comment": "osx-kiosk",
                  "LoadEarly": False})
    return entry


def make_config(sample, opts):
    """Return a config.plist dict for the given options.

    opts keys: boot_args, resolution, product, serial, mlb, uuid, rom (6 bytes),
    kernel_arch, show_picker (bool), timeout (int).
    """
    cfg = copy.deepcopy(sample)
    for key in [k for k in cfg if k.startswith("#")]:
        del cfg[key]

    # No ACPI tables, kexts, patches or device properties: QEMU's virtual
    # hardware needs none, and isa-applesmc replaces VirtualSMC.
    cfg["ACPI"]["Add"] = []
    cfg["ACPI"]["Delete"] = []
    cfg["ACPI"]["Patch"] = []
    cfg["Booter"]["MmioWhitelist"] = []
    cfg["Booter"]["Patch"] = []
    cfg["DeviceProperties"]["Add"] = {}
    cfg["DeviceProperties"]["Delete"] = {}
    for key in ("Add", "Block", "Force", "Patch"):
        cfg["Kernel"][key] = []

    # Mac OS X 10.7 and older cannot slide the kernel (no KASLR); OVMF keeps
    # data in low memory, so a relocation block is needed (Configuration.pdf,
    # Booter > Quirks > AllowRelocationBlock).
    quirks = cfg["Booter"]["Quirks"]
    quirks["AllowRelocationBlock"] = True
    quirks["AvoidRuntimeDefrag"] = True
    quirks["ProvideCustomSlide"] = True

    cfg["Kernel"]["Scheme"]["KernelArch"] = opts["kernel_arch"]
    cfg["Kernel"]["Scheme"]["KernelCache"] = "Auto"
    cfg["Kernel"]["Scheme"]["FuzzyMatch"] = True

    boot = cfg["Misc"]["Boot"]
    boot["PickerMode"] = "Builtin"
    boot["ShowPicker"] = bool(opts["show_picker"])
    boot["Timeout"] = int(opts["timeout"])
    boot["PollAppleHotKeys"] = True
    boot["HideAuxiliary"] = True
    boot["TakeoffDelay"] = 0

    sec = cfg["Misc"]["Security"]
    sec["SecureBootModel"] = "Disabled"   # Apple Secure Boot needs 10.13+
    sec["Vault"] = "Optional"
    sec["ScanPolicy"] = 0                 # scan every disk and filesystem
    sec["DmgLoading"] = "Any"
    sec["AllowSetDefault"] = True         # Ctrl+Enter in the picker sets the default
    sec["BlacklistAppleUpdate"] = True

    cfg["Misc"]["Entries"] = []
    cfg["Misc"]["BlessOverride"] = []
    shell = [t for t in cfg["Misc"]["Tools"] if t.get("Path") == "OpenShell.efi"]
    for t in shell:
        t["Enabled"] = True
        t["Auxiliary"] = True
    cfg["Misc"]["Tools"] = shell

    nvram = cfg["NVRAM"]["Add"][APPLE_NVRAM]
    for key in [k for k in nvram if "prev-lang:kbd" in k]:
        del nvram[key]                    # let the installer ask for the language
    nvram["boot-args"] = opts["boot_args"]
    if "boot-args" not in cfg["NVRAM"]["Delete"].setdefault(APPLE_NVRAM, []):
        cfg["NVRAM"]["Delete"][APPLE_NVRAM].append("boot-args")
    cfg["NVRAM"]["WriteFlash"] = True

    pi = cfg["PlatformInfo"]
    pi["Automatic"] = True
    pi["UpdateSMBIOSMode"] = "Create"
    gen = pi["Generic"]
    gen["SystemProductName"] = opts["product"]
    if opts.get("serial"):
        gen["SystemSerialNumber"] = opts["serial"]
    if opts.get("mlb"):
        gen["MLB"] = opts["mlb"]
    if opts.get("uuid"):
        gen["SystemUUID"] = str(uuid.UUID(opts["uuid"])).upper()
    if opts.get("rom"):
        gen["ROM"] = bytes(opts["rom"])

    template = next(d for d in cfg["UEFI"]["Drivers"] if d.get("Path") == "OpenRuntime.efi")
    cfg["UEFI"]["Drivers"] = [_driver_entry(template, d) for d in DRIVERS]
    out = cfg["UEFI"]["Output"]
    out["Resolution"] = opts["resolution"]
    out["ProvideConsoleGop"] = True
    cfg["UEFI"]["ConnectDrivers"] = True
    return cfg


def _run(cmd, **kw):
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
    res = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **kw)
    if res.returncode != 0:
        raise BuildError(f"{' '.join(cmd)} failed:\n{res.stdout}")
    return res.stdout


def _esp_tree(oc_dir, config, root):
    efi = os.path.join(oc_dir, "X64", "EFI")
    if not os.path.isfile(os.path.join(efi, "OC", "OpenCore.efi")):
        raise BuildError(f"OpenCore not found in {oc_dir} (expected X64/EFI/OC/OpenCore.efi)")
    os.makedirs(os.path.join(root, "EFI", "BOOT"))
    for sub in ("ACPI", "Drivers", "Kexts", "Tools"):
        os.makedirs(os.path.join(root, "EFI", "OC", sub))
    shutil.copy2(os.path.join(efi, "BOOT", "BOOTx64.efi"), os.path.join(root, "EFI", "BOOT", "BOOTx64.efi"))
    # Keep OpenCore's own disk out of its boot picker.
    with open(os.path.join(root, "EFI", "BOOT", ".contentVisibility"), "w", encoding="ascii") as f:
        f.write("Disabled")
    shutil.copy2(os.path.join(efi, "OC", "OpenCore.efi"), os.path.join(root, "EFI", "OC", "OpenCore.efi"))
    for d in DRIVERS:
        shutil.copy2(os.path.join(efi, "OC", "Drivers", d), os.path.join(root, "EFI", "OC", "Drivers", d))
    for t in TOOLS:
        shutil.copy2(os.path.join(efi, "OC", "Tools", t), os.path.join(root, "EFI", "OC", "Tools", t))
    with open(os.path.join(root, "EFI", "OC", "config.plist"), "wb") as f:
        plistlib.dump(config, f, sort_keys=True)


def build_image(oc_dir, opts, out_path):
    """Write the OpenCore disk image to out_path (atomically)."""
    with open(os.path.join(oc_dir, "Docs", "Sample.plist"), "rb") as f:
        sample = plistlib.load(f)
    config = make_config(sample, opts)

    with tempfile.TemporaryDirectory(prefix="osxk-oc-") as tmp:
        root = os.path.join(tmp, "esp")
        _esp_tree(oc_dir, config, root)

        esp = os.path.join(tmp, "esp.fat")
        _run(["mkfs.fat", "-F", "32", "-n", "OPENCORE", "-i", "0C0C0C0C", "-C", esp, str(ESP_MIB * 1024)])
        _run(["mcopy", "-s", "-Q", "-i", esp, os.path.join(root, "EFI"), "::/"])

        disk = os.path.join(tmp, "disk.img")
        total = DISK_MIB * 1024 * 1024 // osxk_gpt.SECTOR
        with open(disk, "wb") as f:
            f.truncate(total * osxk_gpt.SECTOR)
        first = 2048
        part = osxk_gpt.Partition(first, first + ESP_MIB * 2048 - 1, osxk_gpt.TYPE_ESP, "OpenCore",
                                  uuid.UUID("0c0c0c0c-0000-4000-8000-00000000e5f1"))
        osxk_gpt.write(disk, total, [part], uuid.UUID("0c0c0c0c-0000-4000-8000-000000000d15"))
        with open(esp, "rb") as src, open(disk, "r+b") as dst:
            dst.seek(part.offset)
            shutil.copyfileobj(src, dst, 1 << 20)

        tmp_out = out_path + ".tmp"
        shutil.move(disk, tmp_out)
        os.replace(tmp_out, out_path)
    return config


def _oc_version(oc_dir):
    try:
        with open(os.path.join(oc_dir, "VERSION"), encoding="utf-8") as f:
            return f.read().strip()
    except OSError:
        st = os.stat(os.path.join(oc_dir, "X64", "EFI", "OC", "OpenCore.efi"))
        return f"{st.st_size}-{int(st.st_mtime)}"


def ensure_image(oc_dir, opts, out_path):
    """Build the image only when the options or OpenCore itself changed."""
    stamp_data = json.dumps({"opts": {k: (list(v) if isinstance(v, (bytes, bytearray)) else v)
                                      for k, v in sorted(opts.items())},
                             "oc": _oc_version(oc_dir), "format": 2}, sort_keys=True)
    digest = hashlib.sha256(stamp_data.encode()).hexdigest()
    stamp = out_path + ".stamp"
    try:
        with open(stamp, encoding="utf-8") as f:
            if f.read().strip() == digest and os.path.exists(out_path):
                return False
    except OSError:
        pass
    build_image(oc_dir, opts, out_path)
    with open(stamp, "w", encoding="utf-8") as f:
        f.write(digest + "\n")
    return True


def opts_from_config(cfg, install_mode=False):
    mac = cfg["MAC_ADDRESS"]
    rom = bytes(int(x, 16) for x in mac.split(":")) if mac else None
    boot_args = cfg["BOOT_ARGS"]
    if install_mode and "-v" not in boot_args.split():
        boot_args = (boot_args + " -v").strip()
    show = install_mode or cfg["PICKER"].lower() != "hide"
    return {
        "boot_args": boot_args,
        "resolution": cfg["RESOLUTION"],
        "product": cfg["SMBIOS_MODEL"],
        "serial": cfg["SMBIOS_SERIAL"],
        "mlb": cfg["SMBIOS_MLB"],
        "uuid": cfg["SMBIOS_UUID"],
        "rom": rom,
        "kernel_arch": cfg["KERNEL_ARCH"],
        "show_picker": show,
        "timeout": 0 if install_mode else int(cfg["PICKER_TIMEOUT"]),
    }

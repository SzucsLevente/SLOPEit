"""Reading and updating /etc/osx-kiosk/osx-kiosk.conf.

The file is a list of KEY=value lines in shell syntax (values may be quoted),
so it can be read from Python and from a shell alike. Unknown keys are kept.
"""

import os
import shlex

DEFAULT_PATH = "/etc/osx-kiosk/osx-kiosk.conf"

DEFAULTS = {
    # Virtual machine
    "MEMORY_MB": "auto",
    "CPUS": "2",
    "CPU_MODEL": "Penryn,vendor=GenuineIntel,+invtsc,vmware-cpuid-freq=on",
    "MACHINE": "q35",
    "RESOLUTION": "1280x800",
    "DISK_IMAGE": "/var/lib/osx-kiosk/macosx.qcow2",
    "DISK_SIZE": "64G",
    "INSTALL_IMAGE": "/var/lib/osx-kiosk/installer.img",
    "MAC_ADDRESS": "52:54:00:12:34:56",
    "NETWORK": "user",
    "AUDIO": "none",
    "MOUSE": "tablet",
    "EXTRA_QEMU_ARGS": "",
    # OpenCore / SMBIOS
    "SMBIOS_MODEL": "MacPro3,1",
    "SMBIOS_SERIAL": "",
    "SMBIOS_MLB": "",
    "SMBIOS_UUID": "",
    "KERNEL_ARCH": "Auto",
    "BOOT_ARGS": "",
    "PICKER": "show",
    "PICKER_TIMEOUT": "5",
    # Host behaviour
    "LOW_BATTERY_PERCENT": "5",
    "SHUTDOWN_TIMEOUT": "60",
    "STOP_CONFIRM_KEY": "ret",
    "POWEROFF_HOST_ON_EXIT": "yes",
    # Paths
    "STATE_DIR": "/var/lib/osx-kiosk",
    "RUN_DIR": "/run/osx-kiosk",
    "OPENCORE_DIR": "/usr/local/lib/osx-kiosk/opencore",
    "OSK_FILE": "/etc/osx-kiosk/osk",
    "OVMF_CODE": "/usr/share/OVMF/OVMF_CODE_4M.fd",
    "OVMF_VARS_TEMPLATE": "/usr/share/OVMF/OVMF_VARS_4M.fd",
}


class ConfigError(Exception):
    pass


def _parse_line(line, path, lineno):
    stripped = line.strip()
    if not stripped or stripped.startswith("#"):
        return None
    if "=" not in stripped:
        raise ConfigError(f"{path}:{lineno}: expected KEY=value, got {stripped!r}")
    key, _, raw = stripped.partition("=")
    key = key.strip()
    if not key.replace("_", "").isalnum() or not key[0].isalpha():
        raise ConfigError(f"{path}:{lineno}: invalid key {key!r}")
    try:
        parts = shlex.split(raw, comments=True)
    except ValueError as exc:
        raise ConfigError(f"{path}:{lineno}: {exc}") from exc
    return key, " ".join(parts)


def load(path=None):
    """Return the configuration: DEFAULTS overlaid with the file (if it exists)."""
    path = path or os.environ.get("OSXK_CONFIG", DEFAULT_PATH)
    cfg = dict(DEFAULTS)
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            for lineno, line in enumerate(f, 1):
                parsed = _parse_line(line, path, lineno)
                if parsed:
                    cfg[parsed[0]] = parsed[1]
    return cfg


def update(path, values):
    """Set KEY=value pairs in the file, keeping comments and other lines."""
    lines = []
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            lines = f.read().splitlines()
    pending = dict(values)
    out = []
    for line in lines:
        stripped = line.strip()
        key = stripped.partition("=")[0].strip() if "=" in stripped and not stripped.startswith("#") else None
        if key in pending:
            out.append(f"{key}={shlex.quote(str(pending.pop(key)))}")
        else:
            out.append(line)
    for key, value in pending.items():
        out.append(f"{key}={shlex.quote(str(value))}")
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")
    os.chmod(tmp, os.stat(path).st_mode & 0o777 if os.path.exists(path) else 0o644)
    os.replace(tmp, path)


def kernel_cmdline():
    try:
        with open("/proc/cmdline", encoding="utf-8") as f:
            return f.read().split()
    except OSError:
        return []


def is_yes(value):
    return str(value).strip().lower() in ("1", "yes", "true", "on")

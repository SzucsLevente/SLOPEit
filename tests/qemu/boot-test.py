#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Boot a STRATA ISO in QEMU without GPU acceleration and check that it reaches
a login prompt, then collect boot-time and memory figures from inside the guest.

The real boot path is exercised: firmware (SeaBIOS or OVMF) -> GRUB from the
ISO -> kernel -> live-boot -> systemd -> getty. The test drives GRUB and the
login over the emulated serial port; the display is a plain `-vga std` frame
buffer, so nothing is GPU-accelerated.

Examples:
  tests/qemu/boot-test.py build/out/strata-0.2-amd64-standard.iso --mem 1024
  tests/qemu/boot-test.py ISO --mem 2048 --firmware uefi
  tests/qemu/boot-test.py ISO --cpu n270 --arch i386        # 32-bit netbook CPU

Exit status 0 = booted to a working shell; the report is written to --report.
"""
import argparse
import json
import os
import re
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ANSI = re.compile(rb"\x1b\[[0-9;?]*[A-Za-z]|\x1b[()][A-Z0-9]|\x1b[=>78DEHM]|\r")

OVMF_CANDIDATES = [
    ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"),
    ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
    ("/usr/share/qemu/OVMF.fd", None),
]

# Commands run in the guest; each result lands in the report under its key.
PROBES = [
    ("os_release", "cat /etc/os-release"),
    ("kernel", "uname -r"),
    ("systemd_analyze", "systemd-analyze time"),
    ("critical_chain", "systemd-analyze critical-chain --no-pager multi-user.target | head -n 25"),
    ("blame", "systemd-analyze blame --no-pager | head -n 15"),
    ("failed_units", "systemctl --failed --no-legend --plain"),
    ("needs_update_units", "systemctl show -p ActiveState --value ldconfig.service systemd-hwdb-update.service systemd-journal-catalog-update.service | tr '\\n' ' '"),
    ("meminfo", "cat /proc/meminfo"),
    ("free", "free -m"),
    ("zone_watermarks", "awk '/^Node/ {z=$4} /^ +(min|low|high) / {w[z\" \"$1]=$2} END {for (k in w) print k, w[k]*4 \" kB\"}' /proc/zoneinfo | sort"),
    # Restores the original value: later probes must measure the real system.
    ("available_by_watermark_scale", "orig=$(cat /proc/sys/vm/watermark_scale_factor); for f in 10 125; do "
                                     "sudo /usr/sbin/sysctl -q vm.watermark_scale_factor=$f; sleep 2; "
                                     "echo \"wsf=$f $(grep MemAvailable /proc/meminfo)\"; done; "
                                     "sudo /usr/sbin/sysctl -q vm.watermark_scale_factor=$orig; echo restored=$orig"),
    ("vm_reserve", "/usr/sbin/sysctl vm.min_free_kbytes vm.watermark_scale_factor vm.lowmem_reserve_ratio; "
                   "awk '/^Node/ {z=$4} /managed|protection|^ +(min|low|high) / {print z, $0}' /proc/zoneinfo | head -n 30"),
    ("ram_filesystems", "df -k -t tmpfs -t ramfs -t devtmpfs --output=target,used | sort -k2 -n -r"),
    ("swap", "sudo /usr/sbin/swapon --show --bytes; cat /sys/block/zram0/comp_algorithm 2>/dev/null"),
    ("processes_rss_kb", "ps -eo rss=,comm= --sort=-rss | head -n 25"),
    ("services_running", "systemctl list-units --type=service --state=running --no-legend --plain | awk '{print $1}'"),
    ("timers", "systemctl list-timers --all --no-legend --plain | awk '{print $(NF-1), $NF}'"),
    ("dbus", "systemctl show -p Id -p ActiveState dbus.service; busctl --system --no-pager status 2>/dev/null | grep -E '^(Comm|Exe)=' | head -n 2"),
    ("schedulers", "for d in /sys/block/*/queue/scheduler; do echo \"$d: $(cat $d)\"; done"),
    ("sysctl", "/usr/sbin/sysctl vm.swappiness vm.page-cluster vm.vfs_cache_pressure vm.dirty_writeback_centisecs kernel.nmi_watchdog"),
    ("journald", "systemd-analyze cat-config systemd/journald.conf | grep -E '^(Storage|RuntimeMaxUse)'; sudo journalctl --disk-usage"),
    ("hw_env", "cat /run/strata/hw.env"),
    ("boot_complete", "ls -l --time-style=+%s /run/strata/boot-complete"),
    ("network", "connmanctl technologies 2>/dev/null | grep -E '^/|Powered|Connected'; connmanctl services 2>/dev/null; ip -br addr"),
    ("tmp_mount", "findmnt -n -o FSTYPE,OPTIONS /tmp"),
    ("cmdline", "cat /proc/cmdline"),
    ("disk_usage", "df -h / /run/live/medium 2>/dev/null"),
]


class Guest:
    def __init__(self, cmd, log_path, verbose):
        self.log = open(log_path, "wb")
        self.verbose = verbose
        self.buf = b""
        self.t0 = time.monotonic()
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, bufsize=0)

    def elapsed(self):
        return time.monotonic() - self.t0

    def _pump(self, timeout):
        r, _, _ = select.select([self.proc.stdout], [], [], timeout)
        if not r:
            return False
        data = os.read(self.proc.stdout.fileno(), 65536)
        if not data:
            raise RuntimeError("QEMU exited (see the serial log)")
        self.log.write(data)
        self.log.flush()
        if self.verbose:
            sys.stdout.buffer.write(data)
            sys.stdout.flush()
        self.buf += ANSI.sub(b"", data)
        return True

    def expect(self, patterns, timeout):
        """Wait until one of the regex patterns appears; return (index, match)."""
        regs = [re.compile(p.encode() if isinstance(p, str) else p) for p in patterns]
        deadline = time.monotonic() + timeout
        while True:
            for i, rx in enumerate(regs):
                m = rx.search(self.buf)
                if m:
                    self.buf = self.buf[m.end():]
                    return i, m
            left = deadline - time.monotonic()
            if left <= 0:
                tail = self.buf[-600:].decode(errors="replace")
                raise TimeoutError(f"timed out waiting for {patterns!r}; last output:\n{tail}")
            self._pump(min(left, 1.0))

    def send(self, text, delay=0.0):
        for ch in text.encode():
            self.proc.stdin.write(bytes([ch]))
            self.proc.stdin.flush()
            if delay:
                time.sleep(delay)

    def run(self, command, timeout):
        """Run a shell command and return its output, delimited by markers.
        The markers are split in the typed command so the echo never matches."""
        tag = f"{int(time.monotonic() * 1000) % 1000000:06d}"
        self.send(f"printf '%s\\n' '__S''TART_{tag}__'; {command} 2>&1; printf '%s\\n' '__E''ND_{tag}__'\n")
        self.expect([f"__START_{tag}__\n"], timeout)
        _, m = self.expect([f"(?s)(.*?)__END_{tag}__\n"], timeout)
        return m.group(1).decode(errors="replace").rstrip("\n")

    def close(self, timeout=60):
        try:
            self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        self.log.close()


DESKTOP_PROBES = [
    ("desktop_socket", "for i in $(seq 240); do [ -S /run/user/1000/wayland-0 ] && break; sleep 1; done; "
                       "ls -l /run/user/1000/wayland-0 && echo after ${i}s"),
    ("desktop_spawn", "export XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0; "
                      "strata-ctl spawn terminal; sleep 15; strata-ctl state"),
    ("desktop_log", "sudo journalctl -b -t strata-wm --no-pager -o cat | "
                    "grep -E 'renderer|visual tier|output |key bindings|Xwayland|error' | head -n 12"),
    ("desktop_meminfo", "cat /proc/meminfo"),
    ("desktop_processes", "ps -eo rss=,comm= --sort=-rss | head -n 15"),
    ("desktop_gpu", "cat /proc/fb 2>/dev/null; ls /sys/class/drm; sudo grep -E 'drm|bochs|simpledrm|efifb' /proc/iomem | head -n 6; "
                    "dmesg 2>/dev/null | grep -iE 'simpledrm|efifb|bochs' | head -n 6"),
    ("desktop_shell", "systemctl is-active greetd; pgrep -x strata-shell >/dev/null && echo strata-shell running; "
                      "export XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus; "
                      "busctl --user -- call org.freedesktop.Notifications /org/freedesktop/Notifications "
                      "org.freedesktop.Notifications Notify susssasa{sv}i STRATA 0 '' 'Live system' "
                      "'Booted in QEMU without GPU acceleration' 0 0 -1 2>&1; "
                      "strata-ctl lens; sleep 3"),
    ("desktop_bench", "XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 strata-bench --seconds 60 "
                      "--out /tmp/bench >/dev/null 2>&1; cat /tmp/bench/strata-bench-*.txt 2>/dev/null || echo 'strata-bench not run'"),
    ("desktop_rss", "for p in strata-wm strata-shell foot; do pid=$(pgrep -x $p | head -n 1); [ -n \"$pid\" ] && "
                    "echo \"$p rss=$(awk '/^VmRSS/{print $2}' /proc/$pid/status)kB "
                    "anon=$(sudo awk '/^Pss_Anon/{print $2}' /proc/$pid/smaps_rollup)kB\"; done"),
]


def ppm_to_png(ppm_path, png_path):
    """Convert QEMU's binary PPM screendump to PNG with the standard library."""
    import struct
    import zlib
    with open(ppm_path, "rb") as f:
        data = f.read()
    parts = data.split(maxsplit=4)
    if parts[0] != b"P6":
        raise ValueError("not a binary PPM")
    w, h, pixels = int(parts[1]), int(parts[2]), parts[4]
    raw = b"".join(b"\x00" + pixels[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(kind, body):
        c = struct.pack(">I", len(body)) + kind + body
        return c + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(png_path, "wb") as f:
        f.write(png)


def monitor(tmp, command):
    """Send one HMP command to the QEMU monitor socket."""
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(os.path.join(tmp, "monitor.sock"))
    s.settimeout(10)
    time.sleep(0.3)
    try:
        s.recv(4096)
    except socket.timeout:
        pass
    s.sendall((command + "\n").encode())
    time.sleep(2)
    s.close()


def qemu_command(args, tmp):
    binary = "qemu-system-i386" if args.arch == "i386" else "qemu-system-x86_64"
    if not shutil.which(binary):
        sys.exit(f"{binary} not found (install qemu-system-x86)")
    kvm = os.access("/dev/kvm", os.R_OK | os.W_OK) and not args.no_kvm
    cmd = [binary,
           "-machine", "pc",          # i440FX: matches 2008-era chipsets better than q35
           # STRATA_QEMU_TCG_THREAD=single: run-all.sh retries with it when the
           # emulator itself crashed (seen once with multi-threaded TCG).
           "-accel", "kvm" if kvm else f"tcg,thread={os.environ.get('STRATA_QEMU_TCG_THREAD', 'multi')}",
           "-cpu", args.cpu,
           "-smp", str(args.smp),
           "-m", str(args.mem),
           "-drive", f"file={args.iso},media=cdrom,readonly=on,if=ide,index=0",
           "-boot", "d",
           "-vga", "std",             # plain frame buffer: no 3D, no virgl
           "-display", "none",
           "-serial", "stdio",
           "-monitor", f"unix:{os.path.join(tmp, 'monitor.sock')},server=on,wait=off",
           "-nic", "user,model=e1000",
           "-no-reboot"]
    if args.disk:
        disk = os.path.join(tmp, "disk.qcow2")
        subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", disk, args.disk], check=True)
        cmd += ["-drive", f"file={disk},if=ide,index=1"]
    if args.firmware == "uefi":
        for code, vars_ in OVMF_CANDIDATES:
            if os.path.exists(code):
                break
        else:
            sys.exit("OVMF not found (install the ovmf package)")
        if vars_:
            vars_copy = os.path.join(tmp, "OVMF_VARS.fd")
            shutil.copy(vars_, vars_copy)
            cmd += ["-drive", f"if=pflash,format=raw,readonly=on,file={code}",
                    "-drive", f"if=pflash,format=raw,file={vars_copy}"]
        else:
            cmd += ["-bios", code]
    return cmd, kvm


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("iso")
    ap.add_argument("--mem", type=int, default=1024, help="guest RAM in MiB (default 1024)")
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--cpu", default=None, help="QEMU CPU model (default core2duo; n270 for --arch i386)")
    ap.add_argument("--arch", choices=["amd64", "i386"], default="amd64")
    ap.add_argument("--firmware", choices=["bios", "uefi"], default="bios")
    ap.add_argument("--disk", default=None, help="also attach an empty disk of this size, e.g. 20G")
    ap.add_argument("--timeout", type=int, default=1200, help="seconds allowed to reach the login prompt")
    ap.add_argument("--user", default="strata")
    ap.add_argument("--password", default="live")
    ap.add_argument("--report", default="tests/out", help="directory for the log and JSON report")
    ap.add_argument("--no-kvm", action="store_true", help="force software emulation even if KVM exists")
    ap.add_argument("--desktop", action="store_true",
                    help="also check the desktop session (greetd autologin on tty1) and take a screenshot")
    ap.add_argument("-v", "--verbose", action="store_true", help="echo the serial console")
    args = ap.parse_args()
    args.cpu = args.cpu or ("n270" if args.arch == "i386" else "core2duo")

    os.makedirs(args.report, exist_ok=True)
    name = f"boot-{os.path.basename(args.iso).removesuffix('.iso')}-{args.firmware}-{args.mem}m"
    log_path = os.path.join(args.report, name + ".serial.log")
    report = {"iso": os.path.abspath(args.iso), "mem_mib": args.mem, "cpu": args.cpu,
              "firmware": args.firmware, "ok": False}

    with tempfile.TemporaryDirectory() as tmp:
        cmd, kvm = qemu_command(args, tmp)
        report["accel"] = "kvm" if kvm else "tcg (software emulation: wall-clock times are 5-20x slower than real hardware)"
        report["qemu"] = " ".join(cmd)
        print(f"booting {args.iso}: {args.mem} MiB, cpu {args.cpu}, {args.firmware}, accel {'kvm' if kvm else 'tcg'}")
        g = Guest(cmd, log_path, args.verbose)
        try:
            g.expect([r"Live, serial console"], timeout=180)
            report["t_grub_menu_s"] = round(g.elapsed(), 1)
            print(f"  GRUB menu after {report['t_grub_menu_s']} s, choosing the serial-console entry")
            time.sleep(0.5)
            g.send("s")
            g.expect([r"login: $", r"login:\s*$"], timeout=args.timeout)
            report["t_login_prompt_s"] = round(g.elapsed(), 1)
            print(f"  login prompt after {report['t_login_prompt_s']} s")
            g.send(args.user + "\n")
            g.expect([r"Password:"], timeout=60)
            g.send(args.password + "\n")
            g.expect([r"\$ $"], timeout=120)
            g.send("export PS1='$ ' TERM=dumb SYSTEMD_COLORS=0 SYSTEMD_PAGER=cat; stty cols 200\n")
            g.expect([r"\$ $"], timeout=30)
            # Let deferred start-up settle before measuring memory.
            g.run("systemctl is-system-running --wait >/dev/null 2>&1; sleep 20", timeout=600)
            results = {}
            for key, command in PROBES:
                results[key] = g.run(command, timeout=120)
            report["probes"] = results
            mem = dict(re.findall(r"^(\w+):\s+(\d+) kB", results["meminfo"], re.M))
            if "MemTotal" in mem and "MemAvailable" in mem:
                report["used_mib"] = round((int(mem["MemTotal"]) - int(mem["MemAvailable"])) / 1024, 1)
            report["failed_units"] = [l.split()[0] for l in results["failed_units"].splitlines() if l.strip()]
            if args.desktop:
                for key, command in DESKTOP_PROBES:
                    results[key] = g.run(command, timeout=600)
                ppm = os.path.join(tmp, "screen.ppm")
                shot = os.path.abspath(os.path.join(args.report, name + ".desktop.png"))
                monitor(tmp, f"screendump {ppm}")  # PNG output is not built into every QEMU
                if os.path.exists(ppm):
                    ppm_to_png(ppm, shot)
                report["desktop_screenshot"] = shot if os.path.exists(shot) else None
                report["desktop_ok"] = ("wayland-0" in results["desktop_socket"] and "foot" in results["desktop_spawn"]
                                        and "strata-shell running" in results["desktop_shell"])
                dm = dict(re.findall(r"^(\w+):\s+(\d+) kB", results["desktop_meminfo"], re.M))
                if "MemTotal" in dm and "MemAvailable" in dm:
                    report["desktop_used_mib"] = round((int(dm["MemTotal"]) - int(dm["MemAvailable"])) / 1024, 1)
                print(f"  desktop: {'running' if report['desktop_ok'] else 'NOT running'}, "
                      f"memory in use with compositor + shell + terminal: {report.get('desktop_used_mib')} MiB")
                print(f"  {results['desktop_rss']}")
                print("  " + results["desktop_bench"].replace("\n", "\n  "))
            report["ok"] = True
            print(f"  memory in use (MemTotal - MemAvailable): {report.get('used_mib')} MiB")
            print(f"  systemd-analyze: {results['systemd_analyze'].splitlines()[0] if results['systemd_analyze'] else '?'}")
            print(f"  failed units: {', '.join(report['failed_units']) or 'none'}")
            g.send("sudo systemctl poweroff\n")
        except (TimeoutError, RuntimeError) as e:
            report["error"] = str(e)
            print(f"FAILED: {e}", file=sys.stderr)
            g.proc.kill()
        finally:
            g.close()

    out = os.path.join(args.report, name + ".json")
    with open(out, "w") as f:
        json.dump(report, f, indent=2)
    print(f"report: {out}\nserial log: {log_path}")
    if args.desktop and not report.get("desktop_ok"):
        return 1
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())

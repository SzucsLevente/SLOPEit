#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Install a STRATA ISO onto an empty virtual disk, then boot the disk alone.

Phase 1 boots the live ISO (serial-console entry), logs in as the live user
and runs strata-install-backend with an answers file, the way the installer
window does. Phase 2 starts QEMU again without the ISO, unlocks the disk if
it is encrypted, logs in as the new user and checks the installed system:
boot loader, mounts, removed live parts, the login screen, failed units,
memory, and a screenshot of the login screen.

Examples:
  tests/qemu/install-test.py build/out/strata-0.5-amd64-standard.iso
  tests/qemu/install-test.py ISO --firmware uefi --encrypt
  tests/qemu/install-test.py ISO --mode free                   # a disk with an old partition kept
  tests/qemu/install-test.py ISO --hdd --bench   # boot from a throttled "2008 hard disk", run strata-bench

--hdd limits the installed system's disk to 60 MB/s and 90 operations per
second, about what a 5400 rpm laptop drive of 2008 delivers (QEMU throttling;
the CPU is still emulated, so the result is an upper bound). --bench logs the
user in automatically and runs strata-bench in the desktop session.
"""
import argparse
import importlib.util
import json
import os
import re
import sys
import tempfile
import time

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("boot_test", os.path.join(here, "boot-test.py"))
bt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bt)

USER, PASSWORD, PASSPHRASE = "alex", "Correct-Horse-7", "strata disk passphrase"

INSTALLED_PROBES = [
    ("cmdline", "cat /proc/cmdline"),
    ("root", "findmnt -n -o SOURCE,FSTYPE,OPTIONS /; findmnt -n -o SOURCE,TARGET /boot /boot/efi 2>/dev/null"),
    ("lsblk", "lsblk -o NAME,SIZE,TYPE,FSTYPE,MOUNTPOINT"),
    ("partition_table", "sudo sfdisk -d /dev/sda | grep -E '^label|^/dev'"),
    ("fstab", "grep -v '^#' /etc/fstab; cat /etc/crypttab 2>/dev/null"),
    ("identity", "cat /etc/hostname; id; cat /etc/timezone; grep -A2 keyboard /etc/strata/strata.conf"),
    ("live_parts_gone", "dpkg -l live-boot live-config strata-install 2>/dev/null | grep -c '^ii'; "
                        "sudo ls /etc/polkit-1/rules.d/ /usr/share/polkit-1/rules.d/ /usr/share/strata/install-pool 2>&1"),
    ("grub_package", "dpkg -l 'grub-pc' 'grub-efi-amd64' 'grub-efi-ia32' 2>/dev/null | awk '/^ii/ {print $2, $3}'"),
    ("efi", "sudo ls -R /boot/efi/EFI 2>/dev/null | head -n 12; sudo efibootmgr 2>/dev/null | grep -E 'BootCurrent|STRATA'"),
    ("greetd", "systemctl is-enabled greetd; systemctl is-active greetd; grep -c initial_session /etc/greetd/strata.toml"),
    ("root_locked", "sudo passwd -S root"),
    ("failed_units", "systemctl --failed --no-legend --plain"),
    ("systemd_analyze", "systemd-analyze time"),
    ("meminfo", "grep -E '^(MemTotal|MemAvailable)' /proc/meminfo"),
    ("processes", "ps -eo rss=,comm= --sort=-rss | head -n 12"),
    ("initramfs", "ls -l /boot/initrd.img-*; lsinitramfs /boot/initrd.img-$(uname -r) | grep -c '\\.ko'"),
]


def strip_cdrom(cmd):
    """The same QEMU command without the ISO, booting from the hard disk."""
    out, skip = [], False
    for i, a in enumerate(cmd):
        if skip:
            skip = False
            continue
        if a == "-drive" and "media=cdrom" in cmd[i + 1]:
            skip = True
            continue
        out.append(a)
    return ["c" if a == "d" and out[i - 1] == "-boot" else a for i, a in enumerate(out)]


def login(g, user, password, timeout):
    g.expect([r"login: $", r"login:\s*$"], timeout=timeout)
    g.send(user + "\n")
    g.expect([r"Password:"], timeout=60)
    g.send(password + "\n")
    g.expect([r"\$ $"], timeout=180)
    g.send("export PS1='$ ' TERM=dumb SYSTEMD_COLORS=0 SYSTEMD_PAGER=cat; stty cols 200\n")
    g.expect([r"\$ $"], timeout=30)


def sendkeys(tmp, text):
    """Type TEXT on the guest's virtual keyboard (QEMU monitor sendkey)."""
    names = {" ": "spc", "\n": "ret", "-": "minus", ".": "dot", "/": "slash"}
    for ch in text:
        key = names.get(ch, ch.lower())
        bt.monitor(tmp, f"sendkey shift-{key}" if ch.isupper() else f"sendkey {key}")


def agent_test(g, tmp, args, name, report):
    """A pkexec request from the desktop session: the agent's card appears,
    the password is typed on the keyboard, the change happens."""
    env = "export XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0"
    g.run("for i in $(seq 120); do [ -S /run/user/1000/wayland-0 ] && pidof strata-polkit-agent >/dev/null && break; sleep 1; done", 300)
    report["agent_rss"] = g.run("p=$(pidof strata-polkit-agent); grep VmRSS /proc/$p/status; "
                                "sudo awk '/^Pss_Anon/ {print \"Pss_Anon:\", $2, \"kB\"}' /proc/$p/smaps_rollup", 60)
    # Without the live rule polkit asks; the request comes from a program
    # the compositor started (like Settings), not from this serial login.
    # polkitd reloads its rules when the directory changes (it logs it);
    # restarting it would also test that the agent registers again.
    # live-config's rule lets the live user do anything without asking.
    g.run("sudo rm -f /usr/share/polkit-1/rules.d/sudo_on_live.rules; sudo systemctl restart polkit; "
          "for i in $(seq 60); do sudo journalctl -b --no-pager -o cat | "
          "grep -c 'strata-polkit-agent: registered with polkit' | grep -q '^[2-9]' && break; sleep 1; done", 200)
    g.run(f"{env}; strata-ctl exec 'pkexec /usr/libexec/strata/strata-admin journal disk'", 60)
    asked = g.run("for i in $(seq 90); do sudo journalctl -b --no-pager -o cat | grep -q 'authentication requested for org.strata.admin' "
                  "&& echo ASKED && break; sleep 1; done; sleep 3", 200)
    report["agent_asked"] = "ASKED" in asked
    ppm = os.path.join(tmp, "agent.ppm")
    bt.monitor(tmp, f"screendump {ppm}")
    if os.path.exists(ppm):
        bt.ppm_to_png(ppm, os.path.abspath(os.path.join(args.report, name + ".agent.png")))
    sendkeys(tmp, "live\n")
    out = g.run("sleep 10; test -f /etc/systemd/journald.conf.d/95-strata-storage.conf && echo GRANTED || echo NOT-GRANTED; "
                "sudo journalctl -b --no-pager -o cat | grep -c 'strata-polkit-agent: authentication granted'", 120)
    # Granted only counts when the agent asked and reported success.
    report["agent_granted"] = report["agent_asked"] and "NOT-GRANTED" not in out and out.strip().endswith("1")
    print(f"  polkit agent: {'granted after typing the password' if report['agent_granted'] else 'NOT granted'}; "
          f"{report['agent_rss'].replace(chr(10), ', ')}")
    g.run("sudo rm -f /etc/systemd/journald.conf.d/95-strata-storage.conf", 60)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("iso")
    ap.add_argument("--firmware", choices=["bios", "uefi"], default="bios")
    ap.add_argument("--mode", choices=["erase", "free"], default="erase")
    ap.add_argument("--encrypt", action="store_true")
    ap.add_argument("--mem", type=int, default=1024)
    ap.add_argument("--disk", default=None, help="disk size (default 16G; 24G for --mode free)")
    ap.add_argument("--report", default="tests/out/install")
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--hdd", action="store_true", help="throttle the installed system's disk like a 2008 laptop drive")
    ap.add_argument("--bench", action="store_true", help="autologin and run strata-bench in the installed desktop")
    ap.add_argument("--agent", action="store_true",
                    help="before installing, test the polkit agent in the live session (types the password)")
    args = ap.parse_args()
    if not args.disk:
        args.disk = "24G" if args.mode == "free" else "16G"
    os.makedirs(args.report, exist_ok=True)
    name = f"install-{args.firmware}-{args.mode}{'-luks' if args.encrypt else ''}{'-hdd' if args.hdd else ''}{'-bench' if args.bench else ''}"
    report = {"iso": os.path.abspath(args.iso), "firmware": args.firmware, "mode": args.mode,
              "encrypt": args.encrypt, "ok": False}
    qa = argparse.Namespace(arch="amd64", no_kvm=False, cpu="core2duo", smp=2, mem=args.mem, iso=args.iso,
                            disk=None, firmware=args.firmware)
    with tempfile.TemporaryDirectory() as tmp:
        cmd, kvm = bt.qemu_command(qa, tmp)
        disk = os.path.join(tmp, "disk.qcow2")
        bt.subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", disk, args.disk], check=True)
        # SATA (AHCI), as on most 2008-era machines.
        cmd += ["-device", "ahci,id=ahci", "-drive", f"file={disk},if=none,id=d0", "-device", "ide-hd,drive=d0,bus=ahci.0"]
        t0 = time.monotonic()

        # ---- phase 1: install from the live system
        g = bt.Guest(cmd, os.path.join(args.report, name + ".live.log"), args.verbose)
        try:
            g.expect([r"Live, serial console"], timeout=180)
            time.sleep(0.5)
            g.send("s")
            login(g, "strata", "live", 1500)
            print(f"  live system up after {g.elapsed():.0f} s")
            if args.agent:
                agent_test(g, tmp, args, name, report)
            if args.mode == "free":
                # An old system on the first half of the disk; the rest is free.
                g.run("printf 'label: dos\\nsize=6GiB, type=7\\n' | sudo sfdisk -q /dev/sda && sudo mkfs.ext4 -q -L old /dev/sda1", 300)
            answers = {
                "MODE": args.mode, "DISK": "/dev/sda", "ENCRYPT": "yes" if args.encrypt else "no",
                "FULLNAME": "Alex Rivera", "LOGIN": USER, "HOSTNAME": "alex-pc", "TIMEZONE": "Europe/Budapest",
                "LOCALE": "en_US.UTF-8", "KEYMAP": "hu", "KEYVARIANT": "", "AUTOLOGIN": "yes" if args.bench else "no", "SWAPFILE": "no",
                "CONSOLE": "serial",
            }
            text = "\\n".join(f"{k}={v}" for k, v in answers.items())
            g.run(f"printf '{text}\\n' > /tmp/answers", 30)
            secrets = PASSWORD + ("\\n" + PASSPHRASE if args.encrypt else "")
            out = g.run(f"printf '{secrets}\\n' | sudo /usr/lib/strata/strata-install-backend install /tmp/answers"
                        " 2>&1 | grep -E '^(P (2|10|72|82|90|100) |E )|rror' | tail -n 30", 5400)
            report["install_output"] = out
            report["t_install_s"] = round(time.monotonic() - t0, 1)
            print("  " + out.replace("\n", "\n  "))
            if "P 100" not in out:
                raise RuntimeError("the installation did not finish")
            g.send("sudo systemctl poweroff\n")
            g.close(timeout=180)
        except (TimeoutError, RuntimeError) as e:
            report["error"] = f"install: {e}"
            print(f"FAILED: {e}", file=sys.stderr)
            g.proc.kill()
            g.close()
            json.dump(report, open(os.path.join(args.report, name + ".json"), "w"), indent=2)
            return 1

        # ---- phase 2: boot the installed system
        boot_cmd = strip_cdrom(cmd)
        if args.hdd:
            boot_cmd = [a.replace(f"file={disk},if=none,id=d0",
                                  f"file={disk},if=none,id=d0,throttling.bps-total=60000000,throttling.iops-total=90")
                        for a in boot_cmd]
        g = bt.Guest(boot_cmd, os.path.join(args.report, name + ".installed.log"), args.verbose)
        try:
            if args.encrypt:
                g.expect([r"Please unlock disk", r"Enter passphrase"], timeout=900)
                time.sleep(1)
                g.send(PASSPHRASE + "\n")
                print(f"  disk unlocked after {g.elapsed():.0f} s")
            login(g, USER, PASSWORD, 1500)
            report["t_installed_login_s"] = round(g.elapsed(), 1)
            print(f"  installed system: login after {report['t_installed_login_s']} s")
            # Installed systems ask the administrator's password for sudo
            # (no live password-less rule): authenticate once for the probes.
            g.run(f"printf '%s\\n' '{PASSWORD}' | sudo -S -p '' -v && echo sudo-ok", 60)
            g.run("systemctl is-system-running --wait >/dev/null 2>&1; sleep 15", 900)
            probes = {}
            for key, c in INSTALLED_PROBES:
                probes[key] = g.run(c, 300)
            report["probes"] = probes
            ppm = os.path.join(tmp, "screen.ppm")
            shot = os.path.abspath(os.path.join(args.report, name + ".login.png"))
            bt.monitor(tmp, f"screendump {ppm}")
            if os.path.exists(ppm):
                bt.ppm_to_png(ppm, shot)
                report["screenshot"] = shot
            checks = {
                "hostname": "alex-pc" in probes["identity"],
                "admin": "(sudo)" in probes["identity"],
                "keyboard": "layout = hu" in probes["identity"],
                "live_parts_removed": probes["live_parts_gone"].splitlines()[0].strip() == "0"
                                      and "sudo_on_live" not in probes["live_parts_gone"],
                "grub_package": ("grub-pc " if args.firmware == "bios" else "grub-efi-amd64 ") in probes["grub_package"],
                "greetd": probes["greetd"].splitlines()[:2] == ["enabled", "active"],
                "no_autologin": probes["greetd"].splitlines()[-1].strip() == "0",
                "root_locked": " L " in probes["root_locked"],
                "noatime": "noatime" in probes["root"],
                "no_failed_units": probes["failed_units"].strip() == "",
            }
            if args.encrypt:
                checks["encrypted_root"] = "/dev/mapper/strata-root" in probes["root"] and "crypto_LUKS" in probes["lsblk"]
            if args.firmware == "uefi":
                checks["esp"] = "BOOTX64.EFI" in probes["efi"] or "grubx64.efi" in probes["efi"]
            if args.mode == "free":
                checks["old_partition_kept"] = "sda1" in probes["lsblk"] and "ext4" in probes["lsblk"]
            report["checks"] = checks
            mem = dict(re.findall(r"^(\w+):\s+(\d+) kB", probes["meminfo"], re.M))
            if mem:
                report["used_mib"] = round((int(mem["MemTotal"]) - int(mem["MemAvailable"])) / 1024, 1)
            if args.bench:
                del checks["no_autologin"]
                r_ = g.run(f"for i in $(seq 600); do [ -s /run/user/$(id -u)/strata-desktop-ready ] && break; sleep 1; done; "
                           f"XDG_RUNTIME_DIR=/run/user/$(id -u) WAYLAND_DISPLAY=wayland-0 strata-bench --seconds 60 --apps "
                           f"--out /tmp/bench >/dev/null 2>&1; cat /tmp/bench/strata-bench-*.txt", 3600)
                report["bench"] = r_
                print("  " + r_.replace("\n", "\n  "))
                checks["bench_ran"] = "RESULT:" in r_
            for k, v in checks.items():
                print(f"  {'PASS' if v else 'FAIL'}  {k}")
            print(f"  memory in use: {report.get('used_mib')} MiB; {probes['systemd_analyze'].splitlines()[0]}")
            if args.agent:
                checks["polkit_agent"] = bool(report.get("agent_granted"))
            report["ok"] = all(checks.values())
            g.send("sudo systemctl poweroff\n")
        except (TimeoutError, RuntimeError) as e:
            report["error"] = f"installed system: {e}"
            print(f"FAILED: {e}", file=sys.stderr)
            g.proc.kill()
        finally:
            g.close()
    json.dump(report, open(os.path.join(args.report, name + ".json"), "w"), indent=2)
    print(f"report: {os.path.join(args.report, name + '.json')}")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())

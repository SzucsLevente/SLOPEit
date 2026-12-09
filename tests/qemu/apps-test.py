#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure STRATA's applications in QEMU: memory, start-up, idle CPU, theming.

Boots a live ISO (normally one built with the candidate programs added:
  build/build-iso.sh --extra-packages falkon,firefox-esr,evince,qpdfview,qt6ct --suffix measure
), waits for the desktop session that greetd starts on tty1, then hot-plugs a
USB stick carrying the test files. Plugging it in while the session runs also
checks the shell's drive toast and the DRIVE row in the system stratum.

Each program is started through the compositor (strata-ctl exec), so it runs
in its own systemd scope in app.slice, exactly as when started from the lens.
For each one the report has: time to first window, the drop in MemAvailable,
the scope's memory.current and memory.peak, the summed PSS of its processes,
CPU used over 10 s once loaded, and a screenshot (theming check).

Examples:
  tests/qemu/apps-test.py build/out/strata-0.6-amd64-standard-measure.iso --mem 1024
  tests/qemu/apps-test.py ISO --mem 2048 --only falkon,firefox

Without KVM, QEMU emulates the CPU in software: memory figures hold, times
are several times slower than on real hardware of the same class.
"""
import argparse
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("boot_test", os.path.join(HERE, "boot-test.py"))
bt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bt)

# name, command (run by the compositor), seconds allowed for the first window
APPS = [
    ("foot", "foot", 40),
    ("settings", "strata-settings", 60),
    ("pcmanfm", "pcmanfm /mnt/usb", 60),
    ("mousepad", "mousepad /mnt/usb/notes.txt", 60),
    ("ristretto", "ristretto /mnt/usb/photo.jpg", 60),
    ("xarchiver", "xarchiver /mnt/usb/archive.zip", 60),
    ("mpv", "mpv --loop=inf /mnt/usb/clip.mkv", 60),
    # Without a GPU render node mpv's default output runs OpenGL on llvmpipe;
    # wlshm scales on the CPU into a shared-memory buffer instead.
    ("mpv-wlshm", "mpv --vo=wlshm --loop=inf /mnt/usb/clip.mkv", 60),
    ("evince", "evince /mnt/usb/document.pdf", 90),
    ("qpdfview", "qpdfview /mnt/usb/document.pdf", 90),
    ("falkon", "falkon file:///mnt/usb/article.html file:///mnt/usb/table.html file:///mnt/usb/article2.html", 240),
    ("firefox", "firefox-esr file:///mnt/usb/article.html file:///mnt/usb/table.html file:///mnt/usb/article2.html", 300),
]

LOREM = ("Levels are floors. The machine sits at the bottom of the left edge and your work sits at the top. "
         "Press Super and type what you want: programs, files, windows, settings and sums are found on one line. ")


# --------------------------------------------------------------- test files

def make_pdf(path, pages=6):
    """A small text PDF written by hand (no dependencies)."""
    objs = []
    kids = []
    font_id = 3
    for p in range(pages):
        lines = [f"Page {p + 1} of {pages}"] + [LOREM[i % 60:i % 60 + 80] for i in range(40)]
        text = "BT /F1 11 Tf 56 780 Td 14 TL " + " ".join(
            "(" + l.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)") + ") '" for l in lines) + " ET"
        stream = text.encode()
        content_id = 4 + 2 * p
        page_id = 5 + 2 * p
        objs.append((content_id, b"<< /Length %d >>\nstream\n" % len(stream) + stream + b"\nendstream"))
        objs.append((page_id, b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Contents %d 0 R "
                     b"/Resources << /Font << /F1 %d 0 R >> >> >>" % (content_id, font_id)))
        kids.append(page_id)
    objs.insert(0, (font_id, b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"))
    objs.insert(0, (2, b"<< /Type /Pages /Kids [" + b" ".join(b"%d 0 R" % k for k in kids)
                    + b"] /Count %d >>" % pages))
    objs.insert(0, (1, b"<< /Type /Catalog /Pages 2 0 R >>"))
    objs.sort()
    out = b"%PDF-1.4\n"
    offsets = {}
    for oid, body in objs:
        offsets[oid] = len(out)
        out += b"%d 0 obj\n" % oid + body + b"\nendobj\n"
    xref = len(out)
    n = max(offsets) + 1
    out += b"xref\n0 %d\n0000000000 65535 f \n" % n
    for i in range(1, n):
        out += b"%010d 00000 n \n" % offsets[i]
    out += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (n, xref)
    with open(path, "wb") as f:
        f.write(out)


def make_files(d):
    from PIL import Image, ImageDraw
    for i, name in enumerate(("photo.jpg", "img1.jpg", "img2.jpg")):
        w, h = (1600, 1200) if i == 0 else (1024, 640)
        im = Image.new("RGB", (w, h))
        dr = ImageDraw.Draw(im)
        for y in range(0, h, 8):  # gradient bands and shapes: compresses like a photo, roughly
            dr.rectangle([0, y, w, y + 8], fill=((y * 3 + i * 70) % 256, (y + 90) % 256, (255 - y) % 256))
        for k in range(60):
            dr.ellipse([(k * 97) % w, (k * 53) % h, (k * 97) % w + 120, (k * 53) % h + 90],
                       fill=((k * 40) % 256, (k * 90) % 256, (k * 20) % 256))
        im.save(os.path.join(d, name), quality=88)
    body = "".join(f"<h2>Section {i}</h2><p>{LOREM * 6}</p>" + (f'<img src="img{i % 2 + 1}.jpg" width="640">'
                   if i % 3 == 0 else "") for i in range(12))
    for n in ("article.html", "article2.html"):
        with open(os.path.join(d, n), "w") as f:
            f.write(f"<!doctype html><meta charset=utf-8><title>{n}</title>"
                    f"<style>body{{font:16px/1.5 sans-serif;max-width:46em;margin:2em auto}}</style>{body}")
    with open(os.path.join(d, "table.html"), "w") as f:
        f.write("<!doctype html><meta charset=utf-8><title>table</title><table id=t></table><script>"
                "const t=document.getElementById('t');for(let i=0;i<2000;i++){const r=t.insertRow();"
                "for(let j=0;j<6;j++)r.insertCell().textContent=(i*7+j*13)%1000;}</script>")
    with open(os.path.join(d, "notes.txt"), "w") as f:
        f.write((LOREM + "\n") * 400)
    with zipfile.ZipFile(os.path.join(d, "archive.zip"), "w", zipfile.ZIP_DEFLATED) as z:
        for n in ("notes.txt", "article.html", "img1.jpg"):
            z.write(os.path.join(d, n), n)
    make_pdf(os.path.join(d, "document.pdf"))
    # 20 s of 854x480 video, the size an old netbook plays.
    enc = "libx264" if b"libx264" in subprocess.run(["ffmpeg", "-hide_banner", "-encoders"],
                                                     capture_output=True).stdout else "mpeg4"
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=854x480:rate=25",
                    "-t", "20", "-c:v", enc, "-pix_fmt", "yuv420p", os.path.join(d, "clip.mkv")], check=True)
    shutil.copy(os.path.join(HERE, "apps", "measure.sh"), os.path.join(d, "measure.sh"))


def make_stick(tmp):
    d = os.path.join(tmp, "files")
    os.makedirs(d)
    make_files(d)
    img = os.path.join(tmp, "stick.img")
    size_kb = max(32768, sum(os.path.getsize(os.path.join(d, f)) for f in os.listdir(d)) // 1024 * 2)
    subprocess.run(["mkfs.vfat", "-n", "TESTSTICK", "-C", img, str(size_kb)], check=True, capture_output=True)
    for f in sorted(os.listdir(d)):
        subprocess.run(["mcopy", "-i", img, os.path.join(d, f), "::"], check=True)
    return img


# --------------------------------------------------------------------- main

def screenshot(tmp, dest):
    ppm = os.path.join(tmp, "screen.ppm")
    if os.path.exists(ppm):
        os.remove(ppm)
    bt.monitor(tmp, f"screendump {ppm}")
    if os.path.exists(ppm):
        bt.ppm_to_png(ppm, dest)
        return dest
    return None


def parse_kv(line):
    return dict(kv.split("=", 1) for kv in line.split() if "=" in kv)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("iso")
    ap.add_argument("--mem", type=int, default=1024)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--cpu", default="core2duo")
    ap.add_argument("--only", default="", help="comma-separated subset of: " + ",".join(a[0] for a in APPS))
    ap.add_argument("--report", default="tests/out/apps")
    ap.add_argument("--no-kvm", action="store_true")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()
    # boot-test.qemu_command reads these fields too.
    args.arch, args.firmware, args.disk = "amd64", "bios", None

    os.makedirs(args.report, exist_ok=True)
    tag = f"{os.path.basename(args.iso).removesuffix('.iso')}-{args.mem}m"
    shots = os.path.join(args.report, tag)
    os.makedirs(shots, exist_ok=True)
    only = set(filter(None, args.only.split(",")))
    apps = [a for a in APPS if not only or a[0] in only]
    report = {"iso": os.path.abspath(args.iso), "mem_mib": args.mem, "cpu": args.cpu, "apps": {}, "ok": False}

    with tempfile.TemporaryDirectory() as tmp:
        stick = make_stick(tmp)
        cmd, kvm = bt.qemu_command(args, tmp)
        cmd += ["-device", "usb-ehci,id=ehci"]
        report["accel"] = "kvm" if kvm else "tcg (software CPU: times are several times slower than real hardware)"
        print(f"booting {args.iso}: {args.mem} MiB, {args.cpu}, accel {'kvm' if kvm else 'tcg'}")
        g = bt.Guest(cmd, os.path.join(args.report, tag + ".serial.log"), args.verbose)
        try:
            g.expect([r"Live, serial console"], timeout=240)
            time.sleep(0.5)
            g.send("s")
            g.expect([r"login:\s*$"], timeout=1800)
            g.send("strata\n")
            g.expect([r"Password:"], timeout=60)
            g.send("live\n")
            g.expect([r"\$ $"], timeout=180)
            g.send("export PS1='$ ' TERM=dumb SYSTEMD_COLORS=0 SYSTEMD_PAGER=cat; stty cols 250\n")
            g.expect([r"\$ $"], timeout=30)
            r = g.run("for i in $(seq 600); do [ -S /run/user/1000/wayland-0 ] && pgrep -x strata-shell >/dev/null "
                      "&& break; sleep 1; done; echo after ${i}s", timeout=900)
            print(f"  desktop up ({r.strip()})")
            g.run("systemctl is-system-running --wait >/dev/null 2>&1; sleep 30", timeout=900)
            res = {}
            res["meminfo_idle"] = g.run("cat /proc/meminfo", 60)
            res["processes_idle"] = g.run("ps -eo rss=,comm= --sort=-rss | head -n 20", 60)
            res["autostart"] = g.run("ls /etc/xdg/autostart; systemctl --user list-units --no-legend --plain "
                                     "'app-*@autostart.service' 2>/dev/null", 60)
            m = dict(re.findall(r"^(\w+):\s+(\d+) kB", res["meminfo_idle"], re.M))
            report["idle_used_mib"] = round((int(m["MemTotal"]) - int(m["MemAvailable"])) / 1024, 1)
            print(f"  desktop idle: {report['idle_used_mib']} MiB in use")
            screenshot(tmp, os.path.join(shots, "00-desktop.png"))

            # Hot-plug the stick: the shell announces it.
            bt.monitor(tmp, f"drive_add 0 if=none,id=stick,file={stick},format=raw,readonly=on")
            bt.monitor(tmp, "device_add usb-storage,bus=ehci.0,drive=stick,id=stick0,removable=on")
            time.sleep(15)
            screenshot(tmp, os.path.join(shots, "01-usb-toast.png"))
            g.run("XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 strata-ctl system; sleep 6", 60)
            screenshot(tmp, os.path.join(shots, "02-system-drive-row.png"))
            g.run("XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 strata-ctl system; sleep 2", 60)
            # The first-run card is up (nobody pressed a key). Mark it seen and
            # kill the shell: the compositor must start it again by itself.
            g.run("mkdir -p ~/.local/state/strata && echo seen > ~/.local/state/strata/first-run; "
                  "pkill -x strata-shell; sleep 12", 120)
            r = g.run("pgrep -x strata-shell >/dev/null && echo shell back || echo shell missing", 60)
            report["shell_restarted"] = "shell back" in r
            print(f"  shell killed: {r.strip()}")
            dev = g.run("lsblk -dnro NAME,TRAN | awk '$2==\"usb\" {print $1}' | tail -n 1", 60).strip()
            res["usb_device"] = dev
            g.run(f"sudo mkdir -p /mnt/usb && sudo mount -o ro /dev/{dev} /mnt/usb && ls /mnt/usb", 120)

            for i, (name, command, settle) in enumerate(apps):
                line = g.run(f"sh /mnt/usb/measure.sh start {name} {settle} {command} | grep '^app='",
                             timeout=settle * 3 + 240)
                kv = parse_kv(line)
                report["apps"][name] = kv
                shot = screenshot(tmp, os.path.join(shots, f"{i + 10:02d}-{name}.png"))
                kv["screenshot"] = shot
                print(f"  {name:10} window {kv.get('window_ms', '?'):>6} ms  MemAvailable -{int(kv.get('avail_delta_kb', 0)) // 1024:>4} MiB"
                      f"  cgroup {int(kv.get('cgroup_kb', 0)) // 1024:>4} MiB  PSS {int(kv.get('pss_kb', 0)) // 1024:>4} MiB"
                      f"  procs {kv.get('procs', '?'):>2}  cpu {kv.get('cpu_ms_per_10s', '?')} ms/10 s")
                g.run(f"sh /mnt/usb/measure.sh stop {name}", timeout=120)

            res["gtk_warnings"] = g.run("journalctl -b --no-pager -o cat 2>/dev/null | "
                                        "grep -E 'Theme parsing error|Gtk-(WARNING|CRITICAL)|qt\\.qpa' | "
                                        "sort | uniq -c | sort -rn | head -n 30", 120)
            res["meminfo_end"] = g.run("cat /proc/meminfo", 60)
            res["swap_end"] = g.run("cat /proc/swaps; grep -E '^(pswpin|pswpout|oom_kill)' /proc/vmstat", 60)
            res["earlyoom"] = g.run("journalctl -b -u earlyoom --no-pager -o cat 2>/dev/null | grep -iE 'kill|sending' | tail -n 10", 60)
            report["probes"] = res
            report["ok"] = True
            g.send("sudo systemctl poweroff\n")
        except (TimeoutError, RuntimeError) as e:
            report["error"] = str(e)
            print(f"FAILED: {e}", file=sys.stderr)
            g.proc.kill()
        finally:
            g.close()

    out = os.path.join(args.report, tag + ".json")
    with open(out, "w") as f:
        json.dump(report, f, indent=2)
    print(f"report: {out}")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())

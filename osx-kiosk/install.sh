#!/bin/bash
# osx-kiosk telepítő: Debian 13 (trixie) minimális rendszerből Mac OS X
# kioszkot csinál egy 2015-ös 13"-os MacBookon (MacBookPro12,1 / MacBookAir7,2).
#
#   sudo ./install.sh                  mindent telepít / frissít (újrafuttatható)
#   sudo ./install.sh --skip-packages  apt nélkül (csak a fájlok és beállítások)
#   sudo ./install.sh --skip-hardware  SMC, KVM, GRUB-telepítés nélkül (teszteléshez)
set -euo pipefail

OC_VERSION=1.0.8
OC_SHA256=2011e8b7216ecb2645d97ea710df965947edd406846e92050b9bc4190be6d27b
OC_URL="https://github.com/acidanthera/OpenCorePkg/releases/download/${OC_VERSION}/OpenCore-${OC_VERSION}-RELEASE.zip"

SRC=$(cd "$(dirname "$0")" && pwd)
PREFIX=/usr/local/lib/osx-kiosk
ETC=/etc/osx-kiosk
STATE=/var/lib/osx-kiosk
CACHE=/var/cache/osx-kiosk

skip_packages=0
skip_hardware=0
for arg in "$@"; do
  case "$arg" in
    --skip-packages) skip_packages=1 ;;
    --skip-hardware) skip_hardware=1 ;;
    -h|--help) sed -n '2,8p' "$0"; exit 0 ;;
    *) echo "Ismeretlen kapcsoló: $arg" >&2; exit 2 ;;
  esac
done

say()  { printf '\n\033[1m==> %s\033[0m\n' "$*"; }
warn() { printf '\033[33mFIGYELEM:\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[31mHIBA:\033[0m %s\n' "$*" >&2; exit 1; }

[ "$(id -u)" -eq 0 ] || die "rootként futtasd: sudo $0"
[ "$(uname -m)" = x86_64 ] || die "csak x86_64 gépen működik"
# shellcheck source=/dev/null
. /etc/os-release
[ "${VERSION_CODENAME:-}" = trixie ] || warn "Debian 13 (trixie) a tesztelt alap, ez: ${PRETTY_NAME:-ismeretlen}"

model=${OSXK_MODEL:-$(cat /sys/class/dmi/id/product_name 2>/dev/null || echo unknown)}
say "Gép: $model"
case "$model" in
  MacBookPro12,1) default_res=1280x800 ;;   # 13" Retina, Early 2015, 2560x1600
  MacBookAir7,2)  default_res=1440x900 ;;   # 13" Air, Early 2015
  *) default_res=1280x800; warn "nem 2015-ös 13\"-os MacBook; az általános beállításokkal folytatom" ;;
esac

# --- apt -------------------------------------------------------------------
add_components() {
  # Debian sources: add contrib non-free non-free-firmware (Broadcom WiFi, microcode).
  local f
  for f in /etc/apt/sources.list.d/*.sources; do
    [ -f "$f" ] || continue
    awk -v need="main contrib non-free non-free-firmware" '
      BEGIN { n = split(need, N, " ") }
      /^Components:/ { line = $0
        for (i = 1; i <= n; i++) if (index(" " line " ", " " N[i] " ") == 0) line = line " " N[i]
        print line; next }
      { print }' "$f" > "$f.osxk" && mv "$f.osxk" "$f"
  done
  f=/etc/apt/sources.list
  if [ -f "$f" ]; then
    awk -v need="main contrib non-free non-free-firmware" '
      BEGIN { n = split(need, N, " ") }
      /^deb(-src)?[ \t]+cdrom:/ { print "# " $0; next }
      /^deb(-src)?[ \t]/ { line = $0
        for (i = 1; i <= n; i++) if (index(" " line " ", " " N[i] " ") == 0) line = line " " N[i]
        print line; next }
      { print }' "$f" > "$f.osxk" && mv "$f.osxk" "$f"
  fi
}

if [ "$skip_packages" -eq 0 ]; then
  say "Csomagforrások: contrib, non-free, non-free-firmware"
  add_components
  apt-get update

  packages=(
    qemu-system-x86 qemu-system-gui qemu-utils ovmf   # the virtual machine
    cage                                              # full-screen Wayland kiosk
    python3 dosfstools mtools dmg2img curl unzip ca-certificates
    triggerhappy brightnessctl alsa-utils kbd          # Mac keys, console
    network-manager                                   # WiFi (nmtui)
    mbpfan thermald intel-microcode firmware-misc-nonfree
  )
  case "$model" in
    MacBookPro12,1) packages+=(firmware-brcm80211) ;;                  # BCM43602 (brcmfmac)
    MacBookAir7,2)  packages+=(broadcom-sta-dkms linux-headers-amd64) ;; # BCM4360 (wl)
  esac
  say "Csomagok telepítése"
  DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends "${packages[@]}"
fi

for cmd in python3 qemu-system-x86_64 qemu-img cage mkfs.fat mcopy unzip curl; do
  command -v "$cmd" >/dev/null || die "hiányzik: $cmd (futtasd --skip-packages nélkül)"
done

# --- user and files ---------------------------------------------------------
say "osxk felhasználó"
if ! id osxk >/dev/null 2>&1; then
  useradd --system --user-group --home-dir "$STATE" --shell /usr/sbin/nologin osxk
fi
for g in kvm video render input audio; do
  getent group "$g" >/dev/null && usermod -aG "$g" osxk
done
install -d -o osxk -g osxk -m 0750 "$STATE"
install -d -m 0755 "$ETC" "$CACHE" "$PREFIX"

say "Programfájlok: $PREFIX"
rm -rf "${PREFIX:?}/bin" "${PREFIX:?}/lib"
cp -r "$SRC/bin" "$SRC/lib" "$PREFIX/"
chmod 0755 "$PREFIX"/bin/*
find "$PREFIX/lib" -name __pycache__ -prune -exec rm -rf {} +
for f in "$PREFIX"/bin/*; do ln -sfn "$f" "/usr/local/bin/$(basename "$f")"; done
install -D -m 0644 "$SRC/README.md" /usr/local/share/doc/osx-kiosk/README.md

say "OpenCore $OC_VERSION"
zip="$CACHE/OpenCore-${OC_VERSION}-RELEASE.zip"
if ! { [ -f "$zip" ] && echo "$OC_SHA256  $zip" | sha256sum -c --quiet >/dev/null 2>&1; }; then
  curl -fL --retry 3 -o "$zip.part" "$OC_URL"
  mv "$zip.part" "$zip"
  echo "$OC_SHA256  $zip" | sha256sum -c --quiet || die "az OpenCore letöltés ellenőrzőösszege nem egyezik"
fi
ocdir="$PREFIX/opencore-$OC_VERSION"
if [ ! -f "$ocdir/VERSION" ]; then
  rm -rf "$ocdir.tmp"
  unzip -q "$zip" 'X64/EFI/*' 'Docs/Sample.plist' -d "$ocdir.tmp"
  echo "$OC_VERSION" > "$ocdir.tmp/VERSION"
  rm -rf "$ocdir"
  mv "$ocdir.tmp" "$ocdir"
fi
ln -sfn "$ocdir" "$PREFIX/opencore"

say "Beállítások: $ETC/osx-kiosk.conf"
if [ ! -f "$ETC/osx-kiosk.conf" ]; then
  install -m 0644 "$SRC/config/osx-kiosk.conf" "$ETC/osx-kiosk.conf"
  mac=$(printf '52:54:00:%02x:%02x:%02x' $((RANDOM % 256)) $((RANDOM % 256)) $((RANDOM % 256)))
  PYTHONPATH="$PREFIX/lib" python3 -c '
import sys, osxk_config
osxk_config.update(sys.argv[1], {"RESOLUTION": sys.argv[2], "MAC_ADDRESS": sys.argv[3],
                                 "SMBIOS_UUID": sys.argv[4].upper()})
' "$ETC/osx-kiosk.conf" "$default_res" "$mac" "$(cat /proc/sys/kernel/random/uuid)"
  echo "új beállítófájl: felbontás $default_res"
else
  echo "a meglévő beállítófájl marad"
fi
install -m 0644 "$SRC/system/hotkeys.conf" "$ETC/hotkeys.conf"

# Read the settings the rest of this script needs (DISK_IMAGE, DISK_SIZE).
eval "$(PYTHONPATH="$PREFIX/lib" python3 -c '
import shlex, osxk_config
c = osxk_config.load()
for k in ("DISK_IMAGE", "DISK_SIZE", "OSK_FILE"):
    print(f"{k}={shlex.quote(c[k])}")
')"

say "Virtuális lemez: $DISK_IMAGE"
if [ ! -f "$DISK_IMAGE" ]; then
  install -d -o osxk -g osxk "$(dirname "$DISK_IMAGE")"
  qemu-img create -q -f qcow2 "$DISK_IMAGE" "$DISK_SIZE"
  chown osxk:osxk "$DISK_IMAGE"
  echo "létrehozva ($DISK_SIZE, csak a ténylegesen használt helyet foglalja)"
else
  echo "már létezik, nem nyúlok hozzá"
fi

# --- systemd, logind, PAM, GRUB ---------------------------------------------
say "Rendszerszolgáltatások"
for unit in osx-kiosk.service osxk-failure.service osxk-maintenance.service \
            osxk-hotkeys.service osxk-battery-guard.service osxk-battery-guard.timer; do
  install -m 0644 "$SRC/system/$unit" "/etc/systemd/system/$unit"
done
install -m 0644 "$SRC/system/pam-osx-kiosk" /etc/pam.d/osx-kiosk
install -D -m 0644 "$SRC/system/logind.conf" /etc/systemd/logind.conf.d/osx-kiosk.conf
systemctl daemon-reload || true
systemctl disable triggerhappy.service triggerhappy.socket 2>/dev/null || true
systemctl disable getty@tty1.service 2>/dev/null || true
systemctl enable osx-kiosk.service osxk-maintenance.service osxk-hotkeys.service \
  osxk-battery-guard.timer
systemctl enable mbpfan.service thermald.service 2>/dev/null || true
systemctl set-default graphical.target

if [ "$model" = MacBookPro12,1 ] && [ -f /etc/default/console-setup ]; then
  # Readable text console on the Retina panel (maintenance mode).
  sed -i -e 's/^FONTFACE=.*/FONTFACE="Terminus"/' -e 's/^FONTSIZE=.*/FONTSIZE="16x32"/' \
    /etc/default/console-setup
fi

say "GRUB menü"
if [ -d /etc/grub.d ]; then
  install -D -m 0644 "$SRC/system/grub-default.cfg" /etc/default/grub.d/osx-kiosk.cfg
  install -m 0755 "$SRC/system/grub-42_osx-kiosk" /etc/grub.d/42_osx-kiosk
else
  warn "nincs /etc/grub.d (nem GRUB-bal indul a gép?); a telepítő és a karbantartó menüpont kimarad"
fi
if [ "$skip_hardware" -eq 0 ] && [ -d /etc/grub.d ] && command -v update-grub >/dev/null; then
  if [ -d /sys/firmware/efi ] && command -v grub-install >/dev/null; then
    # The Mac firmware also finds GRUB at the fallback path \EFI\BOOT\BOOTX64.EFI.
    echo "grub-efi-amd64 grub2/force_efi_extra_removable boolean true" | debconf-set-selections || true
    grub-install --target=x86_64-efi --force-extra-removable || warn "grub-install nem sikerült"
  fi
  update-grub
else
  echo "kihagyva (nincs update-grub vagy --skip-hardware)"
fi

# --- hardware: KVM and the SMC key ----------------------------------------
if [ "$skip_hardware" -eq 0 ]; then
  say "KVM"
  grep -qw vmx /proc/cpuinfo || warn "a CPU nem jelez VT-x-et: a VM nagyon lassú lesz vagy nem indul"
  modprobe kvm_intel 2>/dev/null || true
  if [ -e /dev/kvm ]; then echo "/dev/kvm rendben"; else warn "/dev/kvm nincs meg"; fi

  say "SMC kulcs (ebből a Macből olvasva)"
  if [ -s "$OSK_FILE" ]; then
    echo "már megvan: $OSK_FILE"
  else
    /usr/local/bin/osxk-smc-key --save || warn "nem sikerült; később: sudo osxk-smc-key --save"
  fi
fi

say "Ellenőrzés"
/usr/local/bin/osxk-start --check || true

cat <<'EOF'

Kész. Következő lépések:
  1. A Mac OS X telepítőlemez képéből telepítőlemez:
       sudo osxk-prepare-installer /útvonal/SnowLeopard.iso
  2. Újraindítás, a GRUB menüben: "Mac OS X telepítés (telepítőlemezzel)"
  3. Telepítés után a Mac magától a Mac OS X-et indítja.
Részletek: /usr/local/share/doc/osx-kiosk/README.md
EOF

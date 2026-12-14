# osx-kiosk: a MacBook Mac OS X Snow Leopard-ként indul

A 2015-ös 13"-os MacBookon egy minimális Debian Linux fut. Bekapcsolás után rögtön
teljes képernyőn elindít egy virtuális gépet (QEMU + KVM), és abban fut a Mac OS X
10.6 Snow Leopard (vagy 10.5 Leopard). A Linuxból szinte semmi nem látszik.

```
Mac bekapcsol → GRUB (3 mp) → Debian (csendes boot) → cage (kioszk) → QEMU teljes képernyő
                                                           → OpenCore → Mac OS X 10.6
```

| Rész | Mi csinálja |
|---|---|
| Virtuális gép | QEMU + KVM. A vendég Penryn (Core 2) processzort lát, a gép Mac Pro 2008-nak (MacPro3,1) mutatja magát |
| Bootloader a VM-ben | OpenCore 1.0.8, a hivatalos kiadásból. A `config.plist`-et az `osxk-start` minden induláskor a beállítófájlból állítja elő |
| SMC kulcs | A saját Mac SMC chipjéből olvassa ki (`osxk-smc-key`). A projekt nem tartalmazza és nem terjeszti |
| Képernyő | A `cage` kioszk-kompozitor a QEMU ablakát teljes képernyőn mutatja, Retina kijelzőn 2× nagyítással (1280×800) |
| Mac billentyűk | A fényerő, a billentyűzet-világítás és a hangerő a Linuxban működik (`osxk-hotkeys`). A bekapcsológomb a Mac OS X leállító ablakát hozza fel |
| Akkumulátor | 5% alatt a Mac OS X szabályosan leáll, utána a Mac is kikapcsol |
| Leállítás | Ha a Mac OS X-ben a Leállítást választod, a Mac is kikapcsol |

## Mi kell hozzá

- **2015-ös 13"-os MacBook**: MacBook Pro 13" Retina (Early 2015, `MacBookPro12,1`) vagy
  MacBook Air 13" (Early 2015, `MacBookAir7,2`). Más Intel Mac is működhet, csak a WiFi-
  és a felbontás-beállítás eltérhet.
- **Mac OS X 10.6 Snow Leopard telepítőlemez** (saját, legálisan megvásárolt DVD), vagy a
  képe (.iso, .dmg). A bolti 10.6.3-as DVD a legjobb, mert nincs modellhez kötve. 10.5
  Leopard is működhet, lásd lent.
- Egy **legalább 1 GB-os USB stick** a Debian telepítőnek.
- Hálózat a telepítéshez. A MacBook Pro WiFi-je a Debian telepítőben is működik. A MacBook
  Air WiFi-je csak telepítés után, ezért ahhoz USB/Thunderbolt Ethernet vagy USB-s
  telefonmegosztás kell.
- 8 GB RAM ajánlott (4 GB-tal is megy, `MEMORY_MB=2048`).

> **Jogi megjegyzés.** A Mac OS X 10.5/10.6 licence csak Apple gépen engedi a futtatást.
> Ez a projekt ezért Apple gépre készült, és a kulcsot is a gép saját SMC chipjéből olvassa.
> A kliens változat licence a virtualizálást nem engedi, a Server változaté igen.
> Mac OS X-et, Apple fájlt és SMC kulcsot ez a repó nem tartalmaz; ne is tedd bele.

## Telepítés lépésről lépésre

### 1. Debian 13 telepítése a MacBookra

1. Egy másik gépen töltsd le a Debian 13 netinst képét (`debian-13.x.x-amd64-netinst.iso`,
   debian.org), és írd ki USB stickre: Linuxon `dd`, Windows/macOS alatt balenaEtcher.
2. Dugd a sticket a MacBookba. Bekapcsoláskor tartsd nyomva az **Option (⌥)** gombot, és
   válaszd az **EFI Boot** lehetőséget.
3. A Debian telepítőben:
   - Nyelv: magyar. Gépnév: pl. `snowbook`.
   - **Root jelszót ne adj meg.** Így a létrehozott felhasználó `sudo`-t kap.
   - Particionálás: *„Vezérelt – a teljes lemez használata”*. **Ez törli a macOS-t!** Ha a
     macOS-t meg akarod tartani, előtte macOS alatt a Lemeztárban csinálj üres helyet
     (≥ 80 GB), és a telepítőben *„a legnagyobb összefüggő szabad terület használata”*
     opciót válaszd.
   - Szoftverválasztás: **minden asztali környezetet vegyél ki**, csak a
     *„szabványos rendszereszközök”* maradjon (és ha akarod, az *SSH szerver*).
4. Újraindítás után jelentkezz be a szöveges konzolon.

### 2. Az osx-kiosk telepítése

Másold a gépre ezt az `osx-kiosk` mappát (USB stickről, `scp`-vel vagy `git clone`-nal),
majd:

```bash
cd osx-kiosk
sudo ./install.sh
```

A szkript a következőket csinálja (bármikor újrafuttatható):

1. Bekapcsolja a `contrib non-free non-free-firmware` csomagforrásokat, és telepíti a
   csomagokat: QEMU, OVMF, cage, WiFi-firmware a modellnek megfelelően, mbpfan stb.
2. Létrehozza az `osxk` rendszerfelhasználót. A VM ennek a nevében fut.
3. Letölti az OpenCore 1.0.8-at, és SHA-256-tal ellenőrzi.
4. Megírja a `/etc/osx-kiosk/osx-kiosk.conf` beállítófájlt (a felbontás a modelltől
   függ), és létrehozza a 64 GB-os virtuális lemezt. Az csak annyi helyet foglal, amennyit
   a Mac OS X tényleg használ.
5. Kiolvassa az SMC kulcsot a Macből: `/etc/osx-kiosk/osk`.
6. Bekapcsolja a szolgáltatásokat, és a GRUB menübe felvesz két új menüpontot.

A végén az `osxk-start --check` kiírja, hogy minden megvan-e.

**WiFi** (ha nem a telepítőben állítottad be):

```bash
sudo nmtui
```

### 3. Telepítőlemez a Snow Leopard DVD-ből

Ha van USB-s DVD-meghajtód, a lemezt a MacBookon is beolvashatod:

```bash
sudo dd if=/dev/sr0 of=/var/lib/osx-kiosk/SnowLeopard.iso bs=4M status=progress
```

Ha már van képed (.iso, .cdr vagy .dmg), másold fel a gépre. Ezután:

```bash
sudo osxk-prepare-installer /var/lib/osx-kiosk/SnowLeopard.iso
```

Ez megkeresi a lemezképen a telepítő HFS+ kötetét (Apple Partition Map, GPT vagy .dmg
is lehet a forrás), és a `/var/lib/osx-kiosk/installer.img` fájlba olyan GPT lemezt
készít, amit az OpenCore indítani tud. Utána az eredeti `.iso` törölhető.

### 4. A Mac OS X telepítése

1. `sudo reboot`, és a GRUB menüben válaszd: **„Mac OS X telepítés (telepítőlemezzel)”**.
2. Megjelenik az OpenCore menü. Válaszd a **„Mac OS X Install DVD”** elemet (Enter).
   Telepítő módban részletes szöveges indulást látsz (`-v`); ez normális.
3. A telepítőben nyelv, majd **Segédprogramok → Lemez segédprogram**:
   - válaszd a kb. 64 GB-os lemezt (QEMU HARDDISK),
   - **Partíció**: 1 partíció, *Mac OS kiterjesztett (naplózott)*. Az **Opciók...** alatt
     válaszd a **GUID partíciós táblát**, majd *Alkalmaz*.
4. Lépj ki a Lemez segédprogramból, és telepíts erre a lemezre. A telepítés 20–40 percig
   tart.
5. A telepítő a végén újraindít. Ekkor indítsd újra a Macet, és most már **ne** a
   telepítő menüpontot válaszd: az alapértelmezett bejegyzés a Mac OS X-et indítja.
6. Ha jónak tűnik, a telepítőlemez törölhető:
   `sudo rm /var/lib/osx-kiosk/installer.img`.

**Ajánlott frissítés:** a 10.6.8 v1.1 Combo Update (ha megvan a `.dmg` csomag, a Mac OS
X-en belül telepíthető).

## Használat

| Mit | Hogyan |
|---|---|
| Fényerő, billentyűzet-világítás | a szokásos F1/F2, F5/F6 gombok (a Linux kezeli) |
| Hangerő | F10–F12 (ha `AUDIO=hda`) |
| Leállítás | Mac OS X: Apple menü → Leállítás. Utána a Mac is kikapcsol |
| Bekapcsológomb (röviden) | a Mac OS X leállító ablaka (Újraindítás / Alvás / Mégse / Leállítás) |
| Bekapcsológomb (hosszan) | a Linux azonnal kikapcsol (csak végszükség esetén) |
| Fedél lecsukása | a Mac alszik, a VM a nyitásnál folytatódik |
| Linux konzol futás közben | **Ctrl + Option + fn + F2**; vissza: **Ctrl + Option + fn + F1** |
| Linux konzol VM nélkül | GRUB menü: **„Karbantartó mód”** |
| VM állapota | `sudo osxk-ctl status` |
| Képernyőkép a VM-ről | `sudo osxk-ctl screenshot kep.ppm` |
| VM újraindítása (Linuxból) | `sudo systemctl restart osx-kiosk` |
| Napló | `journalctl -b -u osx-kiosk` |

Az OpenCore menüben **Ctrl+Enter** alapértelmezetté teszi a kijelölt rendszert, a
**Szóköz** megmutatja a rejtett elemeket (UEFI Shell, NVRAM törlés). Választás előtt a
**Cmd+V** részletes indulást, a **Shift+Enter** csökkentett módot ad.

**Óvatosan:** a **Ctrl+Option+Q** kombinációt a QEMU kilépésnek veszi, és a VM azonnal
leáll (mint egy áramszünet).

## Beállítások

Minden a `/etc/osx-kiosk/osx-kiosk.conf` fájlban van, magyarázattal. Szerkesztés után:

```bash
sudo systemctl restart osx-kiosk
```

Gyakori változtatások:

| Cél | Beállítás |
|---|---|
| Ne várjon az OpenCore menü | `PICKER=hide` (az Option vagy az Esc nyomva tartásával előhozható) |
| Más felbontás | `RESOLUTION=1440x900` (OVMF módok: 1024x768, 1280x800, 1440x900, 1680x1050, 1920x1200, 2560x1600) |
| Több memória | `MEMORY_MB=4096` |
| Hang | `AUDIO=hda`, és a Mac OS X-be VoodooHDA kext kell |
| Egér gond | `MOUSE=mouse` |
| 32 bites kernel (10.6) | `KERNEL_ARCH=i386` |
| Részletes indulás | `BOOT_ARGS="-v"` |

## Leopard (10.5)

A 10.5 csak 32 bites kernellel fut. Állítsd be ezt: `KERNEL_ARCH=i386`. A bolti 10.5 DVD
ugyanúgy előkészíthető az `osxk-prepare-installer`-rel. Az OpenCore dokumentációja szerint
a 10.5-öt a 10.5.7-es telepítővel tesztelték. A régebbi kiadások is működhetnek, de
kevésbé kipróbáltak.

## Hibaelhárítás

| Tünet | Teendő |
|---|---|
| Fekete képernyő, üzenet a tty1-en | A VM nem indult. `sudo osxk-start --check` megmondja, mi hiányzik |
| „/dev/kvm is missing” | `sudo modprobe kvm_intel`. A 2015-ös Maceken a VT-x be van kapcsolva |
| „cannot read the SMC key” | `sudo osxk-smc-key --save` |
| Az OpenCore menüben nincs „Mac OS X Install DVD” | A GRUB „telepítés” menüpontjával indítottál? Megvan az `installer.img`? |
| Kernel pánik a Mac OS X indulásakor | Próbáld: `KERNEL_ARCH=i386`, vagy `MACHINE=pc`, vagy `CPUS=1` |
| Nincs hálózat a Mac OS X-ben | A Linux hálózata működik? (`nmtui`) |
| Az egér nem mozog jól | `MOUSE=mouse` |

Hogy pontosan mi történik, azt a `BOOT_ARGS="-v"` beállítással látod. Képernyőkép
készíthető a `sudo osxk-ctl screenshot hiba.ppm` paranccsal.

## Fájlok

| Hely | Tartalom |
|---|---|
| `/etc/osx-kiosk/osx-kiosk.conf` | beállítások |
| `/etc/osx-kiosk/osk` | SMC kulcs (csak root és osxk olvashatja) |
| `/etc/osx-kiosk/hotkeys.conf` | Mac billentyűk → Linux parancsok |
| `/var/lib/osx-kiosk/macosx.qcow2` | a Mac OS X lemeze. **Ezt mentsd!** |
| `/var/lib/osx-kiosk/OVMF_VARS.fd` | a VM NVRAM-ja (indítólemez választás) |
| `/var/lib/osx-kiosk/opencore*.img` | az OpenCore lemez (automatikusan újraépül) |
| `/usr/local/lib/osx-kiosk/` | programok, OpenCore |

**Biztonsági mentés:** állítsd le a VM-et (`sudo systemctl stop osx-kiosk`), majd másold
ki a `macosx.qcow2` és az `OVMF_VARS.fd` fájlt.

## Fejlesztés, tesztek

```bash
python3 tests/test_lib.py -v
```

Bármilyen Linuxon fut, root, KVM és Mac nélkül. Teszteli a beállítófájlt, a GPT írását
és olvasását, a telepítőlemez felismerését (APM 512/2048, GPT, csupasz HFS+), és az
OpenCore konfigurációt. Az OpenCore lemezkép építését is teszteli, ha az
`OSXK_TEST_OPENCORE` egy kicsomagolt OpenCore kiadásra mutat.

A `tests/boot_test.py` QEMU-ban (KVM nélkül is) elindítja az OpenCore-t egy előkészített
teszt-telepítőlemezzel, és képernyőképeket készít.

#!/bin/bash
# install.sh — install MSIFanSMC.kext and SSDT-MSI-FAN.aml into OpenCore.
#
#     sudo ./install.sh ["/Volumes/NO NAME"]
#
# The script backs up config.plist and the files it replaces, copies both files to the ESP and
# checks their checksums. It does not rewrite config.plist: it checks ACPI > Add and Kernel > Add
# and warns when the entries are missing or out of order.
set -euo pipefail

die() { echo "install: $*" >&2; exit 1; }

case "${1:-}" in
    -h|--help)
        cat <<'USAGE'
Usage: sudo ./install.sh [ESP_MOUNT_POINT]

  ESP_MOUNT_POINT  mounted EFI partition (default: auto-detect any mounted volume with
                   EFI/OC/config.plist)

Expected files (next to this script, or in build/ or out/):
  MSIFanSMC.kext, SSDT-MSI-FAN.aml

After reboot, register MSIFanSMC.kext in Kernel > Add after VirtualSMC and
SSDT-MSI-FAN.aml in ACPI > Add if the script warns that they are missing.
USAGE
        exit 0 ;;
esac

HERE=$(cd "$(dirname "$0")" && pwd)

find_file() {
    local name=$1 dir
    for dir in "$HERE" "$HERE/build" "$HERE/out" "$HERE/../driver/msi-ec-fan/out"; do
        [ -e "$dir/$name" ] && { echo "$dir/$name"; return 0; }
    done
    return 1
}

find_esp() {
    local c
    if [ -n "${1:-}" ]; then
        [ -f "$1/EFI/OC/config.plist" ] && { echo "$1"; return 0; }
        return 1
    fi
    for c in "/Volumes/NO NAME" /Volumes/EFI /Volumes/OPENCORE /Volumes/*; do
        if [ -f "$c/EFI/OC/config.plist" ]; then echo "$c"; return 0; fi
    done
    return 1
}

KEXT=$(find_file MSIFanSMC.kext) || die "MSIFanSMC.kext not found (build it first with ./build.sh)"
SSDT=$(find_file SSDT-MSI-FAN.aml) || die "SSDT-MSI-FAN.aml not found (compile SSDT-MSI-FAN.dsl with iasl)"
ESP=$(find_esp "${1:-}") || die "OpenCore ESP not found. Mount your EFI partition first, or pass its mount point: sudo ./install.sh \"/Volumes/NO NAME\""
[ -d "$ESP/EFI/OC/Kexts" ] && [ -d "$ESP/EFI/OC/ACPI" ] || die "$ESP has no EFI/OC/Kexts or EFI/OC/ACPI"
[ -w "$ESP/EFI/OC/Kexts" ] && [ -w "$ESP/EFI/OC/ACPI" ] || die "ESP is not writable; run with sudo: sudo ./install.sh \"$ESP\""
command -v /usr/libexec/PlistBuddy >/dev/null || die "PlistBuddy not found"

VERSION=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$KEXT/Contents/Info.plist" 2>/dev/null || echo unknown)
KEXT_SUM=$(shasum -a 256 "$KEXT/Contents/MacOS/MSIFanSMC" | awk '{print $1}')
SSDT_SUM=$(shasum -a 256 "$SSDT" | awk '{print $1}')

STAMP=$(date +%Y%m%d-%H%M%S)
BACKUP="$HOME/esp-backup-msifan-$STAMP"
mkdir -p "$BACKUP"; chmod 700 "$BACKUP"
cp "$ESP/EFI/OC/config.plist" "$BACKUP/config.plist"
[ -d "$ESP/EFI/OC/Kexts/MSIFanSMC.kext" ] && cp -R "$ESP/EFI/OC/Kexts/MSIFanSMC.kext" "$BACKUP/"
[ -f "$ESP/EFI/OC/ACPI/SSDT-MSI-FAN.aml" ] && cp "$ESP/EFI/OC/ACPI/SSDT-MSI-FAN.aml" "$BACKUP/"
echo "backup: $BACKUP"

rm -rf "$ESP/EFI/OC/Kexts/MSIFanSMC.kext"
ditto "$KEXT" "$ESP/EFI/OC/Kexts/MSIFanSMC.kext"
cp "$SSDT" "$ESP/EFI/OC/ACPI/SSDT-MSI-FAN.aml"
sync

GOT_SUM=$(shasum -a 256 "$ESP/EFI/OC/Kexts/MSIFanSMC.kext/Contents/MacOS/MSIFanSMC" | awk '{print $1}')
[ "$GOT_SUM" = "$KEXT_SUM" ] || die "checksum mismatch after copying the kext"
GOT_SSDT=$(shasum -a 256 "$ESP/EFI/OC/ACPI/SSDT-MSI-FAN.aml" | awk '{print $1}')
[ "$GOT_SSDT" = "$SSDT_SUM" ] || die "checksum mismatch after copying the SSDT"
plutil -lint "$ESP/EFI/OC/config.plist" >/dev/null || die "config.plist failed plutil -lint"

python3 - "$ESP/EFI/OC/config.plist" <<'PY' || true
import plistlib, sys
d = plistlib.load(open(sys.argv[1], 'rb'))
acpi = [e.get('Path') for e in d.get('ACPI', {}).get('Add', [])]
add = d.get('Kernel', {}).get('Add', [])
kexts = [e.get('BundlePath') for e in add]
acpi_ok = 'SSDT-MSI-FAN.aml' in acpi
kext_ok = 'MSIFanSMC.kext' in kexts
print(f"install: ACPI>Add SSDT-MSI-FAN.aml: {'yes' if acpi_ok else 'NO'}")
print(f"install: Kernel>Add MSIFanSMC.kext: {'yes' if kext_ok else 'NO'}")
if not kext_ok or not acpi_ok:
    print("install: WARNING: add the missing entries to config.plist (see README Install) before rebooting.")
elif 'VirtualSMC.kext' in kexts and kexts.index('MSIFanSMC.kext') < kexts.index('VirtualSMC.kext'):
    print("install: WARNING: MSIFanSMC.kext is listed before VirtualSMC.kext; move it after VirtualSMC.")
PY

echo "installed: MSIFanSMC $VERSION on $ESP"
echo "kext checksum: $GOT_SUM"
echo "SSDT checksum: $GOT_SSDT"
echo "Reboot to apply."

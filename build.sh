#!/bin/bash
# build.sh — build MSIFanSMC.kext (VirtualSMC plugin, OpenCore-injected).
#
#   VSMCDIR=/path/to/VirtualSMC LILUDIR=/path/to/Lilu/Lilu ./build.sh [outdir]
#
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
SDK=$(xcrun --show-sdk-path)
KHDR="$SDK/System/Library/Frameworks/Kernel.framework/Headers"
ROOT=$(cd "$HERE/../.." && pwd)
VSMCDIR=${VSMCDIR:-$ROOT/vsmc/VirtualSMC-master}
LILUDIR=${LILUDIR:-$ROOT/vsmc/Lilu-master/Lilu}
OUT=${1:-$HERE/build}

[ -d "$KHDR" ] || { echo "STOP: no kernel headers in $SDK"; exit 1; }
[ -d "$VSMCDIR/VirtualSMCSDK" ] || { echo "STOP: VirtualSMC SDK not found at $VSMCDIR (set VSMCDIR)"; exit 1; }
[ -d "$LILUDIR/Headers" ] || { echo "STOP: Lilu headers not found at $LILUDIR (set LILUDIR)"; exit 1; }

KEXT="$OUT/MSIFanSMC.kext"
rm -rf "$KEXT"
mkdir -p "$KEXT/Contents/MacOS"

echo "== compile"
xcrun clang++ -arch x86_64 -fapple-kext -mkernel -nostdinc -I"$KHDR" -I"$VSMCDIR" -I"$LILUDIR" \
    -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT \
    -std=c++17 -fno-rtti -fno-exceptions -fno-builtin -fno-common -O2 \
    -Wall -Wno-unused-parameter -Wno-sign-conversion -Wno-shadow \
    -c "$HERE/src/MSIFanSMC.cpp" -o "$OUT/msifan.o"

echo "== link"
xcrun clang++ -arch x86_64 -fapple-kext -nostdlib -Xlinker -kext \
    -lkmodc++ -lkmod -lcc_kext \
    "$OUT/msifan.o" -o "$KEXT/Contents/MacOS/MSIFanSMC"

cp "$HERE/src/Info.plist" "$KEXT/Contents/Info.plist"
chmod 644 "$KEXT/Contents/Info.plist"
chmod 755 "$KEXT" "$KEXT/Contents" "$KEXT/Contents/MacOS" "$KEXT/Contents/MacOS/MSIFanSMC"
xattr -cr "$KEXT" 2>/dev/null || true
codesign --force --sign - "$KEXT"
codesign --verify --strict "$KEXT"
echo "MSIFanSMC.kext $(stat -f %z "$KEXT/Contents/MacOS/MSIFanSMC") B"
echo "$KEXT"

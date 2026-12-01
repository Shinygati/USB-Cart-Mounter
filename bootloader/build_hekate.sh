#!/usr/bin/env bash
# Build the compatibility payload and its labelled Nyx; retain official emuMMC.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITARM="${DEVKITARM:-$DEVKITPRO/devkitARM}"
COMMIT=9593272c54f8dc127a5a25f91e1ac90e1be6205d
DEP="$HERE/deps/hekate"
if [ ! -f "$DEP/Makefile" ]; then
    mkdir -p "$HERE/deps"
    bash "$HERE/../common/fetch_dependency.sh" CTCaer/hekate "$COMMIT" "$DEP"
fi
PATCH="$HERE/hekate-6.5.5.patch"
if ! git -C "$DEP" apply --no-index --reverse --check "$PATCH" >/dev/null 2>&1; then
    git -C "$DEP" apply --no-index --check "$PATCH"
    git -C "$DEP" apply --no-index "$PATCH"
fi
cp "$HERE/compat/usbcart_compat.inl" "$HERE/compat/usbcart_layout.h" "$DEP/bootloader/hos/"
# Only Nyx branding is changed; the official emuMMC module is never rebuilt.
make -C "$DEP" clean MODULEDIRS=
make -C "$DEP" -j2 MODULEDIRS=
cp "$DEP/output/hekate.bin" "$HERE/USBCartMounter-hekate-6.5.5.bin"
cp "$DEP/output/nyx.bin" "$HERE/USBCartMounter-nyx.bin"
printf '%s\n' 'USB Cart Mounter modifications, 2026-12-01. Based on hekate 6.5.5.' \
    'Modified: Versions.inc (compatibility revision 4 (ASCII release byte)), loader/link.ld, bootloader/main.c, nyx/nyx_gui/frontend/gui.c, bootloader/hos/hos{,_config}.c, hos.h, pkg2.{c,h}, pkg3.c; added usbcart_compat.inl and usbcart_layout.h.' \
    'Build with devkitARM and a native C compiler: make MODULEDIRS=' \
    'This archive contains the complete corresponding source for the compatibility payload.' > "$DEP/USB-Cart-Mounter-CHANGES.txt"
(cd "$DEP" && tar --exclude='*.exe' --exclude='*.o' --exclude='*.d' --exclude='*.bin' \
    --exclude='loader/payload_00.h' --exclude='loader/payload_01.h' \
    --exclude='tools/lz/lz77' --exclude='tools/bin2c/bin2c' \
    -czf "$HERE/USBCartMounter-hekate-6.5.5-source.tar.gz" \
    Makefile Versions.inc LICENSE USB-Cart-Mounter-CHANGES.txt bootloader bdk loader tools nyx)
echo "Built USB Cart Mounter hekate compatibility payload (official emuMMC unchanged)."

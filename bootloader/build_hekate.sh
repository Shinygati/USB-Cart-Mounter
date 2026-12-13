#!/usr/bin/env bash
# Build the compatibility payload and its labelled Nyx; retain official emuMMC.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITARM="${DEVKITARM:-$DEVKITPRO/devkitARM}"
# The complete modified source is committed beside this script.
DEP="$HERE/hekate"
for required in Makefile Versions.inc LICENSE bootloader/hos/hos.c nyx/nyx_gui/frontend/gui.c; do
    if [ ! -f "$DEP/$required" ]; then
        echo "Missing bundled Hekate source: $DEP/$required. Download the complete project source." >&2
        exit 1
    fi
done
bash "$HERE/build_emummc.sh"
cp "$HERE/compat/"*.h "$HERE/compat/usbcart_compat.inl" "$DEP/bootloader/hos/"
# Only Nyx branding is changed; the official emuMMC module is never rebuilt.
make -C "$DEP" clean MODULEDIRS=
make -C "$DEP" -j2 MODULEDIRS=
cp "$DEP/output/hekate.bin" "$HERE/USBCartMounter-hekate-6.5.5.bin"
cp "$DEP/output/nyx.bin" "$HERE/USBCartMounter-nyx.bin"
printf '%s\n' 'USB Cart Mounter modifications, 2026-12-13. Based on hekate 6.5.5.' \
    'Modified: Versions.inc (compatibility revision 6 (ASCII release byte)), loader/link.ld, bootloader/main.c, nyx/nyx_gui/frontend/gui.c, bootloader/hos/hos{,_config}.c, hos.h, pkg2.{c,h}, pkg3.c; added usbcart_compat.inl and usbcart_layout.h.' \
    'Build with devkitARM and a native C compiler: make MODULEDIRS=' \
    'This archive contains the complete corresponding source for the compatibility payload.' > "$DEP/USB-Cart-Mounter-CHANGES.txt"
(cd "$DEP" && tar --exclude='*.exe' --exclude='*.o' --exclude='*.d' --exclude='*.bin' \
    --exclude='loader/payload_00.h' --exclude='loader/payload_01.h' \
    --exclude='tools/lz/lz77' --exclude='tools/bin2c/bin2c' \
    -czf "$HERE/USBCartMounter-hekate-6.5.5-source.tar.gz" \
    Makefile Versions.inc LICENSE USB-Cart-Mounter-CHANGES.txt bootloader bdk loader tools nyx modules res README.md README_BOOTLOGO.md UPSTREAM.md .gitignore)
(cd "$HERE/.." && tar --exclude=build --exclude='*.elf' --exclude='*.kip' --exclude='*.o' --exclude='*.d' -czf "$HERE/USBCartMounter-emummc-source.tar.gz" bootloader/emummc bootloader/build_emummc.sh bootloader/compat/build_emummc_module.py tools/kip_tool.py)

echo "Built USB Cart Mounter hekate compatibility payload (23.5.0 official module retained; 23.6.0 upstream module built)."

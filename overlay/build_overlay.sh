#!/usr/bin/env bash
# Builds usbcart.ovl (Ultrahand overlay). Same libultrahand commit as CartMount v1.
# Run from WSL (like v1's build.sh) or a devkitPro MSYS2 shell:   bash build_overlay.sh
# Needs the portlibs v1 used: switch-curl switch-zlib switch-mbedtls switch-libminizip
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
LIBULTRAHAND_COMMIT="548e491e19d791120ad3de05b4a7efea4ca00e34"

if [ ! -f "$HERE/lib/libultrahand/ultrahand.mk" ]; then
    (cd "$HERE" && mkdir -p lib)
    bash "$HERE/../common/fetch_dependency.sh" ppkantorski/libultrahand "$LIBULTRAHAND_COMMIT" "$HERE/lib/libultrahand"
fi
make -C "$HERE" -f Makefile.overlay clean
make -C "$HERE" -f Makefile.overlay
echo "Built: $HERE/usbcart.ovl  ->  copy to sd:/switch/.overlays/usbcart.ovl"

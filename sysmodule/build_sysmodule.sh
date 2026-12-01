#!/usr/bin/env bash
# Builds cm_usb.nsp (USB Cart Mounter edition) the same way CartMount v1's build.sh does:
# libusbhsfs at v1's commit + libusbhsfs-cartmount.patch, GPL build (FAT/exFAT, NTFS, EXT2/3/4), then the sysmodule.
# Run from WSL or a devkitPro MSYS2 shell:   bash build_sysmodule.sh
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
LIBUSBHSFS_COMMIT="3b897ed6a79c910aa3f13693f17b80afb802b3b5"
DEP="$HERE/deps/libusbhsfs"

if [ ! -f "$DEVKITPRO/portlibs/switch/lib/libzstd.a" ]; then
    echo "Missing switch-zstd: install the devkitPro Switch Zstandard portlib." >&2
    exit 1
fi

for library in ntfs-3g lwext4; do
    if [ ! -f "$DEVKITPRO/portlibs/switch/lib/lib${library}.a" ]; then
        echo "Missing switch-$library: install with pacman -S switch-ntfs-3g switch-lwext4." >&2
        exit 1
    fi
done

if [ ! -f "$DEP/Makefile" ]; then
    (cd "$HERE" && mkdir -p deps)
    bash "$HERE/../common/fetch_dependency.sh" DarkMatterCore/libusbhsfs "$LIBUSBHSFS_COMMIT" "$DEP"
fi
for patch_file in "$HERE/libusbhsfs-cartmount.patch" "$HERE/libusbhsfs-usb-compat.patch"; do
    if ! git -C "$DEP" apply --no-index --reverse --check "$patch_file" >/dev/null 2>&1; then
        git -C "$DEP" apply --no-index --check "$patch_file"
        git -C "$DEP" apply --no-index "$patch_file"
    fi
done
if [ -f "$DEP/.usbcart-source-commit" ]; then
    # The source archive has no Git history. Use its pinned provenance in version strings.
    sed -i -e 's/^LIB_BRANCH[[:space:]]*:=.*/LIB_BRANCH := usbcart/' \
        -e "s/^LIB_HASH[[:space:]]*:=.*/LIB_HASH := ${LIBUSBHSFS_COMMIT:0:7}/" "$DEP/Makefile"
fi
make -C "$DEP" clean >/dev/null 2>&1 || true
make -C "$DEP" BUILD_TYPE=GPL LIB_BRANCH=usbcart LIB_HASH="${LIBUSBHSFS_COMMIT:0:7}" release
make -C "$HERE" -f Makefile.sysmodule clean >/dev/null 2>&1 || true
make -C "$HERE" -f Makefile.sysmodule LIBUSBHSFS="$DEP"
(
    cd "$HERE"
    mkdir -p out/atmosphere/contents/420000000000CA4D/flags
    cp cm_usb.nsp out/atmosphere/contents/420000000000CA4D/exefs.nsp
    touch out/atmosphere/contents/420000000000CA4D/flags/boot2.flag
)
echo "Built: copy $HERE/out/atmosphere to the root of the SD card (replaces CartMount v1's cm_usb; v1 keeps working)."

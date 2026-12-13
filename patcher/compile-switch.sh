#!/usr/bin/env bash
set -euo pipefail
ROOT="$1"
if command -v cygpath >/dev/null; then
    ROOT="$(cygpath -u "$ROOT")"
fi
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
for tool in make python3; do
    command -v "$tool" >/dev/null || { echo "Missing $tool in the devkitPro shell. Install it before a full build." >&2; exit 1; }
done
test -x "$DEVKITPRO/devkitA64/bin/aarch64-none-elf-gcc" || { echo 'Missing devkitA64 toolchain.' >&2; exit 1; }
test -f "$DEVKITPRO/portlibs/switch/lib/libzstd.a" || { echo 'Missing Switch zstd portlib.' >&2; exit 1; }
cd "$ROOT"
case "$PWD" in
    *[[:space:]]*) echo 'Switch compilation requires a workspace path without spaces. Use Compile-Release.ps1 to prepare it.' >&2; exit 1 ;;
esac
printf 'Building Switch components in: %s\n' "$PWD"
bash sysmodule/build_sysmodule.sh
bash bootloader/build_hekate.sh
bash overlay/build_overlay.sh
make -C manager -f Makefile.nro clean
make -C manager -f Makefile.nro

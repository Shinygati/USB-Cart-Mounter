#!/usr/bin/env bash
set -euo pipefail
mode="${1:---install}"
packages=(make git curl tar zstd xz liblz4 gcc-libs)
if [ "${2:-}" != '--package-only' ]; then
    packages+=(python devkitA64 devkitARM gcc libnx switch-tools general-tools switch-libzstd switch-ntfs-3g switch-lwext4 switch-curl switch-zlib switch-mbedtls switch-freetype switch-harfbuzz switch-libpng switch-bzip2)
fi
missing=()
for package in "${packages[@]}"; do
    if ! pacman -Q "$package" >/dev/null 2>&1; then missing+=("$package"); fi
done
if [ "${#missing[@]}" -gt 0 ]; then
    printf 'Missing devkitPro/MSYS2 packages: %s\n' "${missing[*]}"
    if [ "$mode" = '--check' ]; then exit 2; fi
    # Pacman requires a full synchronized update when refreshing its databases.
    pacman -Syu --needed --noconfirm "${missing[@]}"
    for package in "${packages[@]}"; do pacman -Q "$package" >/dev/null; done
fi
echo 'devkitPro/MSYS2 package checks passed.'

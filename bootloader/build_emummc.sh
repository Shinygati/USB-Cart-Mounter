#!/usr/bin/env bash
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
make -C "$HERE/emummc" -j2
python3 "$HERE/compat/build_emummc_module.py" "$HERE/emummc/emummc.kip" "$HERE/USBCartMounter-emummc-2360.kipm"

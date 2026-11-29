#!/usr/bin/env bash
# Fetch a pinned public source tree without requiring a nested Git checkout.
set -euo pipefail
repository="$1"
commit="$2"
destination="$3"
[[ "$repository" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]] || { echo 'Invalid dependency repository.' >&2; exit 1; }
[[ "$commit" =~ ^[0-9a-f]{40}$ ]] || { echo 'Dependency must use a full commit SHA.' >&2; exit 1; }
cd "$(dirname "$destination")"
name="$(basename "$destination")"
if [ -e "$name" ]; then
    echo "Incomplete dependency folder already exists: $destination. Use a fresh build workspace." >&2
    exit 1
fi
temporary="$(mktemp -d .usbcart-source-XXXXXXXX)"
echo "Downloading $repository at $commit"
curl -fL --retry 2 --connect-timeout 30 --max-time 300 \
    "https://codeload.github.com/$repository/tar.gz/$commit" -o "$temporary/source.tar.gz"
mkdir "$temporary/source"
tar -xzf "$temporary/source.tar.gz" --strip-components=1 -C "$temporary/source"
printf '%s\n' "$commit" > "$temporary/source/.usbcart-source-commit"
mv "$temporary/source" "$name"
rm -f -- "$temporary/source.tar.gz"
rmdir "$temporary"

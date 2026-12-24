#!/usr/bin/env bash
# ci/get-hxmix.sh [DIR] -- hxmix's pinned release packages, for Linux and Windows,
# into DIR (default: deps): DIR/hxmix-linux-x86_64/ and DIR/hxmix-windows-x86_64/,
# each checked against the release's hxmix-sha256.txt. hxemu.hxproj links them.
#
# HXMIX_VERSION picks the release (default below).
set -euo pipefail

ver=${HXMIX_VERSION:-v0.1.0}
dir=${1:-deps}
url=https://github.com/MicrogarbageLabs/hxmix/releases/download/$ver

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -sSfL --retry 3 -o "$tmp/sha256.txt" "$url/hxmix-sha256.txt"
for name in hxmix-linux-x86_64.tar.gz hxmix-windows-x86_64.zip; do
    curl -sSfL --retry 3 -o "$tmp/$name" "$url/$name"
    (cd "$tmp" && grep " $name\$" sha256.txt | sha256sum -c --quiet -)
done
mkdir -p "$dir"
tar xzf "$tmp/hxmix-linux-x86_64.tar.gz" -C "$dir" --overwrite
unzip -qo "$tmp/hxmix-windows-x86_64.zip" -d "$dir"
echo "hxmix $ver in $dir"

#!/usr/bin/env bash
# ci/get-hxui.sh [DIR] -- hxui's pinned release packages, for Linux and Windows,
# into DIR (default: deps): DIR/hxui-linux-x86_64/ and DIR/hxui-windows-x86_64/,
# each checked against the release's hxui-sha256.txt. hxemu.hxproj links them.
#
# HXUI_VERSION picks the release (default below).
set -euo pipefail

ver=${HXUI_VERSION:-v0.1.0}
dir=${1:-deps}
url=https://github.com/MicrogarbageLabs/hxui/releases/download/$ver

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -sSfL --retry 3 -o "$tmp/sha256.txt" "$url/hxui-sha256.txt"
for name in hxui-linux-x86_64.tar.gz hxui-windows-x86_64.zip; do
    curl -sSfL --retry 3 -o "$tmp/$name" "$url/$name"
    (cd "$tmp" && grep " $name\$" sha256.txt | sha256sum -c --quiet -)
done
mkdir -p "$dir"
tar xzf "$tmp/hxui-linux-x86_64.tar.gz" -C "$dir" --overwrite
unzip -qo "$tmp/hxui-windows-x86_64.zip" -d "$dir"
echo "hxui $ver in $dir"

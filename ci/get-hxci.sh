#!/usr/bin/env bash
# ci/get-hxci.sh [DIR] -- hxci's pinned release, as source, into DIR (default:
# deps/hxci). The tests need its header, DIR/include/hxtests.h, which
# hxemu.hxproj puts on the include path. hxci's releases have no packages
# yet (as of v0.8), so this takes the release tag's source archive; when they
# have one, this fetches that instead. hxide test needs only the header.
#
# HXCI_VERSION picks the release (default below).
set -euo pipefail

ver=${HXCI_VERSION:-v0.8}
dir=${1:-deps/hxci}
url=https://github.com/MicrogarbageLabs/hxci/archive/refs/tags/$ver.tar.gz

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -sSfL --retry 3 -o "$tmp/hxci.tar.gz" "$url"
mkdir -p "$dir"
tar xzf "$tmp/hxci.tar.gz" -C "$dir" --strip-components=1 --overwrite
test -f "$dir/include/hxtests.h"
echo "hxci $ver in $dir"

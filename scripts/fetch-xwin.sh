#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# The MSVC C runtime and Windows SDK the backends are cross-compiled against on Linux
# (scripts/native.sh), into $XWIN (by default ~/.local/share/xwin), with a pinned xwin checked
# against its SHA-256. Running this accepts Microsoft's licence for them:
# https://go.microsoft.com/fwlink/?LinkId=2086102
set -euo pipefail

version=0.10.0
sha256=d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88
crt=14.44.17.14
sdk=10.0.26100
out=${XWIN:-$HOME/.local/share/xwin}
# mktemp's template and the .part folder are named beside it, so no trailing slash.
out=${out%/}

if [[ -d "$out/crt/include" && -d "$out/sdk/include" ]]; then
    echo "$out: already there"
    exit 0
fi
# Beside the output, as xwin moves what it unpacks there by renaming, which cannot leave /tmp's
# filesystem.
mkdir -p "$(dirname "$out")"
# A run killed before its trap ran leaves its work folder, download cache and all.
rm -rf "$out".work.*
work=$(mktemp -d "$out.work.XXXXXX")
trap 'rm -rf "$work"' EXIT
name=xwin-$version-x86_64-unknown-linux-musl
curl -fsSL --retry 5 --retry-all-errors -o "$work/xwin.tar.gz" "https://github.com/Jake-Shadle/xwin/releases/download/$version/$name.tar.gz"
echo "$sha256  $work/xwin.tar.gz" | sha256sum --check --quiet
tar -xzf "$work/xwin.tar.gz" -C "$work"
# Renamed in whole, so a run that stops part way leaves nothing that passes for it.
rm -rf "$out.part"
"$work/$name/xwin" --accept-license --http-retry 5 --cache-dir "$work/cache" --arch x86_64,x86 \
    --crt-version "$crt" --sdk-version "$sdk" splat --output "$out.part"
rm -rf "$out"
mv "$out.part" "$out"

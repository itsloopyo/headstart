#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# target/release/bundle/tar/Headstart_<version>_amd64.tar.gz, for distributions that do not take
# a .deb: what the .deb Tauri just built installs under /usr, in one folder that runs from
# wherever it is unpacked (Tauri finds its resources in ../lib/Headstart from the executable).
#
# Not an AppImage: one runs from a mount that goes when Headstart quits, while a game still runs
# on the backend DLL it loaded from there.
set -euo pipefail

cd "$(dirname "$0")/.."
version=$(node -p 'require("./src-tauri/tauri.conf.json").version')
deb=target/release/bundle/deb/Headstart_${version}_amd64.deb
out=target/release/bundle/tar
[[ -f "$deb" ]] || { echo "linux-tarball.sh: no $deb" >&2; exit 1; }
rm -rf "$out"
mkdir -p "$out/deb"
dpkg-deb -x "$deb" "$out/deb"
mv "$out/deb/usr" "$out/Headstart"
# The password prompt of the .deb's and the .rpm's updates.
rm -r "$out/Headstart/share/polkit-1"
# An update replaces the whole folder, and only one that holds nothing but these (update_linux.rs).
touch "$out/Headstart/lib/Headstart/files.txt"
(cd "$out/Headstart" && find . -mindepth 1 -printf '%P\n' | LC_ALL=C sort) > "$out/files.txt"
mv "$out/files.txt" "$out/Headstart/lib/Headstart/files.txt"
tar -czf "$out/Headstart_${version}_amd64.tar.gz" --owner=0 --group=0 -C "$out" Headstart
rm -rf "$out/deb" "$out/Headstart"
echo "$out/Headstart_${version}_amd64.tar.gz"

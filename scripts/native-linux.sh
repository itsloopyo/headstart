#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Builds the plugins games' own Linux versions load (native/linux), into native/build/linux, with
# the clang, the glibc 2.28 sysroot and the libc++ pixi brings. Fails for a plugin that asks for a
# later glibc or for a library the games may not have.
set -euo pipefail

repo=$(cd "$(dirname "$0")/.." && pwd)
dir="$repo/native/build/linux"
if [[ ! -f "$dir/build.ninja" ]]; then
    cmake -S "$repo/native/linux" -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER="$CONDA_PREFIX/bin/clang" -DCMAKE_CXX_COMPILER="$CONDA_PREFIX/bin/clang++-23"
fi
cmake --build "$dir"

for plugin in "$dir"/prism3d/*.so; do
    late=$(llvm-readelf --version-info "$plugin" | grep -oE 'GLIBC_2\.[0-9]+' | sort -Vu | awk -F. '$2 > 28')
    other=$(llvm-readelf --needed-libs "$plugin" | grep -oE '[^ ]+\.so[^ ]*' | grep -vE '^(libc|libm|libdl|libpthread|librt|libgcc_s|ld-linux-x86-64)\.so' || true)
    if [[ -n "$late$other" ]]; then
        echo "native-linux.sh: $plugin needs what a game's system may not have:" $late $other >&2
        exit 1
    fi
done

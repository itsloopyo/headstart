#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# scripts/native.ps1 for Linux: configures or builds the native backends for one architecture in
# native/build/<arch>, with Ninja and ccache, cross-compiled by clang-cl and lld-link against the
# MSVC CRT and Windows SDK in $XWIN (native/cmake/clang-cl-xwin.cmake). The backends are Windows
# DLLs, since games on Linux run through Proton or Wine.
#   native.sh x64 configure
#   native.sh x86 build [target]
set -euo pipefail

arch=${1:?arch: x64 or x86}
step=${2:?step: configure or build}
target=${3:-}
case "$arch" in x64|x86) ;; *) echo "native.sh: the arch is x64 or x86, not $arch" >&2; exit 2 ;; esac
case "$step" in configure|build) ;; *) echo "native.sh: the step is configure or build, not $step" >&2; exit 2 ;; esac

repo=$(cd "$(dirname "$0")/.." && pwd)
dir="$repo/native/build/$arch"
cache="$dir/CMakeCache.txt"
toolchain="$repo/native/cmake/clang-cl-xwin.cmake"

# A tree configured by another generator or toolchain (the Windows one, in a shared checkout)
# is configured again from scratch.
if [[ -f "$cache" ]] && ! grep -q "^CMAKE_TOOLCHAIN_FILE:[A-Z]*=$toolchain\$" "$cache"; then
    rm -rf "$cache" "$dir/CMakeFiles"
    echo "native/build/$arch: configured for another toolchain; removed its CMakeCache.txt and CMakeFiles to configure it again."
fi

# A configure that failed leaves a cache and no build files.
if [[ "$step" == configure || ! -f "$cache" || ! -f "$dir/build.ninja" ]]; then
    cmake -S "$repo/native" -B "$dir" -G 'Ninja Multi-Config' \
        -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DUHT_ARCH="$arch" \
        -DCMAKE_C_COMPILER_LAUNCHER="$repo/scripts/clang-cl-launcher.sh" \
        -DCMAKE_CXX_COMPILER_LAUNCHER="$repo/scripts/clang-cl-launcher.sh"
fi
if [[ "$step" == build ]]; then
    if [[ -n "$target" ]]; then
        cmake --build "$dir" --config Release --target "$target"
    else
        cmake --build "$dir" --config Release ${UHT_KEEP_GOING:+-- -k 0}
    fi
fi

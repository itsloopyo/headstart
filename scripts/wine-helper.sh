#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Builds the Windows headstart-cli.exe that Headstart on Linux runs in a game's Wine session to
# load the backend there (crates/headstart-core/src/inject_linux.rs): cross-compiled with
# lld-link against the MSVC CRT and Windows SDK in $XWIN, as the backends are (scripts/native.sh).
# Both sizes, as a game needs the helper of its own: headstart-cli.exe and, for 32-bit games,
# headstart-cli-x86.exe, side by side in target/x86_64-pc-windows-msvc/<profile>.
#   wine-helper.sh [release|debug]
set -euo pipefail

profile=${1:-release}
if [[ "$profile" != release && "$profile" != debug ]]; then
    echo "wine-helper.sh: the profile is release or debug, not $profile" >&2
    exit 1
fi
xwin=${XWIN:-$HOME/.local/share/xwin}
if [[ ! -d "$xwin/crt/include" ]]; then
    echo "wine-helper.sh: no MSVC CRT in $xwin. Fetch it with: pixi run fetch-xwin" >&2
    exit 1
fi

# build <arch> <the arch's folder in xwin>
build() {
    local target=$1-pc-windows-msvc lib=$2
    local env=${target//-/_}
    local upper=${env^^}
    # Added once; a failure to add it is reported here, not as a missing core crate later.
    if ! rustup target list --installed | grep -qx "$target"; then
        rustup target add "$target"
    fi

    export "CARGO_TARGET_${upper}_LINKER=lld-link"
    export "CARGO_TARGET_${upper}_RUSTFLAGS=-Lnative=$xwin/crt/lib/$lib -Lnative=$xwin/sdk/lib/um/$lib -Lnative=$xwin/sdk/lib/ucrt/$lib"
    export "CC_${env}=clang-cl"
    export "AR_${env}=llvm-lib"
    export "CFLAGS_${env}=--target=$target /imsvc $xwin/crt/include /imsvc $xwin/sdk/include/ucrt /imsvc $xwin/sdk/include/um /imsvc $xwin/sdk/include/shared"

    local profile_name=dev
    [[ "$profile" == release ]] && profile_name=release
    local flags=(--target "$target" -p headstart-cli)
    [[ "$profile" == release ]] && flags+=(--release)
    cargo build "${flags[@]}"
    if [[ "$lib" == x86_64 ]]; then
        # Cargo caches openxr-sys independently of CMAKE_TOOLCHAIN_FILE. Keep the runtime
        # choice in its build fingerprint and reject the DLL import library at link time.
        export "CARGO_TARGET_${upper}_RUSTFLAGS=$CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS -C link-arg=/NODEFAULTLIB:msvcprt.lib"
        CMAKE_GENERATOR=Ninja CMAKE_TOOLCHAIN_FILE="$PWD/crates/headstart-headset/proton-loader.cmake" \
        INCLUDE="$xwin/crt/include;$xwin/sdk/include/ucrt;$xwin/sdk/include/um;$xwin/sdk/include/shared;$xwin/sdk/include/winrt" \
            cargo build --target "$target" --profile "$profile_name" -p headstart-headset --features proton --example headstart-vr
        local imports
        imports=$(llvm-readobj --coff-imports "target/$target/$profile/examples/headstart-vr.exe")
        if grep -i "Name: MSVCP140" <<<"$imports"; then
            echo "headstart-vr.exe depends on the game prefix's C++ runtime" >&2
            exit 1
        fi
        cp "target/$target/$profile/examples/headstart-vr.exe" "target/$target/$profile/headstart-vr.exe"
    fi
}

build x86_64 x86_64
build i686 x86
cp "target/i686-pc-windows-msvc/$profile/headstart-cli.exe" "target/x86_64-pc-windows-msvc/$profile/headstart-cli-x86.exe"

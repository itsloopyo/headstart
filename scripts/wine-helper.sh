#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Builds the Windows headstart-cli.exe that Headstart on Linux runs in a game's Wine session to
# load the backend there (crates/headstart-core/src/inject_linux.rs): cross-compiled for
# x86_64-pc-windows-msvc with lld-link against the MSVC CRT and Windows SDK in $XWIN, as the
# backends are (scripts/native.sh). Lands in target/x86_64-pc-windows-msvc/<profile>.
#   wine-helper.sh [release|debug]
set -euo pipefail

profile=${1:-release}
xwin=${XWIN:-$HOME/.local/share/xwin}
if [[ ! -d "$xwin/crt/include" ]]; then
    echo "wine-helper.sh: no MSVC CRT in $xwin. Fetch it with: xwin --accept-license --arch x86_64,x86 splat --output $xwin" >&2
    exit 1
fi
target=x86_64-pc-windows-msvc
rustup target add "$target" >/dev/null 2>&1 || true

export CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER=lld-link
export CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS="-Lnative=$xwin/crt/lib/x86_64 -Lnative=$xwin/sdk/lib/um/x86_64 -Lnative=$xwin/sdk/lib/ucrt/x86_64"
export CC_x86_64_pc_windows_msvc=clang-cl
export AR_x86_64_pc_windows_msvc=llvm-lib
export CFLAGS_x86_64_pc_windows_msvc="--target=$target /imsvc $xwin/crt/include /imsvc $xwin/sdk/include/ucrt /imsvc $xwin/sdk/include/um /imsvc $xwin/sdk/include/shared"

flags=(--target "$target" -p headstart-cli)
[[ "$profile" == release ]] && flags+=(--release)
cargo build "${flags[@]}"

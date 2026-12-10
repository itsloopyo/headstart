#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Checks, before a Linux build, for what pixi does not bring: Rust through rustup (the Wine
# helper needs its x86_64- and i686-pc-windows-msvc targets), the MSVC CRT and Windows SDK xwin fetches
# (scripts/native.sh), and the system libraries Tauri builds against. It names everything that
# is missing at once, with the command that installs it, rather than failing in a build script.
set -uo pipefail

missing=()

# rustup puts cargo in ~/.cargo/bin, which a login shell may not have on PATH yet.
if ! command -v cargo >/dev/null 2>&1 || ! command -v rustup >/dev/null 2>&1; then
    if [[ -x "$HOME/.cargo/bin/cargo" ]]; then
        missing+=("cargo is in ~/.cargo/bin but not on PATH: add it (rustup's installer offers to, or: . \"\$HOME/.cargo/env\" in ~/.bashrc), then open a new terminal")
    else
        missing+=("Rust: install rustup from https://rustup.rs, then open a new terminal")
    fi
fi

# The Wine helper is built for both sizes of game (scripts/wine-helper.sh).
if command -v rustup >/dev/null 2>&1; then
    installed=$(rustup target list --installed 2>/dev/null)
    targets=()
    for t in x86_64-pc-windows-msvc i686-pc-windows-msvc; do
        grep -qx "$t" <<<"$installed" || targets+=("$t")
    done
    if ((${#targets[@]})); then
        missing+=("Rust's Windows targets for the Wine helper: rustup target add ${targets[*]}")
    fi
fi

xwin=${XWIN:-$HOME/.local/share/xwin}
if [[ ! -d "$xwin/crt/include" || ! -d "$xwin/sdk/include" ]]; then
    missing+=("the MSVC CRT and Windows SDK in $xwin (set XWIN for another folder): pixi run fetch-xwin, which accepts Microsoft's licence for them")
fi

# cargo links Linux programs with the system's cc.
command -v cc >/dev/null 2>&1 || missing+=("a C compiler and linker for Rust: sudo apt install build-essential")

if ! command -v pkg-config >/dev/null 2>&1; then
    missing+=("pkg-config: sudo apt install pkg-config")
else
    # Debian and Ubuntu package names; Tauri's prerequisites page has other distributions'.
    declare -A packages=(
        [webkit2gtk-4.1]=libwebkit2gtk-4.1-dev
        [javascriptcoregtk-4.1]=libwebkit2gtk-4.1-dev
        [libsoup-3.0]=libsoup-3.0-dev
        [gtk+-3.0]=libgtk-3-dev
        [ayatana-appindicator3-0.1]=libayatana-appindicator3-dev
        [librsvg-2.0]=librsvg2-dev
        [openssl]=libssl-dev
        [xcb]=libxcb1-dev
        [dbus-1]=libdbus-1-dev
    )
    need=()
    for module in "${!packages[@]}"; do
        pkg-config --exists "$module" || need+=("${packages[$module]}")
    done
    if ((${#need[@]})); then
        mapfile -t need < <(printf '%s\n' "${need[@]}" | sort -u)
        missing+=("the libraries Tauri builds against (https://v2.tauri.app/start/prerequisites/#linux): sudo apt install ${need[*]}")
    fi
fi

if ((${#missing[@]})); then
    echo "Headstart cannot build on this machine yet. Missing:" >&2
    for m in "${missing[@]}"; do echo "  - $m" >&2; done
    exit 1
fi

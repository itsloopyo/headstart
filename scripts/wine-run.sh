#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Runs a Windows program under Wine: the native tests on Linux, which CMake starts through this
# script (CMAKE_CROSSCOMPILING_EMULATOR in native/cmake/clang-cl-xwin.cmake). The Wine is
# HEADSTART_WINE if set, else `wine` on PATH, else the newest numbered Proton in Steam's
# libraries. Each Wine gets its own prefix in the user's cache folder, made by
# `wine-run.sh --init`: two Wines on one prefix refuse each other's wineserver. The prefixes are
# kept out of the repo, since a prefix's z: drive links to / and pixi walks the repo to check
# task outputs.
#   wine-run.sh --init
#   wine-run.sh --which
#   wine-run.sh <program.exe> [args...]
set -euo pipefail

find_wine() {
    if [[ -n "${HEADSTART_WINE:-}" ]]; then
        [[ -f "$HEADSTART_WINE" && -x "$HEADSTART_WINE" ]] || { echo "wine-run.sh: HEADSTART_WINE is $HEADSTART_WINE, which is not the path of a wine program" >&2; return 1; }
        echo "$HEADSTART_WINE"
        return
    fi
    if command -v wine >/dev/null 2>&1; then
        command -v wine
        return
    fi
    local steam=${XDG_DATA_HOME:-$HOME/.local/share}/Steam
    local folders=$steam/steamapps/libraryfolders.vdf
    local libraries=("$steam")
    if [[ -f "$folders" ]]; then
        while IFS= read -r line; do libraries+=("$line"); done < <(sed -n 's/^[[:space:]]*"path"[[:space:]]*"\(.*\)"[[:space:]]*$/\1/p' "$folders")
    fi
    local found=()
    for lib in "${libraries[@]}"; do
        for wine in "$lib"/steamapps/common/Proton\ [0-9]*/files/bin/wine; do
            [[ -x "$wine" ]] && found+=("$wine")
        done
    done
    if ((${#found[@]} == 0)); then
        echo "wine-run.sh: no Wine found. Install one (on Ubuntu: sudo dpkg --add-architecture i386, then sudo apt install wine wine64 wine32:i386), set HEADSTART_WINE to the path of a wine program, or install a Proton in Steam" >&2
        return 1
    fi
    printf '%s\n' "${found[@]}" | awk -F'/Proton ' '{ print $2 "\t" $0 }' | sort -V | tail -1 | cut -f2-
}

wine=$(find_wine)
real=$(readlink -f "$wine")
key=$(printf '%s' "$real" | sha256sum | cut -c1-12)
export WINEPREFIX="${XDG_CACHE_HOME:-$HOME/.cache}/headstart/test-wineprefix-$key"
# A prefix is ready once this names the Wine that made it, written after the prefix is complete.
ready="$WINEPREFIX/.headstart-ready"
# Wine's errors stay on: they are often the only word on why a test did not start.
export WINEDEBUG=${WINEDEBUG-fixme-all}
# No Mono or Gecko: the tests need neither, and their installers would ask.
export WINEDLLOVERRIDES=${WINEDLLOVERRIDES-mscoree,mshtml=}

unfinished() {
    echo "wine-run.sh: the Wine prefix $WINEPREFIX was left unfinished. Delete that folder and run: pixi run native-wine-prefix" >&2
    exit 1
}

case "${1:-}" in
    --which)
        echo "$wine"
        ;;
    --init)
        [[ -f "$ready" ]] && exit 0
        [[ -e "$WINEPREFIX" ]] && unfinished
        mkdir -p "$WINEPREFIX"
        "$wine" wineboot -i
        # A Proton starts every game's prefix from its default_pfx, which holds the vkd3d DLLs
        # Wine's d3dcompiler needs and a bare prefix lacks. Only those are copied: the
        # default_pfx links its other DLLs by relative path, and its z: drive links to /.
        proton_pfx="$(dirname "$real")/../share/default_pfx/drive_c/windows"
        if [[ -d "$proton_pfx" ]]; then
            for dir in system32 syswow64; do
                for dll in libvkd3d-1.dll libvkd3d-shader-1.dll libvkd3d-utils-1.dll; do
                    cp -L "$proton_pfx/$dir/$dll" "$WINEPREFIX/drive_c/windows/$dir/$dll"
                done
            done
        fi
        # The registry is written when the wineserver exits. Proton keeps the wineserver beside
        # its wine; a distribution's wine may keep the real programs elsewhere, behind a link.
        server="$(dirname "$real")/wineserver"
        [[ -x "$server" ]] || { echo "wine-run.sh: no wineserver beside $real" >&2; exit 1; }
        "$server" -w
        echo "$real" > "$ready"
        echo "wine-run.sh: the prefix in $WINEPREFIX is ready, under $wine"
        ;;
    "")
        echo "wine-run.sh: name a program to run, or --init or --which" >&2
        exit 2
        ;;
    *)
        if [[ ! -f "$ready" ]]; then
            [[ -e "$WINEPREFIX" ]] && unfinished
            echo "wine-run.sh: no Wine prefix in $WINEPREFIX yet: run pixi run native-wine-prefix" >&2
            exit 2
        fi
        exec "$wine" "$@"
        ;;
esac

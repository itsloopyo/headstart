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
#   wine-run.sh --tests <command> [args...]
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
# A prefix is ready once this holds the Wine and the version that made it, written last.
ready="$WINEPREFIX/.headstart-ready"
made_by="$real $("$wine" --version)"
# Wine's errors stay on: they are often the only word on why a test did not start.
export WINEDEBUG=${WINEDEBUG-fixme-all}
# No Mono or Gecko: the tests need neither, and their installers would ask.
export WINEDLLOVERRIDES=${WINEDLLOVERRIDES-mscoree,mshtml=}
# Proton keeps the wineserver beside its wine; a distribution's wine may keep the real programs
# elsewhere, behind a link.
server="$(dirname "$real")/wineserver"
proton_dlls="$(dirname "$real")/../share/default_pfx/drive_c/windows"

# A Proton starts every game's prefix from its default_pfx, which holds the vkd3d DLLs Wine's
# d3dcompiler needs and a bare prefix lacks. Only those are copied, whichever of them this Proton
# has: the default_pfx links its other DLLs by relative path, and its z: drive links to /.
copy_vkd3d() {
    [[ -d "$proton_dlls" ]] || return 0
    local dir dll
    for dir in system32 syswow64; do
        [[ -f "$proton_dlls/$dir/libvkd3d-shader-1.dll" ]] || {
            echo "wine-run.sh: $wine is a Proton with no $dir/libvkd3d-shader-1.dll in its default_pfx" >&2
            exit 1
        }
        for dll in "$proton_dlls/$dir"/libvkd3d*.dll; do
            cp -L "$dll" "$WINEPREFIX/drive_c/windows/$dir/"
        done
    done
}

case "${1:-}" in
    --which)
        echo "$wine"
        ;;
    --init)
        [[ -x "$server" ]] || { echo "wine-run.sh: no wineserver beside $real" >&2; exit 1; }
        mkdir -p "$(dirname "$WINEPREFIX")"
        # One session makes a prefix at a time; another waits for it here.
        exec 9>"$WINEPREFIX.lock"
        flock 9
        if [[ -f "$ready" ]]; then
            [[ "$(cat "$ready")" == "$made_by" ]] && exit 0
            # The same Wine, updated where it is installed: Wine updates the prefix, and the DLLs
            # are copied again.
            "$wine" wineboot -u
        else
            if [[ -e "$WINEPREFIX" ]]; then
                echo "wine-run.sh: the Wine prefix $WINEPREFIX was left unfinished by an earlier run. Delete that folder and run: pixi run native-wine-prefix" >&2
                exit 1
            fi
            mkdir "$WINEPREFIX"
            "$wine" wineboot -i
        fi
        copy_vkd3d
        # The registry is written when the wineserver exits.
        "$server" -w
        echo "$made_by" > "$ready"
        echo "wine-run.sh: the prefix in $WINEPREFIX is ready, under $wine"
        ;;
    --tests)
        # Runs the command, ctest over all the tests, on a hidden X display of its own: Wine makes no window and no
        # Direct3D device without one, and a developer's own screen stays clear of the tests' windows.
        shift
        command -v xvfb-run >/dev/null 2>&1 || {
            echo "wine-run.sh: the tests need xvfb-run, for a display of their own. On Ubuntu: sudo apt install xvfb" >&2
            exit 1
        }
        # xvfb-run takes the display away when the command ends, however it ends. Wine's desktop outlives the last test
        # by a moment, so it is waited for first.
        exec xvfb-run -a -s "-screen 0 1920x1080x24 -nolisten tcp" \
            bash -c 'server=$1; shift; status=0; "$@" || status=$?; "$server" -w; exit $status' wine-tests "$server" "$@"
        ;;
    "")
        echo "wine-run.sh: name a program to run, or --init, --which or --tests" >&2
        exit 2
        ;;
    *)
        if [[ ! -f "$ready" || "$(cat "$ready")" != "$made_by" ]]; then
            echo "wine-run.sh: the Wine prefix in $WINEPREFIX is not ready for $made_by: run pixi run native-wine-prefix" >&2
            exit 2
        fi
        exec "$wine" "$@"
        ;;
esac

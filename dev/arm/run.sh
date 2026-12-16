#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Runs a HeadStart release, built for ARM from its tag, beside a stand-in Windows game under Proton's
# ARM Wine, in one container on this Wayland desktop. Everything it makes is in target/arm.
set -euo pipefail

# Each release's Linux package, for the profiles and engines, which are not built here.
declare -A packages=(
    [0.1.10]=28f0af11e8e3387135c809ce94ea7076bc9d6040cec4cc93c7e33d7cadfc2d60
    [0.1.12]=20c3f27b6646563cd42d9f798d5d51bc369ac945d3864369267472df23a972ac
)
proton=GE-Proton11-16
proton_sha256=1e775fa903e002382917c9a05ca6d396b6d32770a5c2bb5b4457883063f3b032

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=$root/target/arm
wine=$out/$proton
runtime=${XDG_RUNTIME_DIR:?}
wayland=${WAYLAND_DISPLAY:?this needs a Wayland desktop}
# Without an X display 0.1.10 lists every Windows program, which hides what is tested here.
: "${DISPLAY:?this needs XWayland too}" "${XAUTHORITY:?this needs XWayland too}"

# The image is named by what it is made from, so a change makes a new one.
fedora=$(. /etc/os-release && echo "$VERSION_ID")
image=localhost/headstart-arm:$(cat "$here/Containerfile" <(echo "$fedora") | sha256sum | cut -c1-12)
run=(podman run --rm --init --security-opt label=disable --userns=keep-id)

prepare_game() {
    podman image exists "$image" || podman build --build-arg "FEDORA=$fedora" -t "$image" -f "$here/Containerfile" "$here"
    # The _Data folder is what tells HeadStart the game is a Unity one, as Obra Dinn is.
    mkdir -p "$out/game/ObraDinn_Data/Managed" "$out/cargo-home"
    if [[ ! -d $wine ]]; then
        curl -fL --retry 3 -o "$out/proton.tar.gz" "https://github.com/GloriousEggroll/proton-ge-custom/releases/download/$proton/$proton-aarch64.tar.gz"
        echo "$proton_sha256  $out/proton.tar.gz" | sha256sum --check --quiet
        rm -rf "${out:?}/${proton:?}.part" && mkdir "$wine.part"
        tar -xzf "$out/proton.tar.gz" -C "$wine.part" --strip-components=1
        rm "${out:?}/proton.tar.gz" && mv "$wine.part" "$wine"
    fi
    # It goes by a supported game's name, as Running games shows no others.
    "${run[@]}" -v "$root:/src" -w /src "$image" x86_64-w64-mingw32-gcc -O2 -mwindows -o target/arm/game/ObraDinn.exe dev/arm/game.c
}

# The release whose profiles and engines the working copy is run with.
latest=0.1.12

# Copies the source of $1, a release or `tree` (this working copy), to $2.
source_of() {
    if [[ $1 == tree ]]; then
        (cd "$root" && git ls-files -z --cached --others --exclude-standard | grep -zvE '^(headshot-runtime|cameraunlock-core)$' | tar --null -T - -cf -) | tar -xf - -C "$2"
        git -C "$root/headshot-runtime" archive --prefix=headshot-runtime/ HEAD | tar -xf - -C "$2"
    else
        git -C "$root" archive "v$1" | tar -xf - -C "$2"
        git -C "$root/headshot-runtime" archive --prefix=headshot-runtime/ "$(git -C "$root" rev-parse "v$1:headshot-runtime")" | tar -xf - -C "$2"
    fi
}

prepare() {
    local version=$1 at=$out/$1
    if [[ $version == tree ]]; then
        prepare "$latest"
        mkdir -p "$at"
        [[ -d $at/data ]] || cp -r "$out/$latest/data" "$at/data"
        rm -f "${out:?}/${version:?}/built"
    fi
    [[ $version == tree || -v packages[$version] ]] || { echo "run.sh: no package is named for $version; it has ${!packages[*]}" >&2; exit 1; }
    if [[ ! -d $at/data ]]; then
        mkdir -p "$at"
        curl -fL --retry 3 -o "$at/package.tar.gz" "https://headstart.decoupled.cam/download/v$version/Headstart_${version}_amd64.tar.gz"
        echo "${packages[$version]}  $at/package.tar.gz" | sha256sum --check --quiet
        rm -rf "${out:?}/${version:?}/data.part" && mkdir "$at/data.part"
        # Not its list of files, by which a copy that updates itself is known, nor the x86 webcam tracker.
        tar -xzf "$at/package.tar.gz" -C "$at/data.part" --strip-components=3 --exclude=files.txt --exclude=webcam.pack Headstart/lib/Headstart
        rm "${out:?}/${version:?}/package.tar.gz" && mv "$at/data.part" "$at/data"
    fi
    [[ ! -f $at/built ]] || return 0
    echo "run.sh: building $version" >&2
    rm -rf "${out:?}/${version:?}/src" && mkdir -p "$at/src" "$at/home"
    [[ -e $root/headshot-runtime/.git ]] || git -C "$root" submodule update --init headshot-runtime
    source_of "$version" "$at/src"
    # The build is given none of the installer's files. It has to be told of a webcam pack
    # (src-tauri/build.rs), so it is told of one that is not there.
    python3 - "$at/src" <<'PY'
import json, pathlib, sys
src = pathlib.Path(sys.argv[1])
names = set()
for conf in ("tauri.conf.json", "tauri.linux.conf.json"):
    names |= json.loads((src / "src-tauri" / conf).read_text())["bundle"]["resources"].keys()
(src / "arm.conf.json").write_text(json.dumps({"bundle": {"active": False, "resources": dict.fromkeys(sorted(names))}}))
PY
    "${run[@]}" -v "$at/src:/src" -v "$at:/out" -v "$out/cargo-home:/cargo" -w /src \
        -e HOME=/cargo -e CARGO_HOME=/cargo -e CARGO_TARGET_DIR=/out/cargo -e CI=true \
        -e 'HEADSTART_WEBCAM_PACK={"url":"https://invalid.invalid/webcam.pack","sha256":"0000000000000000000000000000000000000000000000000000000000000000","size":1}' \
        "$image" bash -euc 'pnpm install --frozen-lockfile --ignore-scripts --reporter=silent
            pnpm tauri build --no-bundle --config arm.conf.json
            cargo build --locked --release -p headstart-cli'
    install -m755 "$at/cargo/release/headstart" "$at/headstart"
    install -m755 "$at/cargo/release/headstart-cli" "$at/data/bin/headstart-cli"
    touch "$at/built"
}

# Runs inside.sh's `what` for a version, on the desktop, with the game drawing through `driver`.
beside_game() {
    local what=$1 version=$2 driver=$3 start=${4:-windows} at=$out/$2
    "${run[@]}" --network host --device /dev/dri \
        -v "$here/inside.sh:/inside.sh:ro" -v "$at/data:/usr/lib/Headstart:ro" -v "$at/headstart:/usr/bin/headstart:ro" \
        -v "$wine:/wine:ro" -v "$out/game:/game:ro" -v "$at/home:/home/player" \
        --tmpfs "$runtime:mode=0777" -v "$runtime/$wayland:$runtime/$wayland" -v "$runtime/bus:$runtime/bus" \
        -v /tmp/.X11-unix:/tmp/.X11-unix:ro -v "$XAUTHORITY:/xauthority:ro" \
        -e HOME=/home/player -e "XDG_RUNTIME_DIR=$runtime" -e "DBUS_SESSION_BUS_ADDRESS=unix:path=$runtime/bus" \
        -e "WAYLAND_DISPLAY=$wayland" -e "DISPLAY=$DISPLAY" -e XAUTHORITY=/xauthority \
        -e "XDG_CURRENT_DESKTOP=${XDG_CURRENT_DESKTOP:-}" -e "LANG=${LANG:-C.UTF-8}" \
        "$image" bash /inside.sh "$what" "$driver" "$start"
}

# Whether `version` is to find the game: 0.1.10 only through X11, and neither release by its Linux path.
expected() {
    local version=$1 driver=$2 start=$3
    if [[ $version == tree || $start == windows && ($version != 0.1.10 || $driver == x11) ]]; then echo FOUND; else echo "NOT FOUND"; fi
}

case ${1:-} in
open)
    prepare_game
    prepare "$2"
    beside_game open "$2" "$3"
    ;;
check)
    prepare_game
    for version in 0.1.10 0.1.12 tree; do prepare "$version"; done
    echo
    checks=0 wrong=0
    for start in windows linux; do
        for driver in x11 wayland; do
            for version in 0.1.10 0.1.12 tree; do
                printf '%-7s %-8s started by its %-7s path: ' "$version" "$driver" "$start"
                want=$(expected "$version" "$driver" "$start")
                checks=$((checks + 1))
                if ! got=$(beside_game check "$version" "$driver" "$start") || [[ $got != "$want"* ]]; then
                    wrong=$((wrong + 1))
                    got+="   <- WRONG, expected $want"
                fi
                echo "$got"
            done
        done
    done
    echo
    echo "$checks checks, $wrong wrong"
    [[ $wrong == 0 ]]
    ;;
*)
    echo "usage: run.sh open <version> wayland|x11, or run.sh check" >&2
    exit 2
    ;;
esac

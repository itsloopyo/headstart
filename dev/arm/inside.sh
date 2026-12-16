#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# In the container: starts the stand-in game on the driver $2 names, then HeadStart's window
# ($1 = open), or asks headstart-cli for the game once it has run 30 seconds ($1 = check). The
# game is started by its Windows path, as Proton starts one, or by its Linux path ($3).
set -euo pipefail

export WINEPREFIX=/tmp/prefix WINEDLLOVERRIDES=mscoree,mshtml= WINEDEBUG=-all
wine=/wine/files/bin-arm64/wine
mkdir -p "$WINEPREFIX"
{
    "$wine" wineboot -i
    "$wine" reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d "$2" /f
    "${wine}server" -w
} >/tmp/wine.log 2>&1
path='Z:\game\ObraDinn.exe'
if [[ ${3:-windows} == linux ]]; then path=/game/ObraDinn.exe; fi
"$wine" "$path" "$2" >>/tmp/wine.log 2>&1 &
game=$!

if [[ $1 == open ]]; then
    GDK_BACKEND=wayland headstart
    exit
fi

sleep 30
kill -0 "$game" || { echo "the game did not stay open:"; tail -5 /tmp/wine.log; exit 1; }
# The driver it was told to use is the one it has.
# A process that ends while /proc is read fails the grep, whether or not the game was found.
pid=$(grep -ls '^ObraDinn' /proc/[0-9]*/comm | head -1 | cut -d/ -f3) || true
[[ -n $pid ]] || { echo "the game is not among the running processes"; exit 1; }
grep -q "wine$2" "/proc/$pid/maps" || { echo "the game does not draw through $2"; exit 1; }
found=$(/usr/lib/Headstart/bin/headstart-cli list)
if grep -q ObraDinn <<<"$found"; then echo "FOUND      $(grep ObraDinn <<<"$found" | tr -s ' ')"; else echo "NOT FOUND"; fi

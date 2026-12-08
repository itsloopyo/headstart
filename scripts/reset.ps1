# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# `pixi run reset`: takes away what Headstart keeps about the player, for trying a first start.
# The files and folders listed below are moved, never deleted, into one dated folder under
# %LocalAppData%\com.cameraunlock.desktop.reset, which the last line printed names. Start with
# Windows is turned off by removing its two registry values; registry.txt in that folder says what
# they held.
#
# Left alone: downloaded packages, the cached catalog, a downloaded update, logs and old-mods (the
# mods Headstart took out of games). A new player has none of those either, so the Games page
# still shows a package as downloaded.
#
# The parameters are for running this on scratch folders and a scratch registry key.

param(
    [string]$Roaming = $env:APPDATA,
    [string]$Local = $env:LOCALAPPDATA,
    [string]$Registry = 'HKCU:\Software\Microsoft\Windows\CurrentVersion'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# A running Headstart writes these files again.
$own = $Roaming -eq $env:APPDATA -or $Local -eq $env:LOCALAPPDATA
if ($own -and (Get-Process | Where-Object Name -eq 'headstart')) {
    throw 'Headstart is running. Quit it from its tray icon, then run this again.'
}

$id = 'com.cameraunlock.desktop'
$roots = @{ Roaming = $Roaming; Local = $Local }
$kept = Join-Path $Local "$id.reset\$(Get-Date -Format 'yyyy-MM-dd-HHmmss')"

# The folders go first: a folder with a file still open in it does not move at all, so a game or
# a WebView2 that is still closing stops the reset before anything has moved.
$things = @(
    # The window's own storage, where the first-start bubbles are marked read.
    @('Local', "$id\EBWebView"),
    # Each game's settings file, and a package's settings folder.
    @('Roaming', "$id\games"),
    # With the art still here the Games page has nothing to offer to download.
    @('Local', "$id\box-art"),
    @('Roaming', "$id\settings.toml"),
    @('Roaming', "$id\.window-state.json"),
    # The games Headstart has already told the player are new.
    @('Roaming', "$id\known-games.toml"),
    # The defaults every game follows, which the Settings page edits.
    @('Roaming', 'CameraUnlock\Defaults.ini'),
    # An earlier Headstart's settings, which a first start carries over into settings.toml.
    @('Roaming', 'Headstart\settings.json')
)

$done = 0
try {
    foreach ($thing in $things) {
        $from = Join-Path $roots[$thing[0]] $thing[1]
        if (-not (Test-Path -LiteralPath $from)) { continue }
        $to = Join-Path $kept (Join-Path $thing[0] $thing[1])
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
        # Move-Item moves what it can of a folder and then throws; these move all of it or none.
        if (Test-Path -LiteralPath $from -PathType Container) {
            [System.IO.Directory]::Move($from, $to)
        } else {
            [System.IO.File]::Move($from, $to)
        }
        Write-Host "moved $from"
        $done++
    }

    # Start with Windows: the Run value, and Task Manager's switch for it.
    foreach ($key in 'Run', 'Explorer\StartupApproved\Run') {
        $path = Join-Path $Registry $key
        if (-not (Test-Path -LiteralPath $path)) { continue }
        $value = (Get-Item -LiteralPath $path).GetValue('Headstart', $null)
        if ($null -eq $value) { continue }
        $text = if ($value -is [byte[]]) { 'hex:' + (($value | ForEach-Object { $_.ToString('x2') }) -join ',') } else { $value }
        New-Item -ItemType Directory -Force -Path $kept | Out-Null
        Add-Content -LiteralPath (Join-Path $kept 'registry.txt') -Encoding utf8 -Value "[$path] Headstart = $text"
        Remove-ItemProperty -LiteralPath $path -Name 'Headstart'
        Write-Host "removed the value Headstart from $path"
        $done++
    }
} catch {
    if ($done -gt 0) { Write-Host "The reset stopped part way. What it had taken by then is in $kept" }
    throw
}

if ($done -eq 0) {
    Write-Host 'Nothing to reset: Headstart keeps nothing about a player on this PC.'
} else {
    Write-Host "Done. What Headstart kept is in $kept"
}

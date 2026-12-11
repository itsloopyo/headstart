# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Makes the pre-release <Tag> HeadStart's latest release, which the catalog's Pin takes and the
# README's download links open. Run by the Promote workflow (pixi run promote); a rerun after a
# later step failed finds <Tag> already latest and changes nothing.
#
# The Release workflow wrote <Tag>'s notes from the commits since the tag before it, which may be a
# pre-release that was never promoted or a tag whose release never published. Players get
# everything since the latest release, so the notes are written again over that range, in
# <Checkout>, a full clone at <Tag> that this changes: the tags between the two are removed from
# it, so the notes generator reaches back to the latest release.
param(
    [Parameter(Mandatory)][string]$Tag,
    [Parameter(Mandatory)][string]$Repo,
    [Parameter(Mandatory)][string]$Checkout
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ($Tag -notmatch '^v(\d+\.\d+\.\d+)$') { throw "'$Tag' is not vX.Y.Z" }
$versionText = $Matches[1]
$version = [version]$versionText

function Get-Api([string]$Path) {
    $json = gh api $Path
    if ($LASTEXITCODE -ne 0) { throw "gh api $Path failed" }
    return $json | ConvertFrom-Json
}

function Invoke-Git {
    & git -C $Checkout @args
    if ($LASTEXITCODE -ne 0) { throw "git $($args -join ' ') failed in $Checkout ($LASTEXITCODE)" }
}

$release = Get-Api "repos/$Repo/releases/tags/$Tag"
$latest = Get-Api "repos/$Repo/releases/latest"
if (-not $release.prerelease) {
    if ($latest.tag_name -ne $Tag) { throw "$Tag is a full release and not the latest ($($latest.tag_name) is); only a pre-release is promoted" }
    Write-Host "$Tag is already the latest release."
    return
}
$latestVersion = [version]($latest.tag_name -replace '^v', '')
if ($version -le $latestVersion) { throw "$Tag is not newer than the latest release, $($latest.tag_name), and a promoted version never goes down" }

$checkedOut = (& git -C $Checkout describe --tags --exact-match --match $Tag HEAD)
if ($LASTEXITCODE -ne 0 -or $checkedOut -ne $Tag) { throw "$Checkout is not checked out at $Tag" }
$between = @(& git -C $Checkout tag --list 'v*' | Where-Object {
        $_ -match '^v(\d+\.\d+\.\d+)$' -and [version]$Matches[1] -gt $latestVersion -and [version]$Matches[1] -lt $version
    })
foreach ($skipped in $between) {
    Write-Host "Writing $Tag's notes over $skipped too, which was never promoted"
    Invoke-Git tag -d $skipped
}

# Players of the latest release may have content from after it (docs/updates.md), and updating drops
# it: a fix or a withdrawn profile in it that <Tag> does not have would be undone.
Import-Module (Join-Path $PSScriptRoot 'ContentCommits.psm1') -Force
$pages = gh api --paginate --slurp "repos/$Repo/releases?per_page=100"
if ($LASTEXITCODE -ne 0) { throw "Could not list $Repo's releases" }
$content = @(($pages -join "`n") | ConvertFrom-Json | ForEach-Object { $_ } | Where-Object { -not $_.prerelease -and -not $_.draft -and $_.tag_name -match "^content-$([regex]::Escape($latestVersion.ToString()))-r\d+$" } |
        ForEach-Object { $_.tag_name } | Sort-Object { [int]($_ -replace '^.*-r', '') } | Select-Object -Last 1)
if ($content.Count -gt 0) {
    $undone = @(Get-UnlandedCommit -Checkout $Checkout -Range "$($latest.tag_name)..$($content[0])" -Landed $Tag)
    if ($undone.Count -gt 0) {
        throw "Players have $($content[0]), and $Tag does not have these commits from it, so updating would undo them:`n$($undone -join "`n")`nRelease a version that has them."
    }
}

$notesFile = Join-Path $Checkout 'release-notes.txt'
$product = (Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $Checkout 'src-tauri\tauri.conf.json') | ConvertFrom-Json).productName
Push-Location -LiteralPath $Checkout
try {
    & .\cameraunlock-core\scripts\generate-release-notes.ps1 -Version $versionText -OutputFile $notesFile `
        -ArtifactPaths src, src-tauri, crates, native, managed, cameraunlock-core, headshot-runtime -ProjectName $product
} finally {
    Pop-Location
}

[IO.File]::AppendAllText($notesFile, "`n" + [IO.File]::ReadAllText((Join-Path (Split-Path -Parent $PSScriptRoot) '.github\release-files.md')))
gh release edit $Tag --repo $Repo --prerelease=false --latest --notes-file $notesFile
if ($LASTEXITCODE -ne 0) { throw "gh release edit $Tag failed" }
$now = Get-Api "repos/$Repo/releases/latest"
if ($now.tag_name -ne $Tag) { throw "GitHub's latest release is $($now.tag_name) after promoting $Tag" }
Write-Host "$Tag is HeadStart's latest release."

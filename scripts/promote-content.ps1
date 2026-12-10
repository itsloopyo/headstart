# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Makes the content pre-release <Tag> a full release, which the catalog's Pin takes, without its
# ever being the latest: the README's download links and HeadStart's own updates follow that one.
# Run by the Promote workflow; a rerun finds <Tag> already promoted and changes nothing.
param(
    [Parameter(Mandatory)][string]$Tag,
    [Parameter(Mandatory)][string]$Repo
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ($Tag -notmatch '^content-(\d+\.\d+\.\d+)-r([1-9]\d*)$') { throw "'$Tag' is not content-X.Y.Z-rN" }
$app = $Matches[1]
$revision = [int]$Matches[2]

function Get-Api([string]$Path) {
    $json = gh api $Path
    if ($LASTEXITCODE -ne 0) { throw "gh api $Path failed" }
    return $json | ConvertFrom-Json
}

$release = Get-Api "repos/$Repo/releases/tags/$Tag"
$latest = (Get-Api "repos/$Repo/releases/latest").tag_name
if ($latest -ne "v$app") { throw "$Tag is for HeadStart $app, and the latest release is $latest" }
if (-not $release.prerelease) {
    Write-Host "$Tag is already promoted."
    return
}

$pages = gh api --paginate --slurp "repos/$Repo/releases?per_page=100"
if ($LASTEXITCODE -ne 0) { throw "Could not list $Repo's releases" }
$promoted = @(($pages -join "`n") | ConvertFrom-Json | ForEach-Object { $_ } | Where-Object { -not $_.prerelease -and -not $_.draft } | ForEach-Object {
        if ($_.tag_name -match "^content-$([regex]::Escape($app))-r(\d+)$") { [int]$Matches[1] }
    })
$newest = [int](@($promoted + 0) | Measure-Object -Maximum).Maximum
if ($revision -le $newest) { throw "Revision $newest is already promoted, and what players have never goes back to $revision. To undo a revision, release a new one" }

$dir = Join-Path ([IO.Path]::GetTempPath()) ([Guid]::NewGuid().ToString('N'))
gh release download $Tag --repo $Repo --pattern content.json --dir $dir
if ($LASTEXITCODE -ne 0) { throw "$Tag has no content.json" }
$engines = (Get-Content -Raw -LiteralPath (Join-Path $dir 'content.json') | ConvertFrom-Json).engines_revision
if ($null -ne $engines -and $engines -ne $revision -and $promoted -notcontains $engines) {
    throw "$Tag was tested with the engines of revision $engines, which is not promoted: promote content-$app-r$engines first"
}

gh release edit $Tag --repo $Repo --prerelease=false --latest=false
if ($LASTEXITCODE -ne 0) { throw "gh release edit $Tag failed" }
$now = (Get-Api "repos/$Repo/releases/latest").tag_name
if ($now -ne $latest) { throw "GitHub's latest release is $now after promoting $Tag, and was $latest. Put it back now: gh release edit $latest --repo $Repo --latest" }
Write-Host "$Tag is promoted, and $latest is still the latest release."

#Requires -Version 5.1
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# pixi run release-content, on a branch content-X.Y.Z that starts at the tag vX.Y.Z: pushes it with
# the next tag content-X.Y.Z-rN, which .github/workflows/content.yml builds and publishes as a
# GitHub pre-release. It reaches no one until `pixi run promote content-X.Y.Z-rN`, and then every
# installed HeadStart X.Y.Z downloads it (docs/updates.md). It asks nothing.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
Import-Module (Join-Path $root 'cameraunlock-core\powershell\ReleaseWorkflow.psm1') -Force
Import-Module (Join-Path $PSScriptRoot 'ContentCommits.psm1') -Force

function Invoke-Git {
    & git @args
    if ($LASTEXITCODE -ne 0) { throw "git $($args -join ' ') failed ($LASTEXITCODE)" }
}

$branch = (& git rev-parse --abbrev-ref HEAD).Trim()
if ($branch -notmatch '^content-(\d+\.\d+\.\d+)$') {
    throw "Content is released from a branch content-X.Y.Z that starts at the tag vX.Y.Z, and this is '$branch'. Anything else would also ship what is not released yet. To make one: git switch -c content-X.Y.Z vX.Y.Z, then git cherry-pick -x each commit from main"
}
$app = $Matches[1]
# A local build leaves the headshot-runtime submodule on that project's tip. This one stays on the
# commit the branch pins.
$env:HEADSTART_RUNTIME = "pinned"
if (-not (& git -C headshot-runtime status --porcelain)) { Invoke-Git submodule update --quiet headshot-runtime }
if (-not (Test-CleanGitStatus)) { throw "The working tree has uncommitted changes" }
& git check-ignore -q .lab/x
if ($LASTEXITCODE -ne 0) { throw ".lab/ is not in .gitignore" }
if (& git ls-files .lab) { throw "Files under .lab are tracked, so nothing is pushed" }

foreach ($file in 'Cargo.toml', 'src-tauri/tauri.conf.json', 'package.json', 'pixi.toml') {
    $line = [regex]::Match([IO.File]::ReadAllText((Join-Path $root $file)), '(?m)^(?:  "version": |version = )"(\d+\.\d+\.\d+)"')
    if ($line.Groups[1].Value -ne $app) { throw "$file says version '$($line.Groups[1].Value)', and this branch is for $app" }
}

Invoke-Git fetch origin main "refs/tags/v${app}:refs/tags/v${app}" "+refs/heads/content-*:refs/remotes/origin/content-*"
& git merge-base --is-ancestor "v$app" HEAD
if ($LASTEXITCODE -ne 0) { throw "This branch does not start at v$app" }
& git rev-parse --verify --quiet "refs/remotes/origin/$branch" | Out-Null
if ($LASTEXITCODE -eq 0) {
    & git merge-base --is-ancestor "origin/$branch" HEAD
    if ($LASTEXITCODE -ne 0) { throw "origin/$branch has commits this branch does not" }
}
$latest = gh release view --repo itsloopyo/headstart --json tagName --jq .tagName
if ($LASTEXITCODE -ne 0) { throw "Could not read the latest release" }
if ($latest -ne "v$app") { throw "The latest release is $latest, and only the latest release takes content" }

$unlanded = @(Get-UnlandedCommit -Checkout $root -Range "v$app..HEAD" -Landed 'origin/main')
if ($unlanded.Count -gt 0) {
    throw "These commits are not on origin/main, so the next version of HeadStart would undo them. Push each to main first, then bring it here with git cherry-pick -x:`n$($unlanded -join "`n")"
}

$changed = @(& git diff --name-only "v$app" HEAD)
if ($changed.Count -eq 0) { throw "Nothing has changed since v$app" }
$left = @($changed | Where-Object { $_ -match '^(src|src-tauri|crates|headshot-runtime|locales)(/|$)|^Cargo\.' })
if ($left.Count -gt 0) {
    Write-Host "These changed since v$app and are not part of a content release. Players get them with the next version of HeadStart:" -ForegroundColor Yellow
    $left | ForEach-Object { Write-Host "  $_" -ForegroundColor Yellow }
}

Write-Host "Running the full test suite..." -ForegroundColor Cyan
# The private repository follows main, and this branch does not.
$env:HEADSTART_NO_PRERELEASE = '1'
Invoke-ReleaseTestSuite -ProjectRoot $root

$tags = @(& git ls-remote --tags origin "refs/tags/content-$app-r*")
if ($LASTEXITCODE -ne 0) { throw "Could not list the tags on origin" }
$revisions = @($tags | ForEach-Object { if ($_ -match "refs/tags/content-$([regex]::Escape($app))-r(\d+)$") { [int]$Matches[1] } })
$next = 1 + [int](@($revisions + 0) | Measure-Object -Maximum).Maximum
$tag = "content-$app-r$next"
Invoke-Git tag -a $tag -m "Game support for HeadStart $app, revision $next"
& git push --atomic origin $branch "refs/tags/$tag"
if ($LASTEXITCODE -ne 0) { throw "Nothing was pushed, and the tag $tag exists here. Once the cause is fixed: git push --atomic origin $branch refs/tags/$tag" }

Write-Host "Pushed $tag. The Content workflow builds it and publishes it as a pre-release: https://github.com/itsloopyo/headstart/actions/workflows/content.yml" -ForegroundColor Green
Write-Host "No one gets it until you promote it: pixi run promote $tag" -ForegroundColor Green

#!/usr/bin/env pwsh
#Requires -Version 5.1
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo
<#
.SYNOPSIS
    Cuts a release: pixi run release <major|minor|patch|X.Y.Z>

.DESCRIPTION
    Runs start to finish with no questions:
    1. Resolve the version, check main, a clean tree, .lab ignored, the tag absent, and move
       the headshot-runtime submodule to its latest published release
    2. pixi run test, before any file is edited, then commit the headshot-runtime pin if it moved
    3. Write the CHANGELOG entry
    4. Set the version in Cargo.toml, src-tauri/tauri.conf.json, package.json and pixi.toml
    5. pixi run build, which also brings Cargo.lock up to the new version
    6. Commit "Release v<version>", tag v<version>, push main and the tag together

    .github/workflows/release.yml builds the tag on Windows and Linux and publishes both as a
    GitHub pre-release, which reaches no one until `pixi run promote <tag>` (scripts/promote.ps1).

.PARAMETER Force
    Release with no user-facing commit since the last tag, as a maintenance entry.
#>
param(
    [Parameter(Position = 0)]
    [string]$Version = "",
    [switch]$Force
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
Import-Module (Join-Path $root "cameraunlock-core\powershell\ReleaseWorkflow.psm1") -Force

# Each file's one version line. The installer takes its version from tauri.conf.json, the
# binaries from Cargo.toml, and the four must never disagree.
$versionFiles = [ordered]@{
    "Cargo.toml"                = '(?m)^(version = ")(\d+\.\d+\.\d+)(")'
    "src-tauri/tauri.conf.json" = '(?m)^(  "version": ")(\d+\.\d+\.\d+)(")'
    "package.json"              = '(?m)^(  "version": ")(\d+\.\d+\.\d+)(")'
    "pixi.toml"                 = '(?m)^(version = ")(\d+\.\d+\.\d+)(")'
}

function Read-VersionLine([string]$File) {
    $text = [System.IO.File]::ReadAllText((Join-Path $root $File))
    $found = [regex]::Matches($text, $versionFiles[$File])
    if ($found.Count -ne 1) { throw "$File has $($found.Count) version lines, expected one" }
    return $found[0].Groups[2].Value
}

function Fail([string]$Message) {
    Write-Host "Error: $Message" -ForegroundColor Red
    exit 1
}

function Invoke-Git {
    & git @args
    if ($LASTEXITCODE -ne 0) { throw "git $($args -join ' ') failed ($LASTEXITCODE)" }
}

$current = @($versionFiles.Keys | ForEach-Object { Read-VersionLine $_ } | Select-Object -Unique)
if ($current.Count -ne 1) {
    $each = ($versionFiles.Keys | ForEach-Object { "$_ $(Read-VersionLine $_)" }) -join ", "
    Fail "the version files disagree: $each"
}
$currentVersion = $current[0]

if ([string]::IsNullOrWhiteSpace($Version)) {
    Write-Host "Current version: $currentVersion"
    Write-Host "Usage: pixi run release <major|minor|patch|X.Y.Z>"
    exit 0
}

try {
    $Version = Resolve-ReleaseVersion -Argument $Version -CurrentVersion $currentVersion
} catch {
    Fail $_.Exception.Message
}
if (-not (Test-SemanticVersion -Version $Version)) { Fail "'$Version' is not X.Y.Z" }
$tag = "v$Version"

$branch = (& git rev-parse --abbrev-ref HEAD).Trim()
if ($branch -ne "main") { Fail "releases are cut from main, and this is '$branch'" }
# A local build leaves the headshot-runtime submodule on that project's tip, and Cargo.lock at its
# dependencies; the release sets both below.
$changes = @(& git status --porcelain | Where-Object { $_ -notmatch '^.[ M] (headshot-runtime|Cargo\.lock)$' })
if ($LASTEXITCODE -ne 0) { Fail "git status failed" }
if ($changes) { Fail "the working tree has uncommitted changes:`n$($changes -join "`n")" }
& git diff --cached --quiet
if ($LASTEXITCODE -ne 0) { Fail "there are staged changes: commit them, or git restore --staged ." }
if (Test-GitTagExists -Tag $tag) { Fail "tag $tag already exists" }

# A main that origin has moved past would be tested, built, committed and tagged before the
# push was refused, and the tag would then sit on a commit that never lands.
Invoke-Git fetch origin main
& git merge-base --is-ancestor origin/main HEAD
if ($LASTEXITCODE -ne 0) { Fail "origin/main has commits this main does not: rebase onto it first" }

& git check-ignore -q .lab/x
if ($LASTEXITCODE -ne 0) { Fail ".lab/ is not in .gitignore" }
if (& git ls-files .lab) { Fail "files under .lab are tracked, so nothing is pushed" }

# Keeps the tests and the build below on that release, where they would move to the tip.
$env:HEADSTART_RUNTIME = "pinned"
& node scripts/headshot-runtime.mjs latest
if ($LASTEXITCODE -ne 0) { Fail "a release carries only a released headshot-runtime." }

Write-Host "Releasing $currentVersion -> $Version" -ForegroundColor Cyan

Write-Host "Running the full test suite..." -ForegroundColor Cyan
try {
    Invoke-ReleaseTestSuite -ProjectRoot $root
} catch {
    Fail "$($_.Exception.Message). Nothing was changed."
}

if (& git status --porcelain '--' headshot-runtime Cargo.lock) {
    $runtimeTag = & git -C headshot-runtime describe --tags --exact-match
    if ($LASTEXITCODE -ne 0) { Fail "the headshot-runtime submodule is not on a release tag" }
    Invoke-Git commit --quiet -m "chore: pin headshot-runtime to $runtimeTag" '--' headshot-runtime Cargo.lock
}
& pixi run headshot-runtime-released
if ($LASTEXITCODE -ne 0) { Fail "a release carries only a released headshot-runtime." }

# Before the version files: when this throws (no commit since the last tag), the tree is still clean.
Write-Host "Writing the CHANGELOG entry..." -ForegroundColor Cyan
try {
    New-ChangelogFromCommits `
        -ChangelogPath (Join-Path $root "CHANGELOG.md") `
        -Version $Version `
        -ArtifactPaths @("src", "src-tauri", "crates", "native", "managed", "cameraunlock-core", "headshot-runtime") `
        -Maintenance:$Force | Out-Null
} catch {
    Fail "$($_.Exception.Message) Nothing to release; -Force writes a maintenance entry."
}

foreach ($file in $versionFiles.Keys) {
    $path = Join-Path $root $file
    $text = [System.IO.File]::ReadAllText($path)
    $text = [regex]::Replace($text, $versionFiles[$file], "`${1}$Version`${3}")
    [System.IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding $false))
}

Write-Host "Building $Version..." -ForegroundColor Cyan
& pixi run build
if ($LASTEXITCODE -ne 0) { Fail "pixi run build failed with the version files and CHANGELOG.md edited; fix it or put them back" }

$released = @("CHANGELOG.md", "Cargo.lock") + @($versionFiles.Keys)
Invoke-Git add '--' @released
Invoke-Git commit -m "Release $tag"
Invoke-Git tag -a $tag -m "Release $tag"
try {
    Invoke-Git push --atomic origin main $tag
} catch {
    Fail "$($_.Exception.Message). Nothing was pushed; the commit and tag $tag exist here. Once the cause is fixed: git push --atomic origin main $tag"
}

Write-Host "Pushed $tag. The Release workflow builds it and publishes it as a pre-release: https://github.com/itsloopyo/headstart/releases/tag/$tag" -ForegroundColor Green
Write-Host "No player gets it until you promote it. Turn on Test updates in HeadStart's Settings to be offered it, try it, then: pixi run promote $tag" -ForegroundColor Green

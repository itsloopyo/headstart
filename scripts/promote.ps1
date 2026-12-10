#Requires -Version 5.1
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# pixi run promote vX.Y.Z: starts the Promote workflow (.github/workflows/promote.yml) for a tried
# pre-release and follows it to the end. Once it succeeds the release is the latest, installed
# copies update to it and Discord has been told.
#
# pixi run promote content-X.Y.Z-rN does the same for a content release, which never becomes the
# latest and is not announced: every installed HeadStart X.Y.Z downloads it.
param([Parameter(Mandatory, Position = 0)][string]$Tag)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ($Tag -notmatch '^(v\d+\.\d+\.\d+|content-\d+\.\d+\.\d+-r[1-9]\d*)$') { throw "'$Tag' is not vX.Y.Z or content-X.Y.Z-rN" }
$content = $Tag -like 'content-*'
$repo = 'itsloopyo/headstart'
$runsPage = "https://github.com/$repo/actions/workflows/promote.yml"

function Get-PromoteRuns {
    $runs = gh run list --repo $repo --workflow promote.yml --event workflow_dispatch --limit 50 --json databaseId,createdAt,displayTitle,conclusion | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0) { throw "Could not list the Promote workflow's runs" }
    return @($runs | Where-Object { $_.displayTitle -eq "Promote $Tag" })
}

$release = gh release view $Tag --repo $repo --json isPrerelease | ConvertFrom-Json
if ($LASTEXITCODE -ne 0) { throw "$repo has no release ${Tag}: the $(if ($content) { 'Content' } else { 'Release' }) workflow publishes one once $Tag is pushed and builds" }
if (-not $release.isPrerelease) {
    $latest = gh release view --repo $repo --json tagName | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0) { throw "Could not read $repo's latest release" }
    if (-not $content -and $latest.tagName -ne $Tag) { throw "$Tag is a full release and not the latest ($($latest.tagName) is), so it cannot be promoted" }
    # A Promote run that succeeded has already announced a version, and a second would post again.
    $done = @(Get-PromoteRuns | Where-Object { $_.conclusion -eq 'success' })
    if ($done.Count -gt 0) {
        Write-Host "$Tag is already promoted: https://github.com/$repo/actions/runs/$($done[0].databaseId)" -ForegroundColor Green
        return
    }
    Write-Host "$Tag is a full release, and no Promote run for it succeeded. Running Promote again finishes what the failed run left."
}

# A minute of slack for a clock here that runs ahead of GitHub's.
$asked = [DateTime]::UtcNow.AddMinutes(-1)
gh workflow run promote.yml --repo $repo --ref main -f "tag=$Tag"
if ($LASTEXITCODE -ne 0) { throw "Could not start the Promote workflow" }

$run = $null
for ($i = 0; $i -lt 30 -and -not $run; $i++) {
    Start-Sleep -Seconds 2
    $run = Get-PromoteRuns | Where-Object { [DateTimeOffset]::Parse($_.createdAt).UtcDateTime -ge $asked -and -not $_.conclusion } | Select-Object -First 1
}
if (-not $run) { throw "The Promote run for $Tag did not appear within a minute: see $runsPage" }

gh run watch $run.databaseId --repo $repo --exit-status
if ($LASTEXITCODE -ne 0) { throw "Following the Promote run for $Tag ended with an error. Its page says whether the run failed or GitHub's API did: https://github.com/$repo/actions/runs/$($run.databaseId). A failed run is fixed by what its log names, then pixi run promote $Tag again." }
if ($content) {
    Write-Host "$Tag is promoted: every installed HeadStart of that version downloads it." -ForegroundColor Green
    return
}
Write-Host "$Tag is HeadStart's latest release, installed copies are offered it, and Discord has the announcement." -ForegroundColor Green

# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# For the release workflow, once the pre-release is out: has the catalog name it in `preview`, for a
# copy of HeadStart with Test updates on, and waits until the catalog that HeadStart fetches does.
param(
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$Token
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repo = 'itsloopyo/cameraunlock-catalog'
$headers = @{ Authorization = "Bearer $Token"; Accept = 'application/vnd.github+json' }
Invoke-RestMethod -Method Post -Uri "https://api.github.com/repos/$repo/actions/workflows/pin.yml/dispatches" -Headers $headers -ContentType 'application/json' -Body '{"ref":"main"}' | Out-Null
Write-Host "Asked the catalog to name HeadStart $Version for testing; waiting for it to be served..."

# GitHub Pages can serve a file for ten minutes after it has changed.
$deadline = [DateTime]::UtcNow.AddMinutes(20)
$problem = $null
while ([DateTime]::UtcNow -lt $deadline) {
    Start-Sleep -Seconds 15
    # A fetch that fails is asked again: the release is out, so this job cannot be run again.
    try {
        $served = [Text.Encoding]::UTF8.GetString((Invoke-WebRequest -Uri 'https://catalog.cameraunlock.com/catalog.signed').RawContentStream.ToArray())
        $catalog = $served.Substring($served.IndexOf("`n") + 1) | ConvertFrom-Json -AsHashtable
        $problem = $null
    } catch {
        $problem = $_.Exception.Message
        continue
    }
    # It may have been promoted, or a newer one released, in the meantime.
    $named = @($catalog['app'])
    if ($catalog.ContainsKey('preview')) { $named += $catalog['preview']['app'] }
    if ($named | Where-Object { [version]$_['version'] -ge [version]$Version }) {
        Write-Host "The catalog names HeadStart $Version."
        return
    }
}
Write-Host "::error::The release is out, but the catalog does not name HeadStart $Version for testing$(if ($problem) { " (the last fetch failed: $problem)" }). Its Pin workflow's log says why: https://github.com/$repo/actions/workflows/pin.yml. Once that is fixed: gh workflow run pin.yml --repo $repo --ref main"
exit 1

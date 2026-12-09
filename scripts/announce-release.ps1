# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Posts a published Headstart release to Discord through the DISCORD_RELEASE_WEBHOOK webhook,
# with the release's own notes read back from GitHub. The release workflow runs it once the
# catalog names the release, so installed copies can update by the time the post is seen; the
# Announce workflow runs it by hand for a release that went out without one. Each run posts, so
# a release run by hand twice is announced twice.

param(
    [Parameter(Mandatory)][string]$Tag,
    [Parameter(Mandatory)][string]$Repo
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if (-not $env:DISCORD_RELEASE_WEBHOOK) {
    throw "DISCORD_RELEASE_WEBHOOK is not set, so $Tag was not announced. Set it with 'gh secret set DISCORD_RELEASE_WEBHOOK --repo $Repo' and run the Announce workflow for $Tag."
}
if (-not $env:GH_TOKEN) { throw 'GH_TOKEN is not set, so the release notes could not be read' }

# Only a published release is found by its tag; a draft or a tag with no release yet is a 404.
$release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/tags/$([Uri]::EscapeDataString($Tag))" -Headers @{ Authorization = "Bearer $env:GH_TOKEN"; Accept = 'application/vnd.github+json' }
$url = $release.html_url
$description = "A new release of **HeadStart** is out.`n`n**[Download HeadStart $Tag]($url)**"
$notes = if ($release.body) { ($release.body -replace "`r`n", "`n").Trim() } else { '' }
if ($notes) {
    # Discord refuses an embed whose description is over 4096 characters. The link goes first
    # so a cut never takes it.
    $room = 4000 - $description.Length
    if ($notes.Length -gt $room) {
        $more = "`n[Full release notes]($url)"
        $notes = $notes.Substring(0, $room - $more.Length)
        $lastLine = $notes.LastIndexOf("`n")
        if ($lastLine -gt 0) { $notes = $notes.Substring(0, $lastLine) }
        $notes += $more
    }
    $description += "`n`n$notes"
}
$payload = @{
    username = 'HeadStart Releases'
    embeds   = @(@{
        title       = "HeadStart $Tag"
        url         = $url
        description = $description
        color       = 5814783
    })
} | ConvertTo-Json -Depth 5
Invoke-RestMethod -Uri $env:DISCORD_RELEASE_WEBHOOK -Method Post -ContentType 'application/json' -Body ([Text.Encoding]::UTF8.GetBytes($payload))
Write-Host "Announced $Tag to Discord."

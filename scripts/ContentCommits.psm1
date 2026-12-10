# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Each commit of <Range> that <Landed> has neither itself nor as the source of a `cherry-pick -x`,
# as "<hash> <subject>". A content release (docs/updates.md) carries only commits that the next
# version of HeadStart will have too: otherwise updating to it would undo them.
function Get-UnlandedCommit {
    param(
        [Parameter(Mandatory)][string]$Checkout,
        [Parameter(Mandatory)][string]$Range,
        [Parameter(Mandatory)][string]$Landed
    )

    # git says on stderr that a commit is not there, which 'Stop' makes an error under Windows PowerShell.
    $ErrorActionPreference = 'Continue'
    $commits = @(& git -C $Checkout rev-list $Range)
    if ($LASTEXITCODE -ne 0) { throw "git rev-list $Range failed in $Checkout" }
    foreach ($commit in $commits) {
        $body = (& git -C $Checkout log -1 --format=%B $commit) -join "`n"
        $sources = @([regex]::Matches($body, '\(cherry picked from commit ([0-9a-f]{40})\)') | ForEach-Object { $_.Groups[1].Value })
        $there = $false
        foreach ($one in @($commit) + $sources) {
            # cat-file: a source only its author ever had is not in <Checkout> at all.
            & git -C $Checkout cat-file -e "$one^{commit}" 2>$null
            if ($LASTEXITCODE -ne 0) { continue }
            & git -C $Checkout merge-base --is-ancestor $one $Landed
            if ($LASTEXITCODE -eq 0) { $there = $true; break }
            if ($LASTEXITCODE -ne 1) { throw "git merge-base --is-ancestor $one $Landed failed in $Checkout ($LASTEXITCODE)" }
        }
        if (-not $there) { & git -C $Checkout log -1 --format='%h %s' $commit }
    }
}

Export-ModuleMember -Function Get-UnlandedCommit

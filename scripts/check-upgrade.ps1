# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Installs <Repo>'s latest release, which is what players have, then installs <Installer> over it
# as HeadStart's self-update does (src-tauri/src/update/windows.rs runs it with /UPDATE, and /S
# when HeadStart is hidden), and checks the result: the new version installed where the old one
# was, registered there for the next update, nothing half moved left behind, a game settings file
# from the old backend\ carried over, and every other file the same as a fresh install of
# <Installer>. Then it runs <Installer> over the latest release the way double-clicking it does, and
# checks that the old uninstaller did not run, since that deletes the downloaded webcam tracker.
# The installs register HeadStart for the current user, so this runs only on a CI runner.
param(
    [Parameter(Mandatory)][string]$Repo,
    [Parameter(Mandatory)][string]$Installer,
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$Work
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ($env:GITHUB_ACTIONS -ne 'true') {
    throw "This installs HeadStart for the current user, replacing the registration of any copy installed here. It runs only on a CI runner."
}
if (Test-Path -LiteralPath $Work) { throw "$Work exists; the check needs a new folder" }
New-Item -ItemType Directory -Path $Work | Out-Null

function Install-Headstart([string]$Exe, [string]$Arguments) {
    $run = Start-Process -FilePath $Exe -ArgumentList $Arguments -Wait -PassThru
    if ($run.ExitCode -ne 0) { throw "$(Split-Path -Leaf $Exe) $Arguments exited $($run.ExitCode)" }
}

function Get-Tree([string]$Root) {
    $tree = @{}
    foreach ($file in Get-ChildItem -LiteralPath $Root -Recurse -File) {
        $tree[$file.FullName.Substring($Root.Length + 1)] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    }
    return $tree
}

$latest = gh api "repos/$Repo/releases/latest" | ConvertFrom-Json
if ($LASTEXITCODE -ne 0) { throw "Could not read $Repo's latest release" }
$oldAsset = @($latest.assets | Where-Object { $_.name -like '*-setup.exe' })
if ($oldAsset.Count -ne 1) { throw "$Repo's latest release $($latest.tag_name) has $($oldAsset.Count) *-setup.exe assets, not one" }
$oldInstaller = Join-Path $Work $oldAsset[0].name
gh release download $latest.tag_name --repo $Repo --pattern $oldAsset[0].name --dir $Work
if ($LASTEXITCODE -ne 0) { throw "Could not download $($oldAsset[0].name) from $($latest.tag_name)" }
Write-Host "Installing $($latest.tag_name), the latest release"

# The registered folder is where an update installs, and HeadStart finds itself installed by it.
$registration = 'HKCU:\Software\itsloopyo\Headstart'
Install-Headstart $oldInstaller '/S /NS'
$installed = (Get-Item -LiteralPath $registration).GetValue('')
if (-not $installed -or -not (Test-Path -LiteralPath (Join-Path $installed 'headstart.exe'))) {
    throw "$($latest.tag_name) installed no headstart.exe in the folder it registered ($installed)"
}

# A game settings file an earlier build kept in backend\<name>\, which an install carries into the
# backends the new build still has (installer-hooks.nsh).
$backend = Get-ChildItem -LiteralPath (Join-Path $installed 'backend') -Directory | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'manifest.toml') } | Select-Object -First 1
if (-not $backend) { throw "$($latest.tag_name) installed no backend with a manifest.toml under $installed\backend" }
$settings = "backend\$($backend.Name)\UniversalHeadTracking.upgrade-check.ini"
$settingsText = "[Check]`r`nFrom = $($latest.tag_name)`r`n"
[IO.File]::WriteAllText((Join-Path $installed $settings), $settingsText)

Write-Host "Installing $Version over it as an update"
Install-Headstart $Installer '/S /UPDATE'

$problems = [Collections.Generic.List[string]]::new()
if ((Get-Item -LiteralPath $registration).GetValue('') -ne $installed) {
    $problems.Add("the registered folder is $((Get-Item -LiteralPath $registration).GetValue('')), not $installed")
}
$exeVersion = (Get-Item -LiteralPath (Join-Path $installed 'headstart.exe')).VersionInfo.ProductVersion
if ($exeVersion -ne $Version) { $problems.Add("headstart.exe is version $exeVersion, not $Version") }
$cliOut = & (Join-Path $installed 'headstart-cli.exe') version --json
$cliExit = $LASTEXITCODE
$cliVersion = try { ($cliOut | ConvertFrom-Json).version } catch { $null }
if ($cliExit -ne 0 -or $cliVersion -ne $Version) { $problems.Add("headstart-cli version --json exited $cliExit and printed '$cliOut', not version $Version") }
foreach ($left in Get-ChildItem -LiteralPath $installed -Directory | Where-Object { $_.Name -like 'backend.*' }) {
    $problems.Add("$($left.Name) was left beside backend, which HeadStart reads as an install that stopped part way")
}
$carried = Join-Path $installed $settings
if (-not (Test-Path -LiteralPath $carried)) {
    $problems.Add("$settings was not carried over")
} elseif ([IO.File]::ReadAllText($carried) -ne $settingsText) {
    $problems.Add("$settings changed when it was carried over")
}

$upgraded = Get-Tree $installed
$upgraded.Remove($settings)
$fresh = Join-Path $Work 'fresh'
Install-Headstart $Installer "/S /NS /D=$fresh"
$expected = Get-Tree $fresh
foreach ($path in $expected.Keys) {
    if (-not $upgraded.ContainsKey($path)) { $problems.Add("$path is missing after the update") }
    elseif ($upgraded[$path] -ne $expected[$path]) { $problems.Add("$path differs from a fresh install") }
}
foreach ($path in $upgraded.Keys | Where-Object { -not $expected.ContainsKey($_) }) {
    $problems.Add("$path is left from $($latest.tag_name); a fresh install has no such file")
}

if ($problems.Count -gt 0) {
    throw "Updating $($latest.tag_name) to $Version went wrong:`n$($problems -join "`n")"
}
Write-Host "Running $Version by hand over $($latest.tag_name)"
Install-Headstart $oldInstaller '/S /NS'
$installed = (Get-Item -LiteralPath $registration).GetValue('')
# The uninstaller deletes this whole key, and nothing else deletes the value.
$uninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\HeadStart'
Set-ItemProperty -LiteralPath $uninstallKey -Name UpgradeCheck -Value kept
$byHand = Start-Process -FilePath $Installer -PassThru
$null = $byHand.Handle
if (-not $byHand.WaitForExit(180000)) { throw "$Version run by hand over $($latest.tag_name) was still waiting after 3 minutes; it must update without a question" }
if ($byHand.ExitCode -ne 0) { throw "$Version run by hand over $($latest.tag_name) exited $($byHand.ExitCode)" }
$exeVersion = (Get-Item -LiteralPath (Join-Path $installed 'headstart.exe')).VersionInfo.ProductVersion
if ($exeVersion -ne $Version) { throw "$Version run by hand over $($latest.tag_name) left headstart.exe at version $exeVersion" }
if ((Get-Item -LiteralPath $uninstallKey).GetValue('UpgradeCheck') -ne 'kept') { throw "$Version run by hand over $($latest.tag_name) ran the old uninstaller, which deletes the webcam tracker" }
Write-Host "Run by hand it updates $($latest.tag_name) in place"

Write-Host "Updating $($latest.tag_name) to $Version gives the same $($expected.Count) files as a fresh install, in the registered folder, with the game settings file carried over"

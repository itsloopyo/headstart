# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Installs a Windows installer silently into a new folder and checks what it put there. If
# CODE_SIGNING is on, every exe and DLL, uninstall.exe included, must carry a valid signature from
# the installer's own certificate. makensis carries on when the uninstaller's sign command fails, so only an install
# shows whether the uninstaller was signed. The install registers Headstart for the current user,
# so this runs only on a CI runner.
param(
    [Parameter(Mandatory)][string]$Installer,
    [Parameter(Mandatory)][string]$Into
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ($env:GITHUB_ACTIONS -ne 'true') {
    throw "This installs Headstart for the current user, replacing the registration of any copy installed here. It runs only on a CI runner."
}
if (Test-Path -LiteralPath $Into) { throw "$Into exists; the install needs a new folder" }

$own = Get-AuthenticodeSignature -LiteralPath $Installer
$signing = $env:CODE_SIGNING -eq 'on'
if ($signing -and $own.Status -ne 'Valid') { throw "$Installer is not signed: $($own.Status) $($own.StatusMessage)" }

# NSIS reads /D= raw to the end of the command line, so it is last and unquoted.
$install = Start-Process -FilePath $Installer -ArgumentList "/S /NS /D=$Into" -Wait -PassThru
if ($install.ExitCode -ne 0) { throw "The silent install of $Installer exited $($install.ExitCode)" }
if (-not (Test-Path -LiteralPath (Join-Path $Into 'uninstall.exe'))) { throw "The install put no uninstall.exe in $Into" }

if (Test-Path -LiteralPath (Join-Path $Into 'webcam')) { throw "$Installer carries the webcam tracker's files: it was not made by 'pixi run release-bundles'" }
$carries = Test-Path -LiteralPath (Join-Path $Into 'webcam.pack')
if ($carries -eq ($Installer -like '*-updater-only.exe')) { throw "$Installer $(if ($carries) { 'carries' } else { 'does not carry' }) the webcam tracker's pack: only the full installer does" }

$files = @(Get-ChildItem -LiteralPath $Into -Recurse -File | Where-Object { $_.Extension -in '.exe', '.dll' })
$bad = [Collections.Generic.List[string]]::new()
foreach ($file in $(if ($signing) { $files } else { @() })) {
    $signature = Get-AuthenticodeSignature -LiteralPath $file.FullName
    if ($signature.Status -ne 'Valid') {
        $bad.Add("$($file.FullName): $($signature.Status) $($signature.StatusMessage)")
    } elseif ($signature.SignerCertificate.Thumbprint -ne $own.SignerCertificate.Thumbprint) {
        $bad.Add("$($file.FullName): signed by $($signature.SignerCertificate.Subject), not $($own.SignerCertificate.Subject)")
    }
}
if ($bad.Count -gt 0) { throw "$($bad.Count) of $($files.Count) installed exes and DLLs are not signed as the installer is:`n$($bad -join "`n")" }
# headstart-cli sets HeadStart Camera up only from the DLL it was built with, which signing must not change.
$cli = Join-Path $Into 'headstart-cli.exe'
foreach ($command in 'camera-install', 'camera-remove') {
    & $cli $command
    if ($LASTEXITCODE -ne 0) { throw "The installed headstart-cli.exe $command exited $LASTEXITCODE" }
}
if ($signing) { Write-Host "All $($files.Count) installed exes and DLLs, uninstall.exe included, are signed by $($own.SignerCertificate.Subject)" }
else { Write-Host "$($files.Count) installed exes and DLLs, uninstall.exe included. Signing is off, so signatures were not checked." }

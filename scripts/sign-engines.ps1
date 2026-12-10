# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Signs each engine a content release packs that is not signed already (scripts/sign-windows.ps1).
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$env:PSModulePath = Join-Path $PSHOME 'Modules'
$files = @(node (Join-Path $PSScriptRoot 'content-release.mjs') engine-files)
if ($LASTEXITCODE -ne 0) { throw "Could not list the engines" }
foreach ($file in $files) {
    if ((Get-AuthenticodeSignature -LiteralPath $file).Status -eq 'Valid') { continue }
    & (Join-Path $PSScriptRoot 'sign-windows.ps1') -File $file
}

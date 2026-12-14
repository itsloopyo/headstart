# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Authenticode signs one file with SSL.com's eSigner. Tauri runs it for every exe and DLL the
# installer carries that is not signed already, for the uninstaller and for the installer
# (bundle.windows.signCommand in src-tauri/tauri.windows-signing.conf.json, which only
# `pixi run release-bundles` merges in). The credentials come from the environment, where the
# release workflow puts them. Nothing is signed unless CODE_SIGNING is on.
param([Parameter(Mandatory)][string]$File)

$ErrorActionPreference = 'Stop'

# Started under PowerShell 7, as a workflow's pwsh step is, Windows PowerShell inherits its module
# path and fails to load PowerShell 7's copy of the module that has Get-AuthenticodeSignature.
$env:PSModulePath = Join-Path $PSHOME 'Modules'

if ($env:CODE_SIGNING -ne 'on') { throw "Signing is off, as SSL.com bills for every signature. $File was not signed. The repository variable CODE_SIGNING turns it on." }

foreach ($name in 'ESIGNER_USERNAME', 'ESIGNER_PASSWORD', 'ESIGNER_CREDENTIAL_ID', 'ESIGNER_TOTP_SECRET') {
    if (-not [Environment]::GetEnvironmentVariable($name)) { throw "$name is not set, so $File cannot be signed" }
}

$tool = Join-Path (Split-Path -Parent $PSScriptRoot) 'vendor\codesigntool'
$java = Join-Path $tool 'jdk-11.0.2\bin\java.exe'
$jar = @(Get-ChildItem (Join-Path $tool 'jar\code_sign_tool-*.jar'))
if (-not (Test-Path $java) -or $jar.Count -ne 1) { throw "$tool is not CodeSignTool as fetched: pixi run fetch-codesigntool" }
$env:CODE_SIGN_TOOL_PATH = $tool

# makensis hands over the uninstaller as a temporary nst*.tmp file. CodeSignTool chooses how to
# sign by the extension, refuses .tmp ("Unsupported file format for signing - tmp") and still
# exits 0, and makensis ignores what the command returns. The uninstaller is an exe, so a copy
# named .exe is signed instead.
$target = $File
if ([IO.Path]::GetExtension($File) -eq '.tmp') {
    $target = "$File.exe"
    Copy-Item -LiteralPath $File -Destination $target -Force
}

# What CodeSignTool.bat runs, without the batch file: cmd would read an &, |, ^, % or ) in a
# credential as its own syntax, and print the pieces.
& $java -jar $jar[0].FullName sign `
    "-username=$env:ESIGNER_USERNAME" `
    "-password=$env:ESIGNER_PASSWORD" `
    "-credential_id=$env:ESIGNER_CREDENTIAL_ID" `
    "-totp_secret=$env:ESIGNER_TOTP_SECRET" `
    "-input_file_path=$target" `
    -override
if ($LASTEXITCODE -ne 0) { throw "CodeSignTool failed for $File (exit $LASTEXITCODE)" }

$signature = Get-AuthenticodeSignature -LiteralPath $target
if ($signature.Status -ne 'Valid') { throw "$File is not signed after CodeSignTool ran: $($signature.Status) $($signature.StatusMessage)" }
if ($target -ne $File) { Move-Item -LiteralPath $target -Destination $File -Force }

# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Configures or builds the native backends for one architecture in native/build/<arch>, with
# Ninja and ccache inside the Visual Studio developer environment for that architecture.
# Ninja finds MSVC only through that environment (cl.exe on PATH, INCLUDE and LIB), which the
# Visual Studio generator found by itself.
#   native.ps1 x64 configure
#   native.ps1 x86 build [target]

param(
    [Parameter(Mandatory)][ValidateSet('x64', 'x86')][string]$Arch,
    [Parameter(Mandatory)][ValidateSet('configure', 'build')][string]$Step,
    [string]$Target
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repo = Split-Path -Parent $PSScriptRoot
$dir = Join-Path $repo "native\build\$Arch"
$generator = 'Ninja Multi-Config'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) {
    throw "No vswhere at $vswhere. The native backends build with Visual Studio's C++ tools (MSVC), which the Visual Studio Installer installs."
}
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) {
    throw 'vswhere found no Visual Studio with the C++ x64/x86 build tools (Microsoft.VisualStudio.Component.VC.Tools.x86.x64).'
}
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvarsall.bat'
$vcArch = @{ x64 = 'x64'; x86 = 'x64_x86' }[$Arch]
# vcvarsall runs vswhere by name.
$env:PATH = (Split-Path -Parent $vswhere) + ';' + $env:PATH
$env_lines = cmd /c "`"$vcvars`" $vcArch >nul && set"
if ($LASTEXITCODE -ne 0) { throw "$vcvars $vcArch failed with exit code $LASTEXITCODE." }
# vcvarsall also sets Platform, which dotnet build reads as the build platform: the Unity
# backend's managed host would land in bin\x64\Release, not the bin\Release its CMake copies.
foreach ($line in $env_lines) {
    $eq = $line.IndexOf('=')
    if ($eq -gt 0 -and $line.Substring(0, $eq) -ne 'Platform') {
        [Environment]::SetEnvironmentVariable($line.Substring(0, $eq), $line.Substring($eq + 1))
    }
}

# A tree configured by another generator, for a cl.exe this environment no longer gives
# (Visual Studio updated its tools), or with another HEADSTART_PRERELEASE
# or HEADSTART_NO_PRERELEASE (native/common/prerelease.cmake), is configured again from scratch. The build checks too,
# since pixi runs the configure step only when CMakeCache.txt is missing or has changed.
$cache = Join-Path $dir 'CMakeCache.txt'
function Get-Cached([string]$name) {
    $line = Select-String -Path $cache -Pattern "^$([regex]::Escape($name)):\w+=(.*)$" | Select-Object -First 1
    if ($line) { $line.Matches[0].Groups[1].Value } else { $null }
}
$prerelease = if (Test-Path Env:HEADSTART_NO_PRERELEASE) { 'none' } else { "$env:HEADSTART_PRERELEASE" }
$stale = $null
if (Test-Path $cache) {
    $cl = (Get-Command cl.exe).Source
    $cachedGenerator = Get-Cached 'CMAKE_GENERATOR'
    $cachedCl = Get-Cached 'CMAKE_CXX_COMPILER'
    if ($cachedGenerator -ne $generator) {
        $stale = "configured by '$cachedGenerator', not '$generator'"
    } elseif (-not $cachedCl -or [IO.Path]::GetFullPath($cachedCl) -ne [IO.Path]::GetFullPath($cl)) {
        $stale = "configured for $cachedCl, and this environment's cl.exe is $cl"
    } elseif ("$(Get-Cached 'UHT_PRERELEASE_ENV')" -ne $prerelease) {
        $stale = "configured with HEADSTART_PRERELEASE '$(Get-Cached 'UHT_PRERELEASE_ENV')', and it is now '$prerelease'"
    }
}
if ($stale) {
    Remove-Item -Force $cache
    Remove-Item -Recurse -Force (Join-Path $dir 'CMakeFiles')
    Write-Host "native/build/${Arch}: $stale; removed its CMakeCache.txt and CMakeFiles to configure it again."
}

if ($Step -eq 'configure' -or -not (Test-Path $cache)) {
    & cmake -S (Join-Path $repo 'native') -B $dir -G $generator `
        -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl `
        -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
if ($Step -eq 'build') {
    if ($Target) {
        & cmake --build $dir --config Release --target $Target
    } else {
        & cmake --build $dir --config Release
    }
}
exit $LASTEXITCODE

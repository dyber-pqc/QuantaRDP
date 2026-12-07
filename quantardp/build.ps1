# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Dyber, Inc.
<#
.SYNOPSIS
  Build QuantaRDP (FreeRDP SDL3 client + launcher) for Windows x64.

.EXAMPLE
  .\quantardp\build.ps1             # configure + build + stage into build\quantardp\stage
  .\quantardp\build.ps1 -Package    # ...and produce the MSI with CPack/WiX
  .\quantardp\build.ps1 -Clean      # wipe the build directory first

  VCPKG_ROOT must point to a bootstrapped vcpkg checkout (defaults to ~\vcpkg).
#>
[CmdletBinding()]
param(
    [string]$BuildDir,
    [string]$VcpkgRoot,
    [ValidateSet('Release', 'RelWithDebInfo', 'Debug')]
    [string]$Config = 'Release',
    [switch]$Package,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path   # PSScriptRoot is empty in param defaults on PS 5.1
$SourceDir = (Resolve-Path (Join-Path $ScriptDir '..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $SourceDir 'build\quantardp' }
if (-not $VcpkgRoot) { $VcpkgRoot = if ($env:VCPKG_ROOT) { $env:VCPKG_ROOT } else { Join-Path $env:USERPROFILE 'vcpkg' } }

function Enter-MsvcEnvironment {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) { return }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found - install Visual Studio 2022 Build Tools (C++ workload).' }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'No Visual Studio installation with the C++ x64 toolset was found.' }
    Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
}

Enter-MsvcEnvironment

if (-not (Test-Path (Join-Path $VcpkgRoot 'vcpkg.exe'))) { throw "vcpkg not found at $VcpkgRoot (set VCPKG_ROOT)." }
if ($Clean -and (Test-Path $BuildDir)) { Remove-Item -Recurse -Force $BuildDir }

$stage = Join-Path $BuildDir 'stage'
$cmakeArgs = @(
    '-S', $SourceDir, '-B', $BuildDir, '-G', 'Ninja',
    '-C', (Join-Path $ScriptDir 'preload.cmake'),
    "-DCMAKE_BUILD_TYPE=$Config",
    "-DCMAKE_TOOLCHAIN_FILE=$VcpkgRoot\scripts\buildsystems\vcpkg.cmake",
    "-DVCPKG_MANIFEST_DIR=$ScriptDir",
    "-DVCPKG_INSTALLED_DIR=$BuildDir\vcpkg_installed",
    '-DVCPKG_TARGET_TRIPLET=x64-windows-static',
    "-DCMAKE_INSTALL_PREFIX=$stage"
)

Write-Host "==> Configuring ($Config)" -ForegroundColor Cyan
cmake @cmakeArgs
if ($LASTEXITCODE) { throw "CMake configure failed ($LASTEXITCODE)" }

Write-Host '==> Building' -ForegroundColor Cyan
cmake --build $BuildDir --config $Config
if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)" }

Write-Host "==> Staging to $stage" -ForegroundColor Cyan
cmake --install $BuildDir --config $Config --component client
if ($LASTEXITCODE) { throw "Install failed ($LASTEXITCODE)" }

if ($Package) {
    Write-Host '==> Packaging MSI' -ForegroundColor Cyan
    Push-Location $BuildDir
    try {
        cpack -G WIX -C $Config
        if ($LASTEXITCODE) { throw "CPack failed ($LASTEXITCODE)" }
    } finally { Pop-Location }
}

Write-Host '==> Done' -ForegroundColor Green

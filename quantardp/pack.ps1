# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Dyber, Inc.
#
# QuantaRDP - build the package (Chocolatey-format .nupkg that embeds the MSI).
#   .\quantardp\pack.ps1 -Msi build\quantardp\QuantaRDP-3.34.2-x64.msi -Version 3.34.2
# Output: <OutDir>\quantardp.<version>.nupkg. Needs the .NET SDK (dotnet pack).
param(
    [Parameter(Mandatory)] [string]$Msi,
    [Parameter(Mandatory)] [string]$Version,
    [string]$OutDir = (Join-Path $PSScriptRoot '..\build\quantardp\package')
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$msiItem = Get-Item $Msi

$stage = Join-Path ([IO.Path]::GetTempPath()) ("quantardp-pack-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force (Join-Path $stage 'tools') | Out-Null
try {
    Copy-Item (Join-Path $PSScriptRoot 'package\quantardp.nuspec') $stage
    Copy-Item (Join-Path $PSScriptRoot 'package\README.md') $stage
    Copy-Item (Join-Path $PSScriptRoot 'package\tools\*') (Join-Path $stage 'tools')
    Copy-Item (Join-Path $root 'client\QuantaRDP\res\dyber-logo-256.png') (Join-Path $stage 'icon.png')
    Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stage 'tools\LICENSE.txt')
    Copy-Item $msiItem.FullName (Join-Path $stage 'tools')

    # dotnet pack only packs projects; this one contributes nothing but the nuspec.
    @'
<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>netstandard2.0</TargetFramework>
    <IncludeBuildOutput>false</IncludeBuildOutput>
    <NoWarn>$(NoWarn);NU5100;NU5110;NU5111;NU5128</NoWarn>
    <NuspecFile>quantardp.nuspec</NuspecFile>
    <NuspecBasePath>.</NuspecBasePath>
  </PropertyGroup>
</Project>
'@ | Set-Content (Join-Path $stage 'pack.csproj') -Encoding utf8

    New-Item -ItemType Directory -Force $OutDir | Out-Null
    $out = (Resolve-Path $OutDir).Path
    dotnet pack (Join-Path $stage 'pack.csproj') -c Release -o $out --nologo "-p:NuspecProperties=version=$Version" "-p:PackageVersion=$Version"
    if ($LASTEXITCODE) { throw "dotnet pack failed ($LASTEXITCODE)" }
    $pkg = Join-Path $out "quantardp.$Version.nupkg"
    if (-not (Test-Path $pkg)) { throw "package not produced: $pkg" }
    Write-Host "==> $pkg"
}
finally {
    Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
}

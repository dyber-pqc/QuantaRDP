# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Dyber, Inc.
# Installs the QuantaRDP MSI shipped inside this package. Uninstall uses Chocolatey's
# automatic uninstaller (the MSI's Add/Remove Programs entry).
$ErrorActionPreference = 'Stop'
$toolsDir = Split-Path -Parent $MyInvocation.MyCommand.Definition
$msi = Get-ChildItem -Path $toolsDir -Filter 'QuantaRDP-*-x64.msi' | Select-Object -First 1
if (-not $msi) { throw "QuantaRDP MSI not found in $toolsDir" }

$log = Join-Path $env:TEMP "$($env:ChocolateyPackageName).$($env:ChocolateyPackageVersion).MsiInstall.log"
$packageArgs = @{
  packageName    = $env:ChocolateyPackageName
  fileType       = 'msi'
  file64         = $msi.FullName
  silentArgs     = "/qn /norestart /l*v `"$log`""
  validExitCodes = @(0, 3010, 1641)
}
Install-ChocolateyInstallPackage @packageArgs

# The installed product does not need the package's copy of the MSI.
Remove-Item -Path $msi.FullName -Force -ErrorAction SilentlyContinue

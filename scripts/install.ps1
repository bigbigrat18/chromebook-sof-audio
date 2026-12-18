# SPDX-License-Identifier: BSD-3-Clause
# Installs the test-signed OpenSOF Audio driver package from this folder.
# Run from an elevated PowerShell:
#   powershell -ExecutionPolicy Bypass -File .\install.ps1

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Error "Run this from an Administrator PowerShell."
}

$bcd = (bcdedit /enum '{current}') | Out-String
if ($bcd -notmatch 'testsigning\s+Yes') {
    Write-Warning "Test signing is OFF, so Windows will refuse this driver."
    Write-Warning "Turn Secure Boot off in the firmware setup, then run:  bcdedit /set testsigning on"
    Write-Warning "Reboot and run this script again."
    exit 1
}

$cer = Join-Path $here 'OpenSOF-TestCert.cer'
Write-Host "Trusting the OpenSOF test certificate..."
Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null

$inf = Join-Path $here 'opensofaudio\opensofaudio.inf'
Write-Host "Installing $inf ..."
pnputil /add-driver $inf /install
if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne 3010) {
    Write-Warning "pnputil returned $LASTEXITCODE"
}

Start-Sleep -Seconds 3
& (Join-Path $here 'diag.ps1')

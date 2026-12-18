# SPDX-License-Identifier: BSD-3-Clause
# Installs the test-signed OpenSOF Audio driver package from this folder.
# Run from an elevated PowerShell:
#   Set-ExecutionPolicy -Scope Process Bypass -Force
#   .\install.ps1            (add -Force to skip the hardware checks)
# Full guide: docs/INSTALL.md

param([switch]$Force)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Error "Run this from an Administrator PowerShell."
}

# --- hardware checks -------------------------------------------------------
$present = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue
$adsp = @($present | Where-Object { $_.InstanceId -like 'CSAUDIO\ADSP&CTLR_VEN_8086&CTLR_DEV_3198*' })
if ($adsp.Count -eq 0) {
    Write-Warning "No Gemini Lake audio DSP found (CSAUDIO\ADSP&CTLR_VEN_8086&CTLR_DEV_3198)."
    Write-Warning "Either CoolStar's audio bus driver (sklhdaudbus) isn't installed, or this Chromebook isn't supported yet."
    Write-Warning "See docs/INSTALL.md, 'Is my Chromebook supported?'."
    exit 1
}

$codec = $present | Where-Object { $_.InstanceId -like 'ACPI\DLGS7219*' }
$amp = $present | Where-Object { $_.InstanceId -like 'ACPI\MX98357A*' }
if (-not ($codec -and $amp)) {
    Write-Warning "This driver is only tested with a DA7219 codec + MAX98357A amp."
    if (-not $codec) { Write-Warning "  DA7219 (ACPI\DLGS7219) not found." }
    if (-not $amp) { Write-Warning "  MAX98357A (ACPI\MX98357A) not found." }
    if (-not $Force) {
        Write-Warning "Not installing. Re-run with -Force to try anyway (no sound is the likely result)."
        exit 1
    }
}

foreach ($d in $adsp) {
    $prov = (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_DriverProvider' -ErrorAction SilentlyContinue).Data
    if ($prov -and $prov -ne 'OpenSOF Project') {
        Write-Warning "The audio DSP currently uses a driver from '$prov'."
        Write-Warning "Windows will keep that driver instead of this test-signed one. Remove it first:"
        Write-Warning "  Device Manager -> the CSAUDIO\ADSP device -> Uninstall device -> tick 'Attempt to remove the driver'."
        if (-not $Force) { exit 1 }
    }
}

# --- test signing ----------------------------------------------------------
$bcd = (bcdedit /enum '{current}') | Out-String
if ($bcd -notmatch 'testsigning\s+Yes') {
    Write-Warning "Test signing is OFF, so Windows will refuse this driver."
    Write-Warning "Turn Secure Boot off in the firmware setup, then run:  bcdedit /set testsigning on"
    Write-Warning "Reboot and run this script again. (docs/INSTALL.md, step 4)"
    exit 1
}

# --- install ---------------------------------------------------------------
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
Write-Host ""
Write-Host "Done. Pick 'Speakers' in Settings -> System -> Sound. Avoid long sleeps for now (see README, Known issues)."

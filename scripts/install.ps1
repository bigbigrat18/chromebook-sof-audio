# SPDX-License-Identifier: BSD-3-Clause
# Installs the test-signed OpenSOF Audio driver package from this folder.
#
# The setup .exe runs this for you. By hand, from an elevated PowerShell:
#   Set-ExecutionPolicy -Scope Process Bypass -Force
#   .\install.ps1            (add -Force to skip the codec/amp check)
# Full guide: docs/INSTALL.md
#
# Exit codes (the setup .exe relies on them):
#   0     installed, audio should work now
#   3010  installed, restart needed (test signing was just turned on; the
#         install finishes by itself after the restart)
#   1     not elevated / unexpected error
#   10    no Gemini Lake audio DSP (CoolStar's sklhdaudbus missing?)
#   11    DA7219 + MAX98357A not both present (re-run with -Force)
#   12    test signing is off and can't be turned on (Secure Boot is on)
#   13    the driver install itself failed

param(
    [switch]$Force,        # install even without DA7219 + MAX98357A
    [switch]$Quiet,        # called by the setup .exe: no diag dump at the end
    [switch]$AfterReboot   # second half, run once after the restart
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$HardwareId = 'CSAUDIO\ADSP&CTLR_VEN_8086&CTLR_DEV_3198'
$RunOnceKey = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce'
$RunOnceName = 'OpenSOFAudioFinishInstall'

function Show-Done([string]$text, [string]$icon) {
    # the after-reboot run has no console anyone is watching
    if ($AfterReboot) {
        Add-Type -AssemblyName System.Windows.Forms
        [System.Windows.Forms.MessageBox]::Show($text, 'OpenSOF Audio', 'OK', $icon) | Out-Null
    } else {
        Write-Host $text
    }
}

function Stop-Install([int]$code, [string[]]$lines) {
    foreach ($l in $lines) { Write-Warning $l }
    if ($AfterReboot) { Show-Done ($lines -join "`n") 'Warning' }
    exit $code
}

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    if ($AfterReboot) {
        # RunOnce may start us without admin rights: ask for them
        $psArgs = "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$($MyInvocation.MyCommand.Path)`" -AfterReboot"
        if ($Force) { $psArgs += ' -Force' }
        Start-Process powershell.exe -Verb RunAs -ArgumentList $psArgs
        exit 0
    }
    Stop-Install 1 @("Run this as Administrator.")
}

# --- hardware checks -------------------------------------------------------
$present = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue
$adsp = @($present | Where-Object { $_.InstanceId -like "$HardwareId*" })
if ($adsp.Count -eq 0) {
    Stop-Install 10 @(
        "No Gemini Lake audio DSP found ($HardwareId).",
        "Either CoolStar's free audio bus driver (sklhdaudbus) isn't installed, or this Chromebook isn't supported yet.",
        "See docs/INSTALL.md, 'Is my Chromebook supported?'.")
}

$codec = $present | Where-Object { $_.InstanceId -like 'ACPI\DLGS7219*' }
$amp = $present | Where-Object { $_.InstanceId -like 'ACPI\MX98357A*' }
if (-not ($codec -and $amp) -and -not $Force) {
    $msg = @("This driver is only tested with a DA7219 codec + MAX98357A amp.")
    if (-not $codec) { $msg += "  DA7219 (ACPI\DLGS7219) not found." }
    if (-not $amp) { $msg += "  MAX98357A (ACPI\MX98357A) not found." }
    $msg += "Re-run with -Force to try anyway (no sound is the likely result)."
    Stop-Install 11 $msg
}

# --- test signing ----------------------------------------------------------
$bcd = (bcdedit /enum '{current}') | Out-String
$needReboot = $false
if ($bcd -notmatch 'testsigning\s+Yes') {
    Write-Host "Turning on test signing..."
    bcdedit /set testsigning on | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Stop-Install 12 @(
            "Test signing is off and Windows won't let it be turned on: Secure Boot is probably enabled.",
            "Turn Secure Boot off in the firmware setup (docs/INSTALL.md, step 4), then run the installer again.")
    }
    $needReboot = $true
}

# --- certificate -----------------------------------------------------------
$cer = Join-Path $here 'OpenSOF-TestCert.cer'
Write-Host "Trusting the OpenSOF test certificate..."
Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null

$inf = Join-Path $here 'opensofaudio\opensofaudio.inf'

if ($needReboot) {
    # Test signing only takes effect after a restart: stage the package now
    # and bind it to the DSP once Windows can load it.
    pnputil /add-driver $inf | Out-Null
    $cmd = "powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$($MyInvocation.MyCommand.Path)`" -AfterReboot"
    if ($Force) { $cmd += ' -Force' }
    New-Item -Path $RunOnceKey -Force | Out-Null
    Set-ItemProperty -Path $RunOnceKey -Name $RunOnceName -Value $cmd
    Write-Host "Test signing is now on. Restart Windows; the install finishes by itself after that."
    exit 3010
}

# --- install, taking the DSP over from whatever driver has it ---------------
foreach ($d in $adsp) {
    $prov = (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_DriverProvider' -ErrorAction SilentlyContinue).Data
    if ($prov -and $prov -ne 'OpenSOF Project') {
        Write-Host "The audio DSP uses a driver from '$prov' now; replacing it with OpenSOF Audio."
    }
}

Add-Type -Namespace OpenSof -Name NewDev -MemberDefinition @'
[DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern bool UpdateDriverForPlugAndPlayDevices(IntPtr hwndParent, string HardwareId,
    string FullInfPath, uint InstallFlags, out bool bRebootRequired);
'@
Write-Host "Installing $inf ..."
$reboot = $false
# INSTALLFLAG_FORCE: use this package even if another driver ranks higher
$ok = [OpenSof.NewDev]::UpdateDriverForPlugAndPlayDevices([IntPtr]::Zero, $HardwareId, $inf, 1, [ref]$reboot)
if (-not $ok) {
    $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
    Stop-Install 13 @(("Installing the driver failed (Windows error 0x{0:X8})." -f $err),
                     "Run diag.ps1 from the install folder and open an issue with its output.")
}

if ($AfterReboot) {
    Show-Done "OpenSOF Audio is installed. Pick 'Speakers' and 'Microphone' in Settings -> System -> Sound." 'Information'
    exit 0
}
if (-not $Quiet) {
    Start-Sleep -Seconds 3
    & (Join-Path $here 'diag.ps1')
    Write-Host ""
}
Write-Host "Done. Pick 'Speakers' and 'Microphone' in Settings -> System -> Sound."
if ($reboot) { exit 3010 }
exit 0

# SPDX-License-Identifier: BSD-3-Clause
# Removes every installed copy of the OpenSOF Audio driver package.
# Also removes the OpenSOF test certificates. Run from an elevated PowerShell.

$ErrorActionPreference = 'Stop'
$out = pnputil /enum-drivers | Out-String
$blocks = $out -split "(\r?\n){2,}"
$found = $false
foreach ($b in $blocks) {
    if ($b -match 'opensofaudio\.inf') {
        if ($b -match '(oem\d+\.inf)') {
            $oem = $Matches[1]
            Write-Host "Removing $oem"
            pnputil /delete-driver $oem /uninstall /force
            $found = $true
        }
    }
}
if (-not $found) { Write-Host "OpenSOF Audio driver package not found." }

# Remove the test certificates install.ps1 trusted (each build has its own)
foreach ($store in 'Root', 'TrustedPublisher') {
    Get-ChildItem "Cert:\LocalMachine\$store" |
        Where-Object { $_.Subject -eq 'CN=OpenSOF Audio Test Signing' } |
        ForEach-Object {
            Write-Host "Removing test certificate $($_.Thumbprint) from $store"
            Remove-Item -Path $_.PSPath
        }
}
# a pending "finish install after restart" from the installer
Remove-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce' -Name 'OpenSOFAudioFinishInstall' -ErrorAction SilentlyContinue

Write-Host "To leave test mode: bcdedit /set testsigning off, then reboot."

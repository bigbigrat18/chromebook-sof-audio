# SPDX-License-Identifier: BSD-3-Clause
# Removes every installed copy of the OpenSOF Audio driver package.
# Run from an elevated PowerShell.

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

# SPDX-License-Identifier: BSD-3-Clause
# Prints the OpenSOF Audio device state and the DSP boot diagnostics the
# driver writes to the registry. Paste the output when reporting results.

$devs = Get-PnpDevice | Where-Object { $_.InstanceId -like 'CSAUDIO\ADSP*' }
if (-not $devs) {
    Write-Warning "No CSAUDIO\ADSP device found. Is CoolStar's sklhdaudbus (HD Audio bus) driver installed?"
    exit 1
}

foreach ($d in $devs) {
    Write-Host "=== $($d.FriendlyName) ==="
    Write-Host "InstanceId : $($d.InstanceId)"
    Write-Host "Status     : $($d.Status)"
    $prob = (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_ProblemCode' -ErrorAction SilentlyContinue).Data
    Write-Host "Problem    : $prob"
    $drv = (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction SilentlyContinue).Data
    Write-Host "Driver ver : $drv"

    $key = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($d.InstanceId)\Device Parameters"
    $p = Get-ItemProperty -Path $key -ErrorAction SilentlyContinue
    if (-not $p -or -not $p.OpenSofBootStage) {
        Write-Warning "No OpenSOF diagnostics yet (driver not loaded on this device?)"
        continue
    }
    Write-Host ""
    Write-Host ("Boot stage : {0}" -f $p.OpenSofBootStage)
    Write-Host ("NTSTATUS   : 0x{0:X8}" -f $p.OpenSofBootStatus)
    $sofErr = [BitConverter]::ToInt32([BitConverter]::GetBytes([uint32]([int64]$p.OpenSofSofError -band 0xFFFFFFFF)), 0)
    Write-Host ("SOF error  : {0}" -f $sofErr)
    Write-Host ("ROM status : 0x{0:X8}" -f $p.OpenSofRomStatus)
    Write-Host ("ROM error  : 0x{0:X8}" -f $p.OpenSofRomError)
    Write-Host ("Attempts   : {0}" -f $p.OpenSofBootAttempts)
    if ($null -ne $p.OpenSofIpcPing) {
        $ping = [BitConverter]::ToInt32([BitConverter]::GetBytes([uint32]([int64]$p.OpenSofIpcPing -band 0xFFFFFFFF)), 0)
        $txt = switch ($ping) { 0 { 'OK' } 1 { 'not run' } default { "failed ($ping)" } }
        Write-Host ("IPC ping   : {0}" -f $txt)
    }
    if ($p.OpenSofFirmwareVersion) {
        Write-Host ("Firmware   : {0}" -f $p.OpenSofFirmwareVersion)
    }
    function Get-Signed($v) { [BitConverter]::ToInt32([BitConverter]::GetBytes([uint32]([int64]$v -band 0xFFFFFFFF)), 0) }
    if ($null -ne $p.OpenSofTplgStatus) {
        $t = Get-Signed $p.OpenSofTplgStatus
        $txt = switch ($t) { 0 { "OK - $($p.OpenSofTplg)" } 1 { 'not run' } default { "failed ($t)" } }
        Write-Host ("Topology   : {0}" -f $txt)
    }
    if ($null -ne $p.OpenSofSpeakerPipe) {
        $s = Get-Signed $p.OpenSofSpeakerPipe
        $txt = switch ($s) { 0 { 'OK' } 1 { 'not run' } default { "failed ($s) - $($p.OpenSofSpeakerPipeFailed)" } }
        Write-Host ("Speaker pipe: {0} ({1} IPCs)" -f $txt, $p.OpenSofSpeakerPipeMsgs)
    }
    if ($null -ne $p.OpenSofBeep) {
        $b = Get-Signed $p.OpenSofBeep
        $txt = switch ($b) { 0 { 'played (did you hear it?)' } 1 { 'not run' } default { "failed ($b)" } }
        Write-Host ("Boot beep  : {0}" -f $txt)
    }
    if ($null -ne $p.OpenSofEndpoints) {
        $e = Get-Signed $p.OpenSofEndpoints
        $txt = switch ($e) { 0 { 'registered' } 1 { 'not run' } default { ("failed (0x{0:X8})" -f $p.OpenSofEndpoints) } }
        Write-Host ("Endpoints  : {0}" -f $txt)
        Write-Host ("Streams    : {0} start(s), last error {1}" -f $p.OpenSofStreamStarts, (Get-Signed $p.OpenSofStreamLastError))
    }
    Get-PnpDevice -Class AudioEndpoint -ErrorAction SilentlyContinue | Where-Object { $_.Status -eq 'OK' } |
        ForEach-Object { Write-Host ("Endpoint   : {0}" -f $_.FriendlyName) }
    Write-Host ""
    Write-Host "--- boot log ---"
    $p.OpenSofBootLog | ForEach-Object { Write-Host $_ }
}

# Installing OpenSOF Audio

This guide gets the built-in speakers working on a supported Chromebook running
Windows. It takes about 10 minutes.

> **Supported right now:** Gemini Lake Chromebooks with a **DA7219** headset
> codec and a **MAX98357A** speaker amp. This was tested on the
> **Dell Chromebook 3100 / 3100 2-in-1 (`fleex`)**. Other boards aren't
> supported yet (see [Is my Chromebook supported?](#is-my-chromebook-supported)).
> Pull requests for more Chromebooks are welcome: see
> [CONTRIBUTING.md](../CONTRIBUTING.md).

## What you're getting into

- Only the **speakers** work for now: no headphones, no microphones.
- **Don't let the laptop sleep for long.** A long sleep (around 20 minutes or
  more) can bluescreen on wake. Shut down or restart instead. Fixing this is
  the next item on the roadmap.
- The driver is **test-signed**, so Windows must run in **test signing mode**.
  - You'll see a small "Test Mode" watermark in the corner of the desktop.
  - Some games with anti-cheat, and some other apps, refuse to run in test
    mode.
  - Test mode lowers Windows' protection against untrusted drivers. Only turn
    it on if you're OK with that.

## 1. Before you start

You need:

1. **Windows on MrChromebox UEFI firmware.** If Windows is already installed
   and booting, you have this.
2. **CoolStar's free drivers** for the audio bus, codec and amp. They're part
   of CoolStar's Chromebook Windows driver set
   (<https://coolstar.org/chromebook/windows-install.html>):
   - the **HD Audio / audio bus driver** (`sklhdaudbus`)
   - the **DA7219** codec driver
   - the **MAX98357A** amp driver

   OpenSOF Audio replaces only the **paid** part, the SOF audio DSP driver.

## 2. Check your hardware

Open **PowerShell** and run:

```powershell
Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -match 'CTLR_DEV_3198|DLGS7219|MX98357A' } |
    Format-Table Status, FriendlyName, InstanceId -AutoSize
```

You should see three devices:

| InstanceId starts with | What it is |
|---|---|
| `CSAUDIO\ADSP&CTLR_VEN_8086&CTLR_DEV_3198` | the audio DSP (this driver goes here) |
| `ACPI\DLGS7219` | DA7219 codec |
| `ACPI\MX98357A` | MAX98357A speaker amp |

- **The DSP line is missing:** CoolStar's audio bus driver isn't installed,
  or your Chromebook isn't Gemini Lake.
- **The DA7219 or MAX98357A line is missing:** your board uses different
  audio chips, and it isn't supported yet.

## 3. Remove any other DSP driver

If the audio DSP device already uses another driver (for example CoolStar's
paid SOF driver), Windows will keep using it instead of this one, because a
properly signed driver always wins over a test-signed one.

1. Open **Device Manager**, find the audio DSP device (InstanceId
   `CSAUDIO\ADSP&...`). It's usually under *Sound, video and game
   controllers* or *System devices*.
2. Right-click it → **Uninstall device**, tick **"Attempt to remove the
   driver for this device"**, then click Uninstall.

If the device shows a yellow warning (no driver), it's already ready.

## 4. Turn on test signing

1. **Turn off Secure Boot** in the firmware setup. On MrChromebox UEFI
   firmware, press **Esc** during boot to open it, then find the Secure Boot
   setting and turn it off. Menu names vary between firmware versions.
2. Open **PowerShell as Administrator** (right-click Start → *Terminal
   (Admin)*), run:
   ```powershell
   bcdedit /set testsigning on
   ```
3. **Reboot.** You should see "Test Mode" in the bottom-right corner.

## 5. Download the driver

1. Download the latest release from the repository's **Releases** page. For
   the newest test build, use the **Actions** tab instead: open the latest
   green run and download the `opensofaudio-N` artifact at the bottom. You
   need to be signed in to GitHub for artifacts.
2. Unzip it, for example to `Downloads\opensofaudio`.

## 6. Install

In an **Administrator** PowerShell:

```powershell
cd $HOME\Downloads\opensofaudio
Set-ExecutionPolicy -Scope Process Bypass -Force
.\install.ps1
```

If Windows unzipped it into a nested folder, `cd` one level deeper, to
wherever `install.ps1` is.

The script:
- checks your hardware and test signing
- trusts the package's test certificate
- installs the driver
- prints a status report

A good report ends with something like:

```
Boot stage : booted
IPC ping   : OK
Topology   : OK - 60 widgets, 28 routes, 6 pcms, 6 links
Speaker pipe: OK (12 IPCs)
Endpoints  : registered
Endpoint   : Speakers (OpenSOF Audio DSP (Gemini Lake))
```

## 7. Use it

Go to **Settings → System → Sound → Output** and pick **Speakers**. Start with
the volume low, then play something. 🔊

- **Headphones:** just plug them in. The sound moves from the speakers to the
  headphones on its own and back when you unplug them; Windows keeps showing
  one "Speakers" device. If they were plugged in before Windows started,
  unplug and replug them once. 🎧
- **Microphone:** under **Input**, pick **Microphone**. It uses the built-in
  mics, or the headset mic while a headset is plugged in. 🎤

## Updating

Download the new package and run `.\install.ps1` from it. It replaces the old
version.

## Uninstalling

In an Administrator PowerShell, inside the package folder:

```powershell
Set-ExecutionPolicy -Scope Process Bypass -Force
.\uninstall.ps1
```

This removes the driver and the test certificates it trusted. To leave test
mode afterwards, run `bcdedit /set testsigning off` and reboot. You can then
turn Secure Boot back on.

## If something goes wrong

- **Bluescreen or boot loop:** boot into **Safe Mode**: hold **Shift** while
  clicking *Restart* → *Troubleshoot → Advanced options → Startup Settings →
  Restart*, then press **4**. Run `.\uninstall.ps1` from the package folder.
- **No Speakers device, or no sound:** run `.\diag.ps1` and open an issue
  with its full output. It contains the driver's boot log, which shows
  exactly which step failed.
- **"Test signing is OFF":** redo step 4. Secure Boot must be off, otherwise
  `bcdedit` can't turn test signing on.
- **The driver installed but the DSP still uses another driver:** redo
  step 3.
- **The Microphone level never moves:** your board may wire its mics to the
  other mic controller. In an Administrator PowerShell run the line below,
  then reboot (set it back to 0 the same way):

  ```powershell
  Get-PnpDevice | ? InstanceId -like 'CSAUDIO\ADSP*' | % { Set-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Enum\$($_.InstanceId)\Device Parameters" OpenSofDmicPdm 1 -Type DWord }
  ```

## Is my Chromebook supported?

| Board / chips | Status |
|---|---|
| Gemini Lake + DA7219 + MAX98357A (Dell 3100 `fleex`) | ✅ tested |
| Other Gemini Lake boards with DA7219 + MAX98357A | 🤞 should work, untested: please report! |
| Gemini Lake with other codecs (RT5682, CS42L42, ...) | ❌ not yet |
| Apollo Lake, Comet Lake, Jasper Lake, Tiger Lake, Alder Lake, ... | ❌ not yet |
| AMD Chromebooks | ❌ out of scope (not SOF on Intel) |

Want your Chromebook supported? See [CONTRIBUTING.md](../CONTRIBUTING.md). A
`diag.ps1` output and the device list from step 2 already help a lot.

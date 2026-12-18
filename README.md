# OpenSOF Audio (chromebook-sof-audio)

A free, open-source Windows driver for the Intel audio DSP on Chromebooks,
built on [Sound Open Firmware](https://github.com/thesofproject/sof).
It's meant to replace the paid SOF driver in CoolStar's stack. It works
alongside CoolStar's **free, open-source** bus and codec drivers.

> ⚠️ Early development. The driver boots SOF on real hardware and talks to it
> over IPC. **There's no sound yet.**

## Status

| Milestone | State |
|---|---|
| Bind to the DSP device from `sklhdaudbus` | ✅ works on fleex |
| Boot SOF firmware (ROM init → code loader → FW_READY) | ✅ works on fleex (SOF 2.2.0, ABI 3.22.1) |
| IPC3 round trip (host → DSP → host) | ✅ works on fleex |
| Topology parse (`sof-glk-da7219.tplg`) | ✅ works on fleex |
| Speaker pipeline setup over IPC3 (PCM 0 → SSP1) | ✅ works on fleex (all 12 IPCs accepted) |
| Speaker sound (driver-internal test tone) | ✅ heard on fleex |
| Speaker playback from Windows (WaveRT) | ✅ works on fleex (48 kHz / 16-bit / stereo) |
| Headphones / jack, DMIC, headset mic | todo |
| Sleep / resume | todo (currently bluescreens, don't sleep) |

First target board: **Dell Chromebook 3100 2-in-1 (`fleex`, Gemini Lake)**
with DA7219 + MAX98357A. See [docs/fleex.md](docs/fleex.md) and
[RESEARCH.md](RESEARCH.md).

## Layout

```
src/sof/      portable SOF core (DSP boot, IPC3, topology, pipelines), no OS deps
driver/       Windows PortCls driver, INF, VS project
tests/        host unit tests, including a simulated cAVS 1.5 DSP
firmware/     SOF firmware + topology from sof-bin (Intel BSD licence)
scripts/      install / diagnostics / uninstall for testers
```

## Testing on a Chromebook

You need:
- Windows on MrChromebox UEFI firmware, with **Secure Boot off**
- **test signing on**: `bcdedit /set testsigning on`, then reboot
- CoolStar's free drivers: `sklhdaudbus` (HD Audio bus), your codec driver
  (e.g. `da7219`) and `max98357a`

Then:
1. Download the latest `opensofaudio-N` artifact from the **Actions** tab
   and unzip it.
2. In an Administrator PowerShell, inside the unzipped folder, run
   `powershell -ExecutionPolicy Bypass -File .\install.ps1`
3. Read the output, or run `.\diag.ps1` again later. The driver writes its
   boot log to the device's registry key.

To remove it, run `.\uninstall.ps1`.

## Building

- **Driver:** Visual Studio 2022 + WDK, then run
  `msbuild driver\opensofaudio.vcxproj /p:Configuration=Release /p:Platform=x64`.
  CI does this on every push and produces a test-signed package.
- **Host tests:** `make -C tests`

## License

BSD-3-Clause. See [LICENSE](LICENSE). Firmware files are under
[firmware/LICENCE.Intel](firmware/LICENCE.Intel).

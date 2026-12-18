# OpenSOF Audio (chromebook-sof-audio)

A free, open-source Windows driver for the Intel audio DSP on Chromebooks,
built on [Sound Open Firmware](https://github.com/thesofproject/sof).
It replaces the paid SOF DSP driver in CoolStar's stack and works alongside
CoolStar's **free, open-source** bus, codec and amp drivers.

**Version 1.0.0**: the built-in speakers work in Windows. 🔊

## What works

| Feature | State |
|---|---|
| Bind to the DSP device from `sklhdaudbus` | ✅ |
| Boot SOF firmware (ROM init → code loader → FW_READY) | ✅ SOF 2.2.0, ABI 3.22.1 |
| IPC3 messaging with the DSP | ✅ |
| Topology parsing (`sof-glk-da7219.tplg`) | ✅ |
| Speaker pipeline in the DSP (PCM 0 → SSP1 → MAX98357A) | ✅ |
| **Speakers** endpoint in Windows (WaveRT, 48 kHz / 16-bit / stereo) | ✅ |
| Amp on/off with playback (via CoolStar's `max98357a` driver) | ✅ |

Tested on the **Dell Chromebook 3100 2-in-1 (`fleex`, Gemini Lake)** with
DA7219 + MAX98357A. Other Gemini Lake boards with the same two chips should
work but haven't been tested yet. See [docs/fleex.md](docs/fleex.md) for the board notes
and hardware test log, and [RESEARCH.md](RESEARCH.md) for background.

## Known issues (to be fixed later)

- **Sleep / resume:** a long sleep (around 20 minutes or more) can bluescreen
  on wake. The driver has no power management yet, so the DSP loses its
  firmware and pipeline state while asleep. Until this is fixed, shut down
  or restart instead of sleeping for long.
- **Speakers only.** Headphones, jack detection, the internal microphones
  (DMIC) and the headset mic aren't supported yet. Plugging in headphones
  won't switch the output.
- **One fixed format:** 48 kHz, 16-bit, stereo. Windows converts everything
  else to that.
- **No hardware volume:** the Windows volume slider uses software volume.
- **Only Gemini Lake is supported.** The INF matches only the GLK DSP
  (`CTLR_DEV_3198`), and only the fleex topology is shipped.
- **Test-signed only:** you need Secure Boot off and test signing on.
- Messages the DSP sends on its own (traces, xrun notices) are only read
  while the driver is sending a command.
- Disabling or uninstalling the device while audio is playing hasn't been
  tested much.

## Install

👉 **Follow the step-by-step guide: [docs/INSTALL.md](docs/INSTALL.md)**

Short version, for people who've done this before:
- You need Secure Boot off, test signing on (`bcdedit /set testsigning on`),
  and CoolStar's free `sklhdaudbus`, `da7219` and `max98357a` drivers.
- Remove any other driver from the `CSAUDIO\ADSP` device.
- Download the package and run `.\install.ps1` as Administrator.
- Pick **Speakers** in Sound settings.

## Other Chromebooks: contributions welcome! 🙌

Right now only Gemini Lake + DA7219 + MAX98357A is supported. **Pull requests
adding other Chromebooks are welcome**, as are test reports from other
boards. See [CONTRIBUTING.md](CONTRIBUTING.md) for what a new board needs and
how to report results.

## Layout

```
src/sof/      portable SOF core (DSP boot, IPC3, topology, pipelines), no OS deps
driver/       Windows PortCls driver (adapter + WaveRT/topology miniports), INF
tests/        host unit tests, including a simulated cAVS 1.5 DSP
firmware/     SOF firmware + topology from sof-bin (Intel licence)
scripts/      install / diagnostics / uninstall
```

## Building

- **Driver:** Visual Studio 2022 + WDK, then run
  `msbuild driver\opensofaudio.vcxproj /p:Configuration=Release /p:Platform=x64`.
  CI builds a test-signed package on every push.
- **Host tests:** `make -C tests`. These run the real firmware and topology
  through a simulated DSP.

## Roadmap

1. Sleep / resume (D3 → D0: reboot the DSP and rebuild the pipelines)
2. Headphones + jack detection (DA7219, SSP2)
3. Headset mic and internal DMIC
4. More formats, hardware volume, other Chromebook boards

## License

BSD-3-Clause. See [LICENSE](LICENSE). Firmware files are under
[firmware/LICENCE.Intel](firmware/LICENCE.Intel).

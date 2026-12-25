<div align="center">

<img src="docs/assets/ps4_icon.png" alt="Rayman 2 PS4 Icon" width="160" />

# Rayman 2: The Great Escape — PlayStation 4 Port

**Native 64-bit PlayStation 4 (OpenOrbis) port of [rayman2-pc-sdl](https://github.com/Torisutan/rayman2-pc-sdl)**  
*1080p Widescreen · Piglet OpenGL ES · Native `libSceAudioOut` · DualShock 4 Rumble & Lightbar*

[![Platform](https://img.shields.io/badge/Platform-PlayStation%204-003791?style=for-the-badge&logo=playstation&logoColor=white)](docs/PS4.md)
[![Toolchain](https://img.shields.io/badge/SDK-OpenOrbis-1f6feb?style=for-the-badge)](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain)
[![Resolution](https://img.shields.io/badge/Display-1920%C3%971080%2016%3A9-2ea043?style=for-the-badge)](docs/PS4.md)
[![Hardware Verified](https://img.shields.io/badge/Hardware-Verified%20on%20PS4-success?style=for-the-badge)](https://github.com/SoftwareRat/rayman2-pc-sdl/releases)
[![Release](https://img.shields.io/github/v/release/SoftwareRat/rayman2-pc-sdl?style=for-the-badge&label=Latest%20PKG&color=f59e0b)](https://github.com/SoftwareRat/rayman2-pc-sdl/releases/latest)

[Download Latest PKG](https://github.com/SoftwareRat/rayman2-pc-sdl/releases/latest) · [Full PS4 Guide](docs/PS4.md) · [Controls](#dualshock-4-controls) · [Build from Source](#building-from-source) · [Report a Bug](https://github.com/SoftwareRat/rayman2-pc-sdl/issues/new/choose)

</div>

---

> [!IMPORTANT]
> **Legal Notice:** This repository and its releases contain **no copyrighted Ubisoft game assets** and **no proprietary Sony `.sprx` modules**. You must provide your own PC (GOG) copy of *Rayman 2: The Great Escape* and your console's Piglet/Shacc runtime modules.

## Highlights

| Subsystem | Implementation |
|---|---|
| **Engine** | 64-bit wide-pointer build (`R2_WIDE_LEVELS`) of [Torisutan/rayman2-pc-sdl](https://github.com/Torisutan/rayman2-pc-sdl) compiled natively for `x86_64-pc-freebsd12-elf` |
| **Graphics** | Statically linked `GliGL3` renderer on PS4 **Pigletv2VSH + ShaccVSH** (`EGL 1.4`, GLES 2.0 / 3.0 dual-path) at native **1920×1080** 16:9 widescreen |
| **Audio** | Native **`libSceAudioOut`** 48 kHz 16-bit stereo PCM output with real-time resampling from `WAVMWBVR` + `APMmxBVR` ADPCM music & voices |
| **Controller** | Direct **`libScePad`** DualShock 4 driver: calibrated analog sticks, right-stick camera, hotplug recovery, **rumble**, and **dynamic Lightbar** (golden glow in-game, impact flash, blue when paused) |
| **System UI** | Native **`sceMsgDialog`** prompts for missing data/modules, persistent saves in `/data/rayman2/user/`, and runtime/crash logs in `/data/rayman2/logs/` |
| **Zero External PRXs** | `GliGL3`, `WAVMWBVR`, and `APMmxBVR` are all statically linked into `eboot.bin` with zero `R_X86_64_GLOB_DAT` relocations |

## Quick Installation (PS4)

1. **Download & install the PKG**
   Grab `IV0000-RAYM00002_00-RAYMAN2PS4PORT00.pkg` from [**Releases**](https://github.com/SoftwareRat/rayman2-pc-sdl/releases/latest) and install it via GoldHEN / Package Installer.

2. **Copy your PC (GOG) game data**
   Transfer the `Data/` folder from your PC copy of *Rayman 2: The Great Escape* to your PS4 via FTP or USB:
   - **Internal HDD (recommended):** `/data/rayman2/Data/` *(must contain `Data/Game.dsb`)*
   - **USB drive:** `/mnt/usb0/rayman2/Data/`

3. **Provide Piglet & Shacc modules**
   Place the standard PS4 OpenGL ES homebrew modules (same pair used by RetroArch) in:
   ```text
   /data/self/system/common/lib/libScePigletv2VSH.sprx
   /data/self/system/common/lib/libSceShaccVSH.sprx
   ```

4. **Launch Rayman 2** from the PS4 Home Screen!
   - Saves & `ubi.ini`: `/data/rayman2/user/`
   - Logs: `/data/rayman2/logs/rayman2.log`

## DualShock 4 Controls

| Button | In Game | In Menus |
|---|---|---|
| **Left Stick / D-Pad** | Move | Navigate |
| **Cross (✕)** | Jump / Helicopter | Confirm |
| **Circle (◯)** | — | Back |
| **Square (□)** | Shoot *(hold to charge)* | — |
| **Triangle (△)** | First-person look *(or L1 + R1)* | — |
| **L1 / R1** or **Right Stick** | Rotate camera | Scroll list |
| **R2** | Strafe | — |
| **Options** | Pause menu | Back |
| **Touchpad Click** | J key action | — |

All gameplay controls can be rebound inside **Port Options** from the main menu.

## Building from Source

### Prerequisites
- [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) (`OO_PS4_TOOLCHAIN`, defaults to `/opt/OpenOrbis-PS4-Toolchain`)
- LLVM `clang` + `ld.lld`
- CMake 3.20+, Ninja, Python 3

### Build & Deploy

```bash
# Build Rayman2.elf, signed eboot.bin, and installable PKG (verifies R_X86_64_GLOB_DAT=0)
./tools/ps4/build_ps4.sh

# Optional: upload directly to a PS4 running GoldHEN FTP
curl -T build-ps4/IV0000-RAYM00002_00-RAYMAN2PS4PORT00.pkg \
  ftp://<PS4_IP>:2121/data/pkg/IV0000-RAYM00002_00-RAYMAN2PS4PORT00.pkg
```

See **[docs/PS4.md](docs/PS4.md)** for full technical documentation, ABI notes, and CMake options.

## Troubleshooting

<details>
<summary><b>"Rayman 2: Game Data Not Found" dialog on launch</b></summary>

Make sure the `Data/` folder from the PC (GOG) version is copied to `/data/rayman2/Data/` so that `/data/rayman2/Data/Game.dsb` exists (case-insensitive check).
</details>

<details>
<summary><b>"Graphics Init Failed: Could not load libSceShaccVSH.sprx / libScePigletv2VSH.sprx"</b></summary>

Both modules must be present in `/data/self/system/common/lib/` and be valid PS4 FSELF/SPRX binaries (the same pair used by RetroArch PS4). Retail firmware's built-in `libScePigletv2VSH.sprx` has runtime shader compilation disabled and requires the matching devkit/homebrew pair.
</details>

<details>
<summary><b>Where can I find logs for bug reports?</b></summary>

Runtime logs are always written to `/data/rayman2/logs/rayman2.log` (and crash info, if any, to `/data/rayman2/logs/crash.log`). Attach `rayman2.log` when opening an issue.
</details>

## Upstream & Credits

This port is built on top of:
- **[Torisutan/rayman2-pc-sdl](https://github.com/Torisutan/rayman2-pc-sdl)** & **[rayman2-pc-decomp](https://github.com/Torisutan/rayman2-pc-decomp)** — Decompiled Rayman 2 PC engine, 64-bit wide level loader, `GliGL3`, and portable sound drivers (`WAVMWBVR` / `APMmxBVR`).
- **[OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain)** — PS4 homebrew SDK, headers, and PKG tooling.
- **PS4 Homebrew Community** (`flatz`, `RetroArch`, `OpenOrbis`, `spyro-vita`) for Piglet/Orbis research and documentation.

<details>
<summary><b>About upstream PC / Linux builds (rayman2-pc-sdl)</b></summary>

For Windows and Linux SDL3 builds, changelogs, and the original desktop roadmap, see [CHANGELOG.md](CHANGELOG.md), [docs/ROADMAP.md](docs/ROADMAP.md), [docs/DEVIATIONS.md](docs/DEVIATIONS.md), and the upstream repository at [Torisutan/rayman2-pc-sdl](https://github.com/Torisutan/rayman2-pc-sdl).
</details>

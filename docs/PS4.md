# Rayman 2: The Great Escape — PlayStation 4 Port (OpenOrbis)

A native 64-bit PlayStation 4 port of `rayman2-pc-sdl` built directly on the OpenOrbis PS4 Toolchain (`x86_64-pc-freebsd12-elf`), requiring no SDL3 runtime and no external renderer `.prx` modules.

## Highlights

- **100% Native PS4 Platform Layer (`Rayman2.exe/src/PS4/`)**
  - **Graphics:** Statically linked `GliGL3` renderer ported to PS4 **Pigletv2VSH + ShaccVSH** (`EGL 1.4`) with **automatic dual-path OpenGL ES 3.0 & OpenGL ES 2.0 support** (dynamically resolves ES 3.0 symbols via `eglGetProcAddress` with zero hard ES 3.0 PLT imports, falling back seamlessly to a `#version 100` GLES 2.0 renderer on 4.74 Piglet/Shacc modules). Targets native **1920×1080** 16:9 widescreen at **60 FPS** (with 720p/900p/4:3 modes also selectable in Port Options).
  - **Full Modern Graphics Features on PS4:**
    - GPU Hardware Transform & Lighting (4 MB ring data packed into a `1024×256` `GL_RGBA32UI` 2D texture for GLES 3.0 compatibility)
    - Morph target animation on the GPU
    - Per-pixel lighting
    - Real-time soft PCF actor shadows (`2048×2048` depth shadow map)
    - Moving point-light cube shadow maps
    - Floating-point (`GL_RGBA16F`) HDR tone mapping & 6-level multi-mip bloom
    - Frame rate decoupled from the 60 Hz game simulation (`R2_HIGH_FRAMERATE`)
  - **Audio (`WAVMWBVR.dll/src/ps4_sndwave.c`):** Native `libSceAudioOut` backend outputting **48 kHz 16-bit stereo PCM** (256-frame / 5.33 ms hardware grain) with real-time linear-interpolated resampling from Rayman 2's software mixer (`WAVMWBVR`) and ADPCM music/voice streamer (`APMmxBVR`).
  - **DualShock 4 (`Rayman2.exe/src/PS4/ps4_ino.c`):** Direct `libScePad` driver with calibrated analog stick deadzones, full D-pad & right-stick camera support, controller hotplug recovery, **native DualShock 4 rumble** wired to Rayman 2's Dreamcast Jump Pack vibration scripts, **dynamic Lightbar feedback** (Golden Lum glow during gameplay, impact flash on heavy rumble, blue when paused), and authentic PlayStation button labels in Port Options.
  - **Native PS4 Dialogs & Logging:** Clear `sceMsgDialog` prompts if game data or Piglet modules are missing, plus flushed diagnostics at `/data/rayman2/logs/rayman2.log`.

## Installation on PlayStation 4

This port contains **no Ubisoft game assets** — you must supply your own PC (GOG) copy of *Rayman 2: The Great Escape*.

1. **Install the PKG:**
   Install `IV0000-RAYM00002_00-RAYMAN2PS4PORT00.pkg` on your jailbroken PS4 (GoldHEN / HEN, firmware 5.05–11.00+).
2. **Copy Your PC (GOG) Game Data:**
   Copy the `Data/` folder from your Rayman 2 PC installation to one of the following paths (checked in order):
   - Internal HDD (recommended): `/data/rayman2/Data/` (so `/data/rayman2/Data/Game.dsb` exists)
   - USB Drive (`usb0` or `usb1`): `/mnt/usb0/rayman2/Data/`
   - Or bundled inside the package at `/app0/assets/rayman2/Data/`
3. **Ensure Piglet & Shacc Runtime Modules Are Present:**
   Like other OpenGL ES PS4 homebrew ports (RetroArch, Super Mario 64, Ship of Harkinian, etc.), place your PS4 `libScePigletv2VSH.sprx` and `libSceShaccVSH.sprx` modules in:
   - `/data/self/system/common/lib/libScePigletv2VSH.sprx`
   - `/data/self/system/common/lib/libSceShaccVSH.sprx`
   *(The port also checks `/app0/sce_module/`, `/data/rayman2/sce_module/`, `/data/rayman2/`, and `/<sandbox>/common/lib/` automatically.)*
4. **Saves, Config & Logs:**
   - Persistent `ubi.ini`, Port Options, and save slots are stored in `/data/rayman2/user/`.
   - Runtime logs are written to `/data/rayman2/logs/rayman2.log`.

## DualShock 4 Controls

| Button | In Game | In Menus |
|---|---|---|
| Left Stick / D-Pad | Move | Navigate |
| **Cross (✕)** | Jump / Helicopter | Confirm |
| **Circle (◯)** | — | Back |
| **Square (□)** | Shoot (hold to charge) | — |
| **Triangle (△)** | First-person look (or L1 + R1) | — |
| **L1 / R1**, Right Stick | Rotate camera left / right | Scroll list |
| **R2** | Strafe | — |
| **Options** | Pause menu | Back (main menu) |
| **Touchpad Click** | J key action | — |

All gameplay buttons can be rebound in **Port Options** on the main menu.

## Building from Source

### Prerequisites
- [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) with `OO_PS4_TOOLCHAIN` set (default `/opt/OpenOrbis-PS4-Toolchain`)
- LLVM `clang` + `ld.lld` (e.g. `brew install llvm lld` on macOS, or `clang lld` on Linux)
- CMake 3.20+, Ninja, Python 3

### Build Command

```bash
./tools/ps4/build_ps4.sh
```

Or invoke CMake directly:

```bash
cmake -S . -B build-ps4 -G Ninja \
  --toolchain tools/ps4-orbis.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-ps4
```

Outputs:
- `build-ps4/Release/Rayman2.elf` — Linked PS4 PIE ELF
- `build-ps4/ps4_pkg/eboot.bin` — Signed FSELF executable (`paid=0x3800000000000035` with Piglet VSH authinfo)
- `build-ps4/IV0000-RAYM00002_00-RAYMAN2PS4PORT00.pkg` — Installable PS4 package (with custom 24-bit RGB `icon0.png` and `pic1.png`)

# godhand-android

Native Android port of **God Hand (USA / `SLUS_215.03`)** built on a Vulkan PCSX2 GS bridge (`path-b/`) and an Android Java shell (`android/shell/`).

## Features

- **Vulkan GS bridge (`path-b/`)** — Native `libpcsx2gs.so` renderer with NEON VU1 overrides and 60 FPS timing hooks.
- **Android shell (`android/shell/`)** — Launcher UI, configurable touch overlay, controller remapping, and in-game character picker.
- **Built-in character swaps** — Native PS2 `TM3` + `SCR` + `MOT` assets including Gene (Original), ISO enemy/boss swaps, native PS2 Stickman variants, **Godly Hand Man** (`godly_hand_man_assets/`), and **Vex — Demon Summoner** (`summoner_assets/`).

## Build Prerequisites

- Android NDK (r26+) with CMake and Ninja for building `path-b/` (`libpcsx2gs.so`)
- Android SDK (`javac`, `aapt2`, `d8`, `apksigner`) for packaging `android/shell/`
- Your own clean retail USA God Hand PS2 ISO (`SLUS_215.03`)

## License & Status

Licensed under **GPL-3.0** (see `LICENSE`).

Shared **as-is / not maintained**. No game assets, ISOs, or copyrighted files are included.

# UEFA Champions League 2006-2007 — PC port

A native Windows port of **UEFA Champions League 2006-2007** (Xbox 360, Europe, Title ID `45410811`), made by
statically recompiling the Xbox 360 game with [ReXGlue](https://github.com/rexglue/rexglue-sdk) and drawing it with
[ReGPU](third_party/ReGPU) on Direct3D 12 (Xenos GPU emulation; until December 2026 a Vulkan fork, replaced for its low frame rates).

**Just want to play?** Download the ready build from [Releases](https://github.com/ChunchunQ/uefa0607-pc/releases):
it has everything, including **NOBK Online** – sign in from the pre-game window or the in-game **F1** panel and play
ranked / unranked matches, custom matches, Online Career and the Ultimate Team card market on our servers
(free account on [nobkonline.com](https://nobkonline.com/uefa0607/)).

The **source code here** is the port without the NOBK Online part (account sign-in, online play, pre-game window,
in-game updates, F1 settings panel): built from this repository, the game runs offline.

**No game files are included.** You need your own Xbox 360 disc (Europe / PAL) and its files.

## What the port does
- Runs the Xbox 360 game's own code natively on x64 (ReXGlue codegen of `default.xex`).
- Renders with ReGPU on Direct3D 12: resolutions up to 4K, MSAA, anisotropic filtering, frame rates 30–240,
  NVIDIA DLSS / DLAA, AMD FSR 3 / 4 and DLSS 5 neural rendering (after the game's own colour grading), when their runtimes
  are beside the exe.
- Fast first start: the game's shaders are found in its own data files and compiled behind a "Preparing the game"
  screen made from the game's intro movie (decoded from your copy at run time); later starts take under a second.
- Game fixes in `src/uefa0607_hooks.cpp` (memory reserve, HumanIK / player poses, 60 fps cut-scenes, asset pacing),
  in `config/` (codegen overrides) and in `tools/windows/fix_vpkd3d.ps1` (a codegen fix for `vpkd3d128` FLOAT16 packing).

## Layout
| Path | What |
|---|---|
| `src/` | the app (`main.cpp`, `uefa0607_app.h`), game hooks, `offline/` paths and settings |
| `config/` | ReXGlue codegen configuration (functions, overrides) |
| `uefa0607_manifest.toml` | codegen manifest (reads `assets/default.xex`) |
| `regpu/` | the ReGPU plugin for this game (`rexgpu-regpu.dll`): glue, boot screen, shader finder, VP6 decoder, pipeline seed |
| `third_party/ReGPU/` | the ReGPU fork (MIT, see its LICENSE) with the changes the port needs |
| `tools/windows/` | build scripts (PowerShell) |
| `tools/py/` | small helpers (disc image extraction, EA RefPack, Xenos textures) |

## Building
See **[BUILDING.md](BUILDING.md)**.

## Settings
`uefa0607.toml` beside `uefa0607.exe` (made at the first start) holds the settings, e.g.:

```toml
uefa0607_render = "1080p"        # 720p, 1080p, 1440p, 4k
uefa0607_frame_rate = 60         # 30 .. 240
uefa0607_vsync = true
uefa0607_msaa = 1                # 1, 2, 4, 8
uefa0607_upscaler = "off"        # off, dlaa, dlss_quality, dlss_balanced, dlss_performance (NVIDIA)
uefa0607_neural = "off"          # DLSS 5 NR: off, on, full (needs nvngx_dlssnr.dll, RTX)
```

## Credits and licences
- This port: **MIT** (`LICENSE`), except the files listed below.
- ReXGlue SDK: [rexglue/rexglue-sdk](https://github.com/rexglue/rexglue-sdk) (its licence).
- ReGPU: MIT, `third_party/ReGPU/LICENSE`; the glue in `regpu/` builds on Glue2GPU (MIT, `regpu/LICENSE.Glue2GPU`).
- `regpu/src/uefa0607_vp6.cpp` / `.h`: a port of FFmpeg's VP6 decoder, **LGPL 2.1 or later** (see the files' headers); those two files stay under the LGPL.
- UEFA Champions League 2006-2007 is © Electronic Arts / UEFA. This project is not affiliated with them and does not
  distribute any of the game's files.

# Building

Windows 10 / 11, x64. Everything below runs from the repository folder.

## 1. Tools
- Visual Studio 2022 or newer with **Desktop development with C++** and **C++ Clang tools for Windows** (clang-cl / clang++),
  Windows SDK **10.0.26100.0**.
- CMake 3.25 or newer and Ninja (both come with Visual Studio; or install them and put them on `PATH`).
- Python 3 as `py` (ReGPU embeds its compute shaders with it).
- Git.

## 2. The ReXGlue SDK
The port is built against the ReXGlue SDK at commit **`bd833a2`** ("feat(codegen): add sync fences ..."):

```bat
git clone https://github.com/rexglue/rexglue-sdk.git third_party\rexglue-sdk
git -C third_party\rexglue-sdk checkout bd833a2
git -C third_party\rexglue-sdk submodule update --init --recursive
build_sdk.bat
```

`build_sdk.bat` builds it (Release, clang) and installs it into `.\sdk` (log `build_sdk.log`; it takes a
while the first time).

## 3. Your game's executable
Copy `default.xex` from your own game (the root of the disc, or the folder you extracted it to) into `assets\`:

```
assets\default.xex
```

From a disc image you can extract the files with `py tools\py\xiso_extract.py <image.iso> Game`.
Nothing in `assets\`, `Game\` or `generated\` may ever be committed (`.gitignore`).

## 4. Codegen and the game
```bat
codegen.bat
build_game.bat
```
`codegen.bat` recompiles `assets\default.xex` into `generated\` (and applies `tools\windows\fix_vpkd3d.ps1`);
`build_game.bat` builds `out\build\win-amd64-release\uefa0607.exe`.

## 5. The renderer (ReGPU on Direct3D 12)
`build_regpu.bat` builds `rexgpu-regpu.dll` (plus `regpu-dxc.exe`, the shader compile worker) from `regpu\` +
`third_party\ReGPU` and copies it beside the exe. It needs `fxc` on `PATH` (Windows SDK) and:
- `third_party\dxc\inc` and `third_party\dxc\bin\x64\dxcompiler.dll`, `dxil.dll`, `dxc.exe`: Microsoft's
  DirectXShaderCompiler release (github.com/microsoft/DirectXShaderCompiler, releases, `dxc_*.zip`, extracted into `third_party\dxc`).
- `third_party\FidelityFX\Kits\FidelityFX`: AMD FidelityFX SDK (github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK;
  FSR 1 headers, and `signedbin\` for FSR 3 / 4).
- Optional, NVIDIA DLSS / DLAA / DLSS 5 NR: NVIDIA's DLSS SDK (github.com/NVIDIA/DLSS) in `third_party\dlss`
  (`include\nvsdk_ngx.h`, `lib\...`). Without it the plugin builds without DLSS (and without `regpu-upscalers.dll` /
  `regpu-nr.dll`). DLSS 5 NR also needs `nvngx_dlssnr.dll` beside the exe at run time (`tools\windows\get_dlss5.ps1`
  looks for it in other NOBK ports on the PC; without it the build only warns).

Without `rexgpu-regpu.dll` the game uses the SDK's own Xenos renderer.

## 6. Run
Put the game's files (the folder with `default.xex` and `data0.big` ... `data6.big`) into `Game\` beside
`uefa0607.exe`, or start it with `--game_data_root=<folder>`. Saves and the shader cache go to `userdata\` beside the exe.

Checked on 17 Dec 2026 from a clean tree: SDK `bd833a2` built, codegen (387 files), `uefa0607.exe` and
`rexgpu-regpu.dll` built with Visual Studio 2026's clang; the game started to its intro and attract mode on Vulkan.
Checked again on 25 Dec 2026 after the move to Direct3D 12: the same SDK `bd833a2`, codegen, `uefa0607.exe` and `rexgpu-regpu.dll` built
from this tree; the game started on Direct3D 12 to its intro (the 230 shaders of its files compiled at the first start).

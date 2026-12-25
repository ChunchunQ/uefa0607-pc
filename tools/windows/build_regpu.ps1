# UEFA CL 06-07: builds the ReGPU renderer plugin on Direct3D 12 (regpu\ -> rexgpu-regpu.dll, third_party\ReGPU =
# ChunchunQ/ReGPU-nobk nobk-d3d12) against this project's .\sdk and copies it beside uefa0607.exe (out\build\win-amd64-release).
# Owner, 25 Dec 2026: back to D3D12 (the Vulkan build: build_regpu_vulkan.ps1, regpu_vulkan\, A/B only). From FIFA 07's script.
#   powershell -ExecutionPolicy Bypass -File tools\windows\build_regpu.ps1
# Needs: Visual Studio C++ tools with clang (as build_sdk.ps1), Python 3 as `py`, fxc (Windows SDK).
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path "$PSScriptRoot\..\..").Path
$WinSdk = "10.0.26100.0"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw "Visual Studio C++ tools not found" }
Import-Module "$vsPath\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vsPath -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64 -winsdk=$WinSdk" | Out-Null
foreach ($v in "INCLUDE", "LIB", "LIBPATH") {
  $parts = ([Environment]::GetEnvironmentVariable($v) -split ';') | Where-Object { $_ -and ($_ -notmatch 'Windows Kits\\10\\(include|lib)\\10\.' -or $_ -match [regex]::Escape($WinSdk)) }
  [Environment]::SetEnvironmentVariable($v, ($parts -join ';'))
}
function Run($exe, [string[]]$argv) {
  & $exe @argv
  if ($LASTEXITCODE -ne 0) { throw "$exe failed with exit code $LASTEXITCODE" }
}
if (-not (Get-Command py -ErrorAction SilentlyContinue)) { throw "Python 3 ('py') not found: install it from python.org" }
if (-not (Get-Command fxc -ErrorAction SilentlyContinue)) { throw "fxc not found on PATH (Windows SDK)" }

$Build = "$Root\out\build\regpu-d3d12"
$cfg = @("-S", "$Root\regpu", "-B", $Build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
  "-Drexglue_DIR=$Root\sdk\lib\cmake\rexglue", "-DCMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY=ON")
if (-not (Test-Path "$Build\CMakeCache.txt")) { $cfg += @("-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++") }
Run cmake $cfg
Run cmake @("--build", $Build, "--parallel")
$dest = "$Root\out\build\win-amd64-release"
if (Test-Path $dest) {
  Copy-Item "$Build\rexgpu-regpu.dll" "$dest\" -Force
  if (Test-Path "$Build\rexgpu-regpu.pdb") { Copy-Item "$Build\rexgpu-regpu.pdb" "$dest\" -Force }
  # DXC beside the exe (ReGPU compiles the translated shaders with it, in regpu-dxc.exe)
  foreach ($d in "dxcompiler.dll", "dxil.dll") { Copy-Item "$Root\third_party\dxc\bin\x64\$d" "$dest\" -Force }
  # DLSS / FSR 3 / FSR 4 module, the DXC worker, the DLSS5 NR bridge
  foreach ($f in "regpu-upscalers.dll", "regpu-dxc.exe", "regpu-nr.dll") { if (Test-Path "$Build\$f") { Copy-Item "$Build\$f" "$dest\" -Force } }
  if (Test-Path "$Root\third_party\dlss\lib\Windows_x86_64\rel\nvngx_dlss.dll") { Copy-Item "$Root\third_party\dlss\lib\Windows_x86_64\rel\nvngx_dlss.dll" "$dest\" -Force }
  # AMD FSR 3 / 4 runtimes (signedbin); frame generation stays off (no row, owner 22 Dec for the EA football ports)
  foreach ($f in "amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll") {
    $p = "$Root\third_party\FidelityFX\Kits\FidelityFX\signedbin\$f"; if (Test-Path $p) { Copy-Item $p "$dest\" -Force } }
}
# [dlss5] nvngx_dlssnr.dll in dist-extra\ and beside the exe (NEWS 24 Dec 17:18)
& powershell -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\get_dlss5.ps1"
Write-Host "OK: rexgpu-regpu.dll built"

# Builds the ReGPU renderer plugin (regpu\ -> rexgpu-regpu.dll; braaap-stututu/ReGPU main, Vulkan only) against this
# project's .\sdk and copies it with DXC's DLLs next to uefa0607.exe (out\build\win-amd64-release).
#   powershell -ExecutionPolicy Bypass -File tools\windows\build_regpu.ps1
# Needs: Visual Studio C++ tools with clang (as build_sdk.ps1), Python 3 as `py` (ReGPU embeds its compute shaders),
# third_party\dxc (Microsoft's DXC release: dxc.exe with SPIR-V output, dxcompiler.dll, dxil.dll),
# third_party\FidelityFX (FSR 1 headers). No Vulkan SDK: ReGPU loads Vulkan at run time (volk), headers in its tree.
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
if (-not (Test-Path "$Root\third_party\dxc\bin\x64\dxc.exe")) { throw "third_party\dxc\bin\x64\dxc.exe missing" }

$Build = "$Root\out\build\regpu-release"
$cfg = @("-S", "$Root\regpu", "-B", $Build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
  "-Drexglue_DIR=$Root\sdk\lib\cmake\rexglue", "-DCMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY=ON")
if (-not (Test-Path "$Build\CMakeCache.txt")) { $cfg += @("-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++") }
Run cmake $cfg
Run cmake @("--build", $Build, "--parallel")
$dest = "$Root\out\build\win-amd64-release"
if (Test-Path $dest) {
  Copy-Item "$Build\rexgpu-regpu.dll" "$dest\" -Force
  if (Test-Path "$Build\rexgpu-regpu.pdb") { Copy-Item "$Build\rexgpu-regpu.pdb" "$dest\" -Force }
  # The translated shaders are compiled to SPIR-V with DXC at run time (cached on disk).
  foreach ($d in "dxcompiler.dll", "dxil.dll") { Copy-Item "$Root\third_party\dxc\bin\x64\$d" "$dest\" -Force }
  if (Test-Path "$Root\third_party\dlss\lib\Windows_x86_64\rel\nvngx_dlss.dll") { Copy-Item "$Root\third_party\dlss\lib\Windows_x86_64\rel\nvngx_dlss.dll" "$dest\" -Force }
}
Write-Host "OK: rexgpu-regpu.dll built"

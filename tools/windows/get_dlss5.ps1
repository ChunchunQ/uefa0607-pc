# [dlss5] nvngx_dlssnr.dll for F1 > SETTINGS > DLSS5 NR: into this port's dist-extra\ (package.ps1 ships it) and beside the built exe.
# Taken from any NOBK port on this PC (<port>\dist-extra\, the folders beside this one), size and SHA-256 checked. build_regpu.ps1 runs it on
# every build, so a new port has the file from its first build. None on this PC: branch runtime-dlss5 of ChunchunQ/ReGPU-nobk (get.py there).
#   powershell -ExecutionPolicy Bypass -File tools\windows\get_dlss5.ps1        exit code 1 = not found
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path "$PSScriptRoot\..\..").Path
$Name = "nvngx_dlssnr.dll"; $Size = 276162560
$Sha = "CDFA6C1EC784867182164C7836F324F087B5C9F374D0C9FE46F54999FEABF3ED"
function Right($p) { (Test-Path -LiteralPath $p) -and ((Get-Item -LiteralPath $p).Length -eq $Size) }
$own = "$Root\dist-extra\$Name"
if (-not (Right $own)) {
  $up = Split-Path $Root; $up2 = Split-Path $up
  $places = @("$up\*\dist-extra\$Name"); if ($up2) { $places += "$up2\*\dist-extra\$Name", "$up2\*\*\dist-extra\$Name" }
  $found = Get-Item $places -ErrorAction SilentlyContinue | Where-Object { $_.Length -eq $Size } |
           Where-Object { (Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash -eq $Sha } | Select-Object -First 1
  if (-not $found) {
    Write-Warning "$Name not found in any port's dist-extra\: DLSS5 NR stays off. Get it from ChunchunQ/ReGPU-nobk, branch runtime-dlss5."
    exit 1
  }
  New-Item -ItemType Directory -Force "$Root\dist-extra" | Out-Null
  Copy-Item -LiteralPath $found.FullName -Destination $own -Force
  Write-Host "dlss5: $Name taken from $($found.FullName)"
}
$exe = "$Root\out\build\win-amd64-release"
if ((Test-Path $exe) -and -not (Right "$exe\$Name")) { Copy-Item -LiteralPath $own -Destination "$exe\" -Force; Write-Host "dlss5: $Name put beside the exe" }
Write-Host "dlss5: OK"
exit 0

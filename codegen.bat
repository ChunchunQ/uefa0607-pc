@echo off
rem ReXGlue codegen of assets\default.xex with .\sdk\bin\rexglue.exe (build_sdk.bat first). Log: codegen.log
cd /d "%~dp0"
if not exist "sdk\bin\rexglue.exe" (echo sdk\bin\rexglue.exe missing: run build_sdk.bat first & exit /b 1)
if not exist "assets\default.xex" (echo assets\default.xex missing: copy default.xex from your game folder, see BUILDING.md & exit /b 1)
"sdk\bin\rexglue.exe" codegen uefa0607_manifest.toml > codegen.log 2>&1
if errorlevel 1 (echo FAILED, see codegen.log & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\windows\fix_vpkd3d.ps1" >> codegen.log 2>&1
if errorlevel 1 (echo FAILED, see codegen.log & exit /b 1)
echo OK

@echo off
rem build_regpu: see BUILDING.md. Log: build_regpu.log
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\windows\build_regpu.ps1" > build_regpu.log 2>&1
if errorlevel 1 (echo FAILED, see build_regpu.log) else (echo OK)

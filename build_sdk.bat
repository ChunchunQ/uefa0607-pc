@echo off
rem build_sdk: see BUILDING.md. Log: build_sdk.log
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\windows\build_sdk.ps1" > build_sdk.log 2>&1
if errorlevel 1 (echo FAILED, see build_sdk.log) else (echo OK)

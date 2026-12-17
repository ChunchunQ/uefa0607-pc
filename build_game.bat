@echo off
rem build_game: see BUILDING.md. Log: build_game.log
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File ".\tools\windows\build_game.ps1" > build_game.log 2>&1
if errorlevel 1 (echo FAILED, see build_game.log) else (echo OK)

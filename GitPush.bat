@echo off
rem Double-click to add, commit and push this folder. Window stays open to show results.
powershell -NoLogo -ExecutionPolicy Bypass -File "%~dp0gitpush.ps1"
echo.
pause

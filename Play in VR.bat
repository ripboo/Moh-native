@echo off
rem Medal of Honor: Underground VR: start your VR runtime (SteamVR or the Meta app) first, with the headset and both controllers on
cd /d "%~dp0"
set EXE=mohuvr.exe
if not exist "%EXE%" set EXE=build\Release\mohuvr.exe
if not exist "%EXE%" (
    echo mohuvr.exe not found
    pause
    exit /b 1
)
start "" "%EXE%" --vr

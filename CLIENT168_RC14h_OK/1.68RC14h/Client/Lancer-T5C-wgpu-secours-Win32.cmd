@echo off
cd /d "%~dp0"
set "T5C_SDL3=0"
set "T5C_RENDERER=wgpu"
set "T5C_WGPU_BORDERLESS=0"
echo launcher: wgpu windowed without SDL3 - %date% %time%>>"%~dp0T5C-render.log"
start "" "%~dp0T4C.exe" --t5c-wgpu
if errorlevel 1 pause

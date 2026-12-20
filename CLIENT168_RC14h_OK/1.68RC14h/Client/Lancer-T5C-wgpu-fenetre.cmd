@echo off
cd /d "%~dp0"
set "T5C_RENDERER=wgpu"
set "T5C_WGPU_BORDERLESS=0"
start "" "%~dp0T4C.exe"

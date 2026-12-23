@echo off
setlocal
cd /d "%~dp0"
set "T5C_WORLD_CAPTURE=0"
set "T5C_WORLD_GPU_LIVE=1"
if /I "%~1"=="plein-ecran" (
    call "%~dp0Lancer-T5C-wgpu-plein-ecran.cmd"
) else (
    call "%~dp0Lancer-T5C-wgpu-fenetre.cmd"
)
endlocal

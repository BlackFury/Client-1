@echo off
setlocal
cd /d "%~dp0"
if not exist "%~dp0T4C.exe" (
  echo T4C.exe is missing from this directory.
  pause
  exit /b 1
)
if not exist "%~dp0t5c_wgpu_presenter.dll" (
  echo t5c_wgpu_presenter.dll is missing. Copy all files from the ZIP.
  pause
  exit /b 1
)
set "T5C_WORLD_CAPTURE=0"
set "T5C_WORLD_GPU_LIVE=1"
set "T5C_RENDERER=wgpu"
set "T5C_WGPU_BORDERLESS=0"
set "T5C_RENDER_FLAG=--t5c-wgpu"
set "T5C_DEBUG_FLAG="
if /I "%~1"=="debug" set "T5C_DEBUG_FLAG=--t5c-debug-overlay"
if /I "%~2"=="debug" set "T5C_DEBUG_FLAG=--t5c-debug-overlay"
if /I "%~2"=="plein-ecran" (
  set "T5C_WGPU_BORDERLESS=1"
  set "T5C_RENDER_FLAG=--t5c-wgpu-borderless"
)
if /I "%~1"=="plein-ecran" (
  set "T5C_WGPU_BORDERLESS=1"
  set "T5C_RENDER_FLAG=--t5c-wgpu-borderless"
)
rem Explicit switches survive UAC even if cmd's temporary environment does not.
set "T5C_HD_FLAGS="
if "%T5C_WORLD_HD%"=="1" set "T5C_HD_FLAGS=--t5c-hd"
if "%T5C_WORLD_HD_INVENTORY%"=="1" set "T5C_HD_FLAGS=%T5C_HD_FLAGS% --t5c-hd-inventory"
if "%T5C_WORLD_HD_V10_DIAGNOSTICS%"=="1" set "T5C_HD_FLAGS=%T5C_HD_FLAGS% --t5c-hd-v10-diagnostics"
if "%T5C_WORLD_HD_V11_DIAGNOSTICS%"=="1" set "T5C_HD_FLAGS=%T5C_HD_FLAGS% --t5c-hd-v11-classique"
if "%T5C_WORLD_HD_V11_CONTOURS%"=="0" if not "%T5C_WORLD_HD_V11_DIAGNOSTICS%"=="1" set "T5C_HD_FLAGS=%T5C_HD_FLAGS% --t5c-hd-v11-classique"
if "%T5C_WORLD_HD_V11_CONTOURS%"=="1" set "T5C_HD_FLAGS=%T5C_HD_FLAGS% --t5c-hd-v11-contours"
echo launcher: world live %T5C_RENDER_FLAG% --t5c-world-live %T5C_DEBUG_FLAG% %T5C_HD_FLAGS% - %date% %time%>>"%~dp0T5C-render.log"
if errorlevel 1 echo Cannot write T5C-render.log here. The client will try TEMP.
start "" "%~dp0T4C.exe" %T5C_RENDER_FLAG% --t5c-world-live %T5C_DEBUG_FLAG% %T5C_HD_FLAGS%
if errorlevel 1 pause
endlocal

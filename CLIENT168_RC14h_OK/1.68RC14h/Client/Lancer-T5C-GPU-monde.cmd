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
echo launcher: world live %T5C_RENDER_FLAG% --t5c-world-live %T5C_DEBUG_FLAG% - %date% %time%>>"%~dp0T5C-render.log"
if errorlevel 1 echo Cannot write T5C-render.log here. The client will try TEMP.
start "" "%~dp0T4C.exe" %T5C_RENDER_FLAG% --t5c-world-live %T5C_DEBUG_FLAG%
if errorlevel 1 pause
endlocal

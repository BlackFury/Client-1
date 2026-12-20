@echo off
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
echo launcher: wgpu DirectDraw surfaces fallback - %date% %time%>>"%~dp0T5C-render.log"
if errorlevel 1 echo Cannot write T5C-render.log here. The client will try TEMP.
set "T5C_SURFACES=directdraw"
set "T5C_RENDERER=wgpu"
set "T5C_WGPU_BORDERLESS=0"
start "" "%~dp0T4C.exe" --t5c-wgpu --t5c-dd-surfaces
if errorlevel 1 pause

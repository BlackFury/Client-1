@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File "%~dp0T5C-Releve-Bancs.ps1"
set "T5C_RELEVE_EXIT=%ERRORLEVEL%"
echo.
pause
exit /b %T5C_RELEVE_EXIT%

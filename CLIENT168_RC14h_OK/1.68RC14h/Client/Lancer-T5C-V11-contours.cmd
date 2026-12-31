@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
if not exist "T5C-HD.cmd" (
 echo T5C-HD.cmd absent. Utilise le dossier de ta copie T5C.
 pause
 exit /b 1
)
if not exist "Lancer-T5C-GPU-monde.cmd" (
 echo Lancer-T5C-GPU-monde.cmd absent. Installe la nouvelle version.
 pause
 exit /b 1
)
set "T5C_WORLD_HD_V11_DIAGNOSTICS=1"
set "T5C_WORLD_HD_V11_CONTOURS=1"
if /I "%~1"=="classique" set "T5C_WORLD_HD_V11_CONTOURS=0"
echo T5C V11: contours=%T5C_WORLD_HD_V11_CONTOURS% - voir hd-launch dans T5C-render.log.
call "%~dp0T5C-HD.cmd"
exit /b %errorlevel%

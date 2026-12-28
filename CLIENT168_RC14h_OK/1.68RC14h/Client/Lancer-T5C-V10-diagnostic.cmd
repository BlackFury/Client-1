@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
if not exist "T5C-HD.cmd" (
 echo Lanceur T5C-HD.cmd absent. Utilise le dossier de la copie V10.
 pause
 exit /b 1
)
if not exist "mods\t5c-personnages-v10\world\" (
 echo Pack V10 absent. Prepare la copie avec le kit graphique.
 pause
 exit /b 1
)
set "T5C_WORLD_HD_V10_DIAGNOSTICS=1"
echo T5C V10: diagnostic cible active, packs et lanceur existants conserves.
if /i "%~1"=="inventaire" (
 call "%~dp0T5C-HD.cmd" inventaire
) else (
 call "%~dp0T5C-HD.cmd"
)
exit /b %errorlevel%

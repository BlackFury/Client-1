@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
if not exist "T5C-render.log" (
 echo Journal absent. Lance Lancer-T5C-V10-diagnostic.cmd et entre dans le monde.
 pause
 exit /b 1
)
set "report=Bilan-V10-client.txt"
(
 echo T5C - V10 - Extraits du journal local
 echo Date locale : %date% %time%
 echo Build :
 if exist "T5C-build-commit.txt" type "T5C-build-commit.txt"
 echo.
 echo Le journal peut contenir plusieurs sessions ; compare les PID et les sessions.
 echo Les compteurs owned ne prouvent pas la composition finale.
 echo Les durees en us sont des mesures CPU et de file, pas des timestamps GPU.
 echo.
 findstr /l /c:"world-hd-v10:" /c:"world-hd-v10-cache:" /c:"async-render: worker" /c:"frame-performance" "T5C-render.log"
) > "%report%"
echo Bilan disponible : "%~dp0%report%"
echo Fais suivre ce fichier et des captures du jeu.
pause
exit /b 0

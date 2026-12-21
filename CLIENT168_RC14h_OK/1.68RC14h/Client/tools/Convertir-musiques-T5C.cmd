@echo off
cd /d "%~dp0"
py -3 "%~dp0Convertir-audio-T5C.py" --music
if errorlevel 1 echo Conversion incomplete. Consulte l'erreur precise ci-dessus.
pause

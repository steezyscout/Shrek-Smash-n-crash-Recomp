@echo off
rem Updates the game to the newest version (no disc image needed), or drag a ShrekSnC_Update.zip onto this file.
rem Update.cmd --undo goes back to the version before. See README.txt.
cd /d "%~dp0"
"tools\python\python.exe" "tools\scripts\update.py" %* & pause & exit /b

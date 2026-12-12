@echo off
setlocal
tasklist /FI "IMAGENAME eq obs64.exe" | findstr /I /C:"obs64.exe" >nul
if not errorlevel 1 (
  echo Close OBS Studio before installing.
  pause
  exit /b 1
)
if not exist "%~dp0nuyox-capture-analyzer\nuyox-capture-analyzer.dll" (
  echo Extract the complete ZIP before running this installer.
  pause
  exit /b 1
)
set "DEST=%ProgramData%\obs-studio\plugins\nuyox-capture-analyzer"
robocopy "%~dp0nuyox-capture-analyzer" "%DEST%" /E /R:1 /W:1
if errorlevel 8 (
  echo Installation failed. Run Install.cmd as administrator.
  pause
  exit /b 1
)
echo Installed. Start OBS 33.0.3 and open Docks - NuyoX Capture Analyzer.
pause

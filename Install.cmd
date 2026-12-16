@echo off
setlocal
if not exist "%~dp0plugin\bin\CueFrame.exe" goto source
"%~dp0plugin\bin\CueFrame.exe" --cli install
exit /b %errorlevel%

:source
if not exist "%~dp0tools\bootstrap.ps1" (
  echo Incomplete CueFrame archive. Extract the full Windows x64 release ZIP.
  exit /b 1
)
powershell.exe -NoProfile -NonInteractive -File "%~dp0tools\bootstrap.ps1"
exit /b %errorlevel%

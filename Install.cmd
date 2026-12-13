@echo off
setlocal
cd /d "%~dp0"
where codex.exe >nul 2>&1
if errorlevel 1 (
  echo Codex CLI was not found. Open plugin\bin\CueFrame.exe to run the recorder.
  pause
  exit /b 1
)
powershell.exe -NoProfile -NonInteractive -File "%~dp0tools\install.ps1"
if errorlevel 1 pause

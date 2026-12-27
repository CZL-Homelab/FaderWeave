@echo off
setlocal
cd /d "%~dp0"
if exist "%~dp0FaderWeave-Demo.html" (
  start "" "%~dp0FaderWeave-Demo.html"
  exit /b 0
)
where node.exe >nul 2>&1 || (
  echo Install Node.js 24 LTS from https://nodejs.org/ and retry.
  pause
  exit /b 1
)
node.exe start.mjs --open
if errorlevel 1 pause

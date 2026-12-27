@echo off
setlocal
cd /d "%~dp0"
where node.exe >nul 2>&1 || (
  echo Install Node.js 24 LTS from https://nodejs.org/ and retry.
  pause
  exit /b 1
)
echo Read-only. In Hydra, open Tools ^> Dashboards, then check Settings ^> Remote.
echo Do not share the local URL. Press Ctrl+C in this window to exit.
node.exe start.mjs --hydra --open
if errorlevel 1 pause

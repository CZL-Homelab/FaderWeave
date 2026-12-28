@echo off
setlocal
where node.exe >nul 2>nul
if errorlevel 1 (
  echo Install Node.js 24 for the optional remote controller. See docs\remote.md
  pause
  exit /b 1
)
if "%~1"=="" (
  node.exe "%~dp0services\start-remote.mjs" --setup
) else (
  node.exe "%~dp0services\start-remote.mjs" %*
)
if errorlevel 1 pause

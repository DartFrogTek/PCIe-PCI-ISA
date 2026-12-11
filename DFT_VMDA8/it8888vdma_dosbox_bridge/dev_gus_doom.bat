@echo off
rem Double-click: runs dev_gus_doom.ps1 as administrator and keeps the window open.
rem Arguments are passed on, e.g.  dev_gus_doom.bat -MaxUploads 0
net session >nul 2>&1
if %errorlevel% neq 0 (
  if "%~1"=="" (
    powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0'"
  ) else (
    powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0' -ArgumentList '%*'"
  )
  exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0dev_gus_doom.ps1" %*
echo.
pause
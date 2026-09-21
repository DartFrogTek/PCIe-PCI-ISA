@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_sign_deploy.ps1"
exit /b %ERRORLEVEL%

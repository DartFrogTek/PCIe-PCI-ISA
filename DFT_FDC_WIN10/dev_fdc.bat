@echo off
setlocal

set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"

powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ^
  "Start-Process powershell.exe -Verb RunAs -WorkingDirectory '%ROOT%' -ArgumentList '-NoExit','-NoProfile','-ExecutionPolicy','Bypass','-Command', '& { Set-Location ''%ROOT%''; Write-Host ''''; Write-Host ''=== DFT_FDC_WIN10 DEV SHELL ==='' -ForegroundColor Cyan; Write-Host ''Project: %ROOT%''; Write-Host ''''; pnputil /scan-devices; Write-Host ''''; Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like ''PCI\VEN_1283*'' } | Format-Table Status,Class,FriendlyName,InstanceId -AutoSize; Write-Host ''''; if (Test-Path ''.\dist\Debug_x64\dftfdcctl.exe'') { .\dist\Debug_x64\dftfdcctl.exe list; Write-Host ''''; .\dist\Debug_x64\dftfdcctl.exe --index 0 fdc-init-primary; Write-Host ''''; .\dist\Debug_x64\dftfdcctl.exe --index 0 probe-fdc } else { Write-Host ''ERROR: dist\Debug_x64\dftfdcctl.exe not found.'' -ForegroundColor Red }; Write-Host ''''; Write-Host ''Ready.'' -ForegroundColor Green; $global:ctl = ''.\dist\Debug_x64\dftfdcctl.exe'' }'"

exit /b
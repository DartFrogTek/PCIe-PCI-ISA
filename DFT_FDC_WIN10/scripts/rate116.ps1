# rate116.ps1 - READ ID at 250 / 300 / 500 kbps to find the rate the disk answers at.
#   .\rate116.ps1 [-Index 0]
param([int]$Index = 0)
$ErrorActionPreference = "Continue"
Set-Location $PSScriptRoot
$ctl = Join-Path $PSScriptRoot "dftfdcctl.exe"

foreach ($rate in 250, 300, 500) {
    Write-Host "`n==== $rate kbps ====" -ForegroundColor Cyan
    & (Join-Path $PSScriptRoot "fdc_bringup.ps1") -Index $Index -Rate $rate | Out-Null
    & $ctl --index $Index recal
    1..3 | ForEach-Object { & $ctl --index $Index read-id 0 }
    & $ctl --index $Index read-id 1
}
Write-Host "`nGood = '00 00 00 C H R 02' with R changing. ST1=01 everywhere = no address marks seen (clock/cable/drive), not a rate problem."

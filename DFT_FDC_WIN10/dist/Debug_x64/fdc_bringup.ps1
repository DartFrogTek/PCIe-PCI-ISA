# fdc_bringup.ps1 - bring the FDC to a known state after a driver (re)install.
# Dot-source or call from the other scripts; safe to run on its own.
#   .\fdc_bringup.ps1 [-Index 0] [-Rate 250|300|500]
# Uses the manual DOR/CCR reset sequence (no base+4 write) that is known-good on
# the DTK PII-101 behind the ISA8888.
param(
    [int]$Index = 0,
    [ValidateSet(250, 300, 500)][int]$Rate = 250
)
$ErrorActionPreference = "Continue"
Set-Location $PSScriptRoot
$ctl = Join-Path $PSScriptRoot "dftfdcctl.exe"
$ccr = @{ 250 = 0x02; 300 = 0x01; 500 = 0x00 }[$Rate]
$geo = @{ 250 = "360k-250"; 300 = "360k"; 500 = "1200k" }[$Rate]

& $ctl version
& $ctl --index $Index fdc-init-primary
& $ctl --index $Index geometry $geo
& $ctl --index $Index transfer pio

& $ctl --index $Index raw-out 0x83f2 0x00 | Out-Null     # DOR: reset, motors off
Start-Sleep -Milliseconds 50
& $ctl --index $Index raw-out 0x83f7 $ccr | Out-Null     # CCR: data rate
& $ctl --index $Index raw-out 0x83f2 0x0c | Out-Null     # DOR: release reset
Start-Sleep -Milliseconds 100
1..4 | ForEach-Object { & $ctl --index $Index sense | Out-Null }

& $ctl --index $Index raw-out 0x83f5 0x03 | Out-Null     # SPECIFY
& $ctl --index $Index raw-out 0x83f5 0xdf | Out-Null
& $ctl --index $Index raw-out 0x83f5 0x21 | Out-Null     # HLT=0x10, ND=1

& $ctl --index $Index raw-out 0x83f2 0x1c | Out-Null     # motor 0 on
Start-Sleep -Seconds 2

Write-Host ("MSR after bring-up (want 80) @ {0} kbps: " -f $Rate) -NoNewline -ForegroundColor Cyan
& $ctl --index $Index raw-in 0x83f4

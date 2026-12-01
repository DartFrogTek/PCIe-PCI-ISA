# dump116.ps1 - full retrying PIO image dump after test116 is clean.
#   .\dump116.ps1 [-Index 0] [-Rate 250|300|500] [-Out disk360_117.img] [-Retries 20]
param(
    [int]$Index = 0,
    [ValidateSet(250, 300, 500)][int]$Rate = 250,
    [string]$Out = "disk360_117.img",
    [int]$Retries = 20
)
$ErrorActionPreference = "Continue"
Set-Location $PSScriptRoot
$ctl = Join-Path $PSScriptRoot "dftfdcctl.exe"
$geo = @{ 250 = "360k-250"; 300 = "360k"; 500 = "1200k" }[$Rate]

& (Join-Path $PSScriptRoot "fdc_bringup.ps1") -Index $Index -Rate $Rate
& $ctl --index $Index recal
& $ctl --index $Index dump-image $geo $Out $Retries
Write-Host "`nbadmap: $Out.badmap.txt"

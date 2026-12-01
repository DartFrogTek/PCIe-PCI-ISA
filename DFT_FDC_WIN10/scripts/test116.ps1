# test116.ps1 - first sector reads on the pass-1.16+ read path, with compare.
#   .\test116.ps1 [-Index 0] [-Rate 250|300|500] [-Ref .\disk360_best_pio.img]
param(
    [int]$Index = 0,
    [ValidateSet(250, 300, 500)][int]$Rate = 250,
    [string]$Ref = "disk360_best_pio.img"
)
$ErrorActionPreference = "Continue"
Set-Location $PSScriptRoot
$ctl = Join-Path $PSScriptRoot "dftfdcctl.exe"

& (Join-Path $PSScriptRoot "fdc_bringup.ps1") -Index $Index -Rate $Rate
& $ctl --index $Index recal
& $ctl --index $Index read-id 0

Write-Host "`n==== read-sector tests ====" -ForegroundColor Cyan
foreach ($lba in 0, 1, 18) {
    & $ctl --index $Index read-sector $lba (".\p116_lba{0:d3}.bin" -f $lba)
}

Write-Host "`n==== compare vs $Ref ====" -ForegroundColor Cyan
$img = Join-Path $PSScriptRoot $Ref
if (Test-Path $img) {
    $refBytes = [System.IO.File]::ReadAllBytes($img)
    foreach ($n in 0, 1, 18) {
        $f = Join-Path $PSScriptRoot ("p116_lba{0:d3}.bin" -f $n)
        if (-not (Test-Path $f)) { Write-Host ("lba{0}: not written (read failed)" -f $n); continue }
        $got = [System.IO.File]::ReadAllBytes($f)
        $same = ($got.Length -eq 512)
        if ($same) { for ($i = 0; $i -lt 512; $i++) { if ($got[$i] -ne $refBytes[$n * 512 + $i]) { $same = $false; break } } }
        Write-Host ("lba{0}: {1}" -f $n, $(if ($same) { "IDENTICAL" } else { "DIFFERENT" }))
    }
} else {
    Write-Host "no $Ref next to the script; skipping compare"
}

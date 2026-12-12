# pgus_set_sb_mode_safe.ps1
# Set the PicoGUS boot mode to Sound Blaster (5) and save it, then restore the
# bridges.  The smallest variation of pgus_set_gus_mode_safe.ps1 (2026-12-12):
#
#   same as the GUS script : bridge-iowin x2, cfgwrite 0x60 4 0xe20081d0,
#                            pgus-write8 0x03 <mode>, pgus-write8 0xE1 0xFF,
#                            no CMD_REBOOT, restore_8888_8893_min.ps1 at the end
#   different              : the reads before any write are it8888ctl_dev.exe
#                            pgus-check (timed; stops at 20 ms or more or FF),
#                            and the script stops WITHOUT WRITING unless the
#                            firmware is v4.1.1 in the expected mode and the SB
#                            settings are 220h / IRQ 5 / DMA 1 (it never writes
#                            port, IRQ or DMA); every step is logged to disk
#                            before it runs; the shared boot marker is checked
#                            and written; 2 s of quiet after the save (the card
#                            erases a flash sector then and stalls the bus).
#
# Run elevated on a FRESH BOOT, before any other card setup (no dev_gus_doom,
# no dev_sb_setup, no it8888ctl init this boot), with DOSBox-X closed:
#
#   cd C:\Users\Neptune\Documents\GitHub\PCIe-PCI-ISA\DFT_VMDA8\it8888vdma_win10_predosbox
#   powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -WhatIf
#   powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1
#
# Then shut down, switch the power off at the wall or PSU switch for 30 s,
# and boot.  Back to GUS mode later, the same way:
#
#   powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -BackToGus
#
# Protocol checked against polpo/picogus tag v4.1.1 (commit 74f57e5):
# control port 1D0h, knock CCh, select, value on 1D2h (1D1h low byte);
# CMD_BOOTMODE 03h (GUS_MODE 1, SB_MODE 5), CMD_SAVE E1h, CMD_REBOOT E2h;
# the boot loader picks the firmware from the saved startupMode at power-on.

param(
    [switch]$BackToGus,
    [switch]$WhatIf,
    [string]$CheckLogForTest = ""   # dry runs only: parse this pgus-check log instead of running it
)

$ErrorActionPreference = "Stop"
$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$Ctl    = Join-Path $here "dist\Debug_x64\it8888ctl.exe"
$CtlDev = Join-Path $here "tools\it8888ctl\x64\Debug\it8888ctl_dev.exe"
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$stamp  = Get-Date -Format "yyyyMMdd-HHmmss"
$logf   = Join-Path $here "pgus-mode-$stamp.log"
$chkLog = Join-Path $here "pgus-check-$stamp.log"
$dry    = $WhatIf -or $CheckLogForTest

if ($BackToGus) { $toMode = 1; $toName = "GUS"; $fromMode = 5; $fromFw = "picogus-sb v4.1.1"; $toFw = "picogus-gus v4.1.1" }
else            { $toMode = 5; $toName = "SB";  $fromMode = 1; $fromFw = "picogus-gus v4.1.1"; $toFw = "picogus-sb v4.1.1" }

# Every line goes to the log file before the step it names runs (Add-Content
# opens, writes and closes the file each time, so it is on disk).
function Log([string]$s) {
    $line = "{0}  {1}" -f (Get-Date -Format "HH:mm:ss.fff"), $s
    Write-Host $line
    if (-not $dry) { Add-Content -Path $logf -Value $line -Encoding UTF8 }
}
function Stop-Here([string]$why) {
    Log "STOP: $why"
    Log "end: nothing more was sent to the card. $(if ($script:opened) { 'Bridges restored.' })"
    if ($script:opened -and -not $dry) { & powershell -ExecutionPolicy Bypass -File (Join-Path $here "restore_8888_8893_min.ps1") }
    exit 1
}
function Ctl([string]$exe, [string[]]$a) {
    Log "> $(Split-Path -Leaf $exe) $($a -join ' ')"
    if ($dry) { return "" }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $r = (& $exe @a 2>&1 | Out-String).TrimEnd()
    $sw.Stop()
    if ($r) { $r -split "`r?`n" | ForEach-Object { Log "    $_" } }
    Log ("    exit {0}, {1} ms (whole program run)" -f $LASTEXITCODE, $sw.ElapsedMilliseconds)
    if ($LASTEXITCODE -ne 0) { Stop-Here "it8888ctl failed: $($a -join ' ') exit=$LASTEXITCODE" }
    return $r
}

$script:opened = $false
Log "pgus_set_sb_mode_safe: set the PicoGUS boot mode to $toName ($toMode) and save$(if ($WhatIf) { ' (-WhatIf: nothing is run)' })$(if ($CheckLogForTest) { ' (test: parsing ' + $CheckLogForTest + ')' })"
if (-not $dry) { Log "log: $logf" }

# --- checks before anything touches the hardware ---------------------------
foreach ($p in @($Ctl, $CtlDev, (Join-Path $here "restore_8888_8893_min.ps1"))) {
    if (-not (Test-Path $p)) { Stop-Here "missing $p" }
}
if (-not $dry -and (Get-Process dosbox-x, it8888ctl, it8888ctl_dev -ErrorAction SilentlyContinue)) {
    Stop-Here "close DOSBox-X and it8888ctl first (the driver allows one user at a time)"
}
$boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString("o")
if (Test-Path $mark) {
    $mw = (Get-Content $mark -Raw).Trim() -split '\s+'
    if ($mw[0] -eq $boot) {
        Stop-Here "card setup already ran this boot ($(if ($mw.Count -gt 1) { $mw[1] } else { 'gus' })). Opening the bridge windows a second time in one boot froze the PC on 2026-12-11. Shut down, power off, boot, and run this script first."
    }
}
Log "boot ${boot}: no card setup has run this boot (marker $mark)"

# --- 1. windows: as pgus_set_gus_mode_safe.ps1 ------------------------------
# From here on, the marker says this boot belongs to the mode switch, so
# neither dev_gus_doom.ps1 nor dev_sb_setup.ps1 opens the windows again.
if (-not $dry) { "$boot pgus-mode" | Set-Content $mark }
Log "marker: $boot pgus-mode"
$script:opened = $true
Log "step 1: open the high bridge window only (as the GUS script)"
Ctl $Ctl @("bridge-iowin", "0", "28", "3", "0x8000", "0x8fff") | Out-Null
Ctl $Ctl @("bridge-iowin", "3", "0", "0", "0x8000", "0x8fff") | Out-Null
Log "step 2: map the PicoGUS control port 1D0h at 81D0h (cfg60; replaces the GUS 240h window for this boot)"
Ctl $Ctl @("cfgwrite", "0x60", "4", "0xe20081d0") | Out-Null

# --- 2. read-only check -----------------------------------------------------
Log "step 3: read-only check (timed; stops at the first access of 20 ms or more): protocol, firmware string, boot mode, SB settings"
if ($CheckLogForTest) { $chk = Get-Content $CheckLogForTest -Raw }
else {
    Log "> it8888ctl_dev.exe pgus-check log=$chkLog"
    $chk = ""
    if (-not $WhatIf) {
        $chk = (& $CtlDev pgus-check "log=$chkLog" 2>&1 | Out-String)
        $rc = $LASTEXITCODE
        $chk -split "`r?`n" | Where-Object { $_.Trim() } | ForEach-Object { Log "    $($_.Trim())" }
        if ($rc -ne 0) { Stop-Here "pgus-check exit $rc (1 = slow or refused access, 4 = no card answering). See $chkLog." }
    }
}
if (-not $WhatIf) {
    if ($chk -notmatch "end: pgus-check OK") {
        $why = $(if ($chk -match "end: pgus-check (.*)") { $Matches[1].Trim() } else { "no end line" })
        Stop-Here "pgus-check did not end OK: $why"
    }
    $v = @{}
    foreach ($k in "protocol", "fwstring", "bootmode", "sbport", "sbirq", "sbdma", "sbtype") {
        if ($chk -match "$k=([^\s(]+(?: v[0-9.]+)?)") { $v[$k] = $Matches[1] } else { Stop-Here "pgus-check gave no $k value" }
    }
    Log ("card: protocol {0}, firmware '{1}', boot mode {2}, SB port {3}h type {4} IRQ {5} DMA {6}" -f $v.protocol, $v.fwstring, $v.bootmode, $v.sbport, $v.sbtype, $v.sbirq, $v.sbdma)
    if ($v.protocol -ne "4") { Stop-Here "protocol $($v.protocol), expected 4 (PicoGUS v4.1.1)" }
    if ($v.fwstring -eq $toFw -and $v.bootmode -eq "$toMode") { Stop-Here "the card already runs '$toFw' in mode ${toMode}: nothing to do" }
    if ($v.fwstring -ne $fromFw) { Stop-Here "firmware string '$($v.fwstring)', expected '$fromFw'" }
    if ($v.bootmode -ne "$fromMode") { Stop-Here "boot mode $($v.bootmode), expected $fromMode" }
    if (-not $BackToGus -and ($v.sbport -ne "220" -or $v.sbirq -ne "5" -or $v.sbdma -ne "1")) {
        Stop-Here "SB settings are port $($v.sbport)h IRQ $($v.sbirq) DMA $($v.sbdma), not 220h / 5 / 1. Not changed: decide first."
    }
    Log "check OK"
}

# --- 3. the two writes: as pgus_set_gus_mode_safe.ps1 -----------------------
Log "step 4: WRITE CMD_BOOTMODE (03h) = $toMode ($toName): knock CCh and select 03h at 81D0h, then $toMode at 81D2h"
Ctl $Ctl @("pgus-write8", "0x03", ("0x{0:X2}" -f $toMode)) | Out-Null
Log "step 5: WRITE CMD_SAVE (E1h) = FFh: the card stores its settings in flash"
Ctl $Ctl @("pgus-write8", "0xE1", "0xFF") | Out-Null
Log "step 6: 2 s with nothing on the bus (flash erase and write on the card); no CMD_REBOOT, no reads of the card after the save"
if (-not $dry) { Start-Sleep -Seconds 2 }

# --- 4. restore: as pgus_set_gus_mode_safe.ps1 ------------------------------
Log "step 7: restore the bridge windows (write-only, restore_8888_8893_min.ps1)"
if (-not $dry) { & powershell -ExecutionPolicy Bypass -File (Join-Path $here "restore_8888_8893_min.ps1") }
$script:opened = $false
Log "end: boot mode $toName saved, no freeze. Now shut down Windows, switch the power off at the wall or PSU switch for 30 s, then boot."

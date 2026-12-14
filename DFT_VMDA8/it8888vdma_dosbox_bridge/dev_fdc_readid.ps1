# dev_fdc_readid.ps1: first floppy test on the it8888vdma driver (2026-12-14).
#
# Goal: prove the 14.318 MHz oscillator (B30/OSC) fixed the "missing address
# mark" (ST1=01) seen at every data rate in pass 1.17, with NO driver change,
# NO DMA and NO IRQ.  It only uses it8888ctl `in` / `out` on the FDC ports.
# READ ID has no data phase, so the per-process port access speed does not
# matter: the 765 waits for the host between command and result bytes.
#
# What it does:
#   1. Once per boot (the shared boot marker, same gates as dev_sb_setup.ps1):
#      init, bridge-iowin 0/3 for 8000-8FFF, cfg5C = E3008340 (as GUS/SB, so
#      the proven layout is unchanged), cfg60 = E30087F0 (FDC 3F0h-3F7h at
#      87F0h: 8 ports, fast, alias off; the card decodes 10 address bits and
#      87F0h & 3FFh = 3F0h), aspm off.  cfg58 is not written.
#      87F0h, not the old 83F0h: 8380h-83FFh is the IT8888's own DDMA block
#      under it8888vdma (channel 7 sits at 83F0h).
#   2. FDC reset, SPECIFY (non-DMA), motor A on, RECALIBRATE twice,
#      SENSE INTERRUPT after each (polled: the rev 00 board has no IRQ line).
#   3. READ ID on head 0 and head 1 at 500, 300 and 250 kbps.
#
# DOR bit 3 (the FDC's DRQ/IRQ output enable) stays 0 for the whole run, so
# the FDC never drives DREQ2; no DMA channel is armed or unmasked.  Every FDC
# write is preceded by an MSR read (765 protocol), so there are no back-to-back
# card writes.  No config access after the first FDC port access.
#
# Run elevated, after a full power-off (wall/PSU switch 30 s) and boot, with
# DOSBox-X closed, the DTK PII-101 in the ISA8888 slot, the TEAC drive cabled
# as drive A, and a known-good disk in the drive:
#
#   cd C:\Users\Neptune\Documents\GitHub\PCIe-PCI-ISA\DFT_VMDA8\it8888vdma_dosbox_bridge
#   .\dev_fdc_readid.ps1 -DryRun
#   .\dev_fdc_readid.ps1
#   .\dev_fdc_readid.ps1 -Cylinder 4    # READ ID away from track 0
#   .\dev_fdc_readid.ps1 -DorGate      # DOR bit 3 on, as the September driver did
#
# Running it again in the same boot skips setup and repeats only the FDC test.

param(
    [int]$Cylinder = 0,        # physical cylinder for READ ID (after recal; 360K disk in a 1.2M drive: logical x2)
    [switch]$DorGate,          # DOR bit 3 on (1C/0C), as the September driver did; DREQ2 then idles low, ch2 stays masked
    [switch]$KeepAspm,
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$ctl    = Join-Path $here "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
$ctlDev = Join-Path $here "..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe"
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$logf   = Join-Path $here ("fdc-readid-{0}.log" -f (Get-Date -Format "yyyyMMdd-HHmmss"))

$B   = 0x87F0          # FDC base as the CPU sees it
$DOR = $B + 2
$MSR = $B + 4
$FIF = $B + 5
$CCR = $B + 7
$DSR = $B + 4
$gate = $(if ($DorGate) { 0x08 } else { 0x00 })
function Set-Rate([int]$code) {
    $null = InB $MSR
    OutB $CCR $code
    # No base+4 (DSR) write: on the DTK PII-101 it lands as a command byte
    # (2026-12-14 03:05: MSR went to D0, an invalid-command result pending),
    # which is why a reset that wrote DSR looked like a hang.
    $null = InB $MSR
}

function Invoke-Native([string]$exe, [string[]]$a) {
    $ErrorActionPreference = "Continue"
    $o = & $exe @a 2>&1 | ForEach-Object { if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message } else { "$_" } }
    return (($o | Out-String).TrimEnd())
}
function Say([string]$s) {
    $line = "{0}  {1}" -f (Get-Date -Format "HH:mm:ss.fff"), $s
    Write-Host $line
    if (-not $DryRun) { Add-Content -Path $logf -Value $line -Encoding UTF8 }
}
function Finish([int]$code) { if ($DryRun) { Write-Host "(dry run: nothing was run, no marker written)" }; exit $code }
function Check-Exit([string]$what) {
    if ($LASTEXITCODE -eq 4) { Say "BUSY (exit 4) at $what : another program has the it8888vdma driver. Close it and run this again. Not a wedge."; Finish 1 }
    if ($LASTEXITCODE -eq 6) { Say "STOPPED (exit 6) at $what : the driver measured a slow access and stopped all card access. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
    if ($LASTEXITCODE -ne 0) { Say "FAILED (exit $LASTEXITCODE) at $what. Stopping. Power off at the wall for 30 s before trying again."; Finish 1 }
}
function Ctl([string]$exe, [string[]]$a) {
    Say "> $(Split-Path -Leaf $exe) $($a -join ' ')"
    if ($DryRun) { return "" }
    $r = Invoke-Native $exe $a
    if ($r) { $r -split "`r?`n" | ForEach-Object { Say "    $_" } }
    Check-Exit ($a -join ' ')
    return $r
}

# ---- FDC port helpers (one it8888ctl process per access) ----
$script:fake = 0x80
function InB([int]$port) {
    if ($DryRun) { Say ("  in  {0:X4}" -f $port); return $script:fake }
    $r = Invoke-Native $ctl @("in", ("0x{0:x}" -f $port), "1")
    Check-Exit ("in 0x{0:x}" -f $port)
    if ($r -match '=0x([0-9a-fA-F]+)') { return [Convert]::ToInt32($Matches[1], 16) }
    Say "cannot parse: $r"; Finish 1
}
function OutB([int]$port, [int]$val) {
    Say ("  out {0:X4} <- {1:X2}" -f $port, $val)
    if ($DryRun) { return }
    $null = Invoke-Native $ctl @("out", ("0x{0:x}" -f $port), "1", ("0x{0:x}" -f $val))
    Check-Exit ("out 0x{0:x}" -f $port)
}
# Wait until MSR & mask == want.  Returns the last MSR, or -1 on timeout.
function Wait-Msr([int]$mask, [int]$want, [int]$ms) {
    if ($DryRun) { $null = InB $MSR; return $want }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    do {
        $m = InB $MSR
        if ($m -eq 0xFF) { Say "MSR reads FF: nothing answers at 3F0h through 87F0h (card not decoding, or window not set). Stopping."; Finish 1 }
        if (($m -band $mask) -eq $want) { return $m }
    } while ($sw.ElapsedMilliseconds -lt $ms)
    Say ("  MSR timeout: last {0:X2}, wanted (MSR & {1:X2}) = {2:X2}" -f $m, $mask, $want)
    return -1
}
# One command byte: RQM=1, DIO=0 first.
function Send([int]$b) {
    if ((Wait-Msr 0xC0 0x80 500) -lt 0) { return $false }
    OutB $FIF $b
    return $true
}
function Send-Cmd([int[]]$bytes) {
    foreach ($b in $bytes) { if (-not (Send $b)) { return $false } }
    return $true
}
# Result phase: read while RQM=1, DIO=1, CB=1 (D0h).
function Read-Result([int]$max, [int]$firstMs) {
    $res = @()
    $wait = $firstMs
    while ($res.Count -lt $max) {
        $m = Wait-Msr 0xD0 0xD0 $wait
        if ($m -lt 0) { break }
        $res += (InB $FIF)
        $wait = 200
    }
    return ,$res
}
function Hex([int[]]$a) { return (($a | ForEach-Object { "{0:X2}" -f $_ }) -join ' ') }
function Sense-Int() {
    if (-not (Send-Cmd @(0x08))) { return @() }
    return (Read-Result 2 500)
}

Say "=== ISA8888 floppy READ ID test (it8888vdma, no DMA)$(if ($DryRun) { ' (DRY RUN)' }) ==="
if (-not $DryRun) { Say "log: $logf" }
foreach ($p in @($ctl, $ctlDev)) { if (-not (Test-Path $p)) { Say "MISSING: $p"; Finish 1 } }
if (-not $DryRun -and (Get-Process dosbox-x, it8888ctl, it8888ctl_dev -ErrorAction SilentlyContinue)) {
    Say "Close DOSBox-X and it8888ctl first (the driver allows one user at a time)."; Finish 1
}

# ---- once-per-boot setup (same gates as dev_sb_setup.ps1) ----
$bootEv = Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-Boot'; Id=27} -MaxEvents 1 -ErrorAction SilentlyContinue
if ($bootEv) { $boot = $bootEv.TimeCreated.ToString("o"); $bootType = [int]$bootEv.Properties[0].Value }
else { $boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString("o"); $bootType = -1 }
if ($env:ISA8888_TEST_BOOT) { $tb = $env:ISA8888_TEST_BOOT -split '\|'; $boot = $tb[0]; $bootType = [int]$tb[1] }
if ($bootType -gt 0) {
    Say "This power-on was a Windows Fast Startup resume (boot type $bootType). Do a full shutdown instead: run  shutdown /s /t 0  then switch off at the wall for 30 s, and boot."
    Finish 1
}
$doSetup = $true
if (Test-Path $mark) {
    $mw = (Get-Content $mark -Raw).Trim() -split '\s+'
    $what = $(if ($mw.Count -gt 1) { $mw[1] } else { "gus" })
    if ($mw[0] -eq $boot) {
        if ($what -eq "fdc") { Say "FDC setup already ran this boot; repeating only the FDC test."; $doSetup = $false }
        else {
            Say "This boot was already set up for '$what'. A second init + bridge-iowin in one boot froze the PC (2026-12-11). Shut down, power off fully, boot, then run this first."
            Finish 1
        }
    }
}

Say "> $(Split-Path -Leaf $ctlDev) state"
if (-not $DryRun) {
    $sr = Invoke-Native $ctlDev @("state"); $sc = $LASTEXITCODE
    if ($sr) { $sr -split "`r?`n" | ForEach-Object { Say "    $_" } }
    if ($sc -eq 4) { Say "BUSY: another program has the driver. Close it and run this again. Not a wedge."; Finish 1 }
    if ($sc -eq 5) { Say "A program exited with a DMA channel armed. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
    if ($sc -eq 6) { Say "The driver's slow stop is latched. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
}

if ($doSetup) {
    Say "> $(Split-Path -Leaf $ctlDev) alive"
    if (-not $DryRun) {
        $ar = Invoke-Native $ctlDev @("alive"); $ac = $LASTEXITCODE
        if ($ar) { $ar -split "`r?`n" | ForEach-Object { Say "    $_" } }
        if ($ac -ne 0) { Say "The IT8888 is not answering normally (alive exit $ac). Nothing else was sent. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
    }
    Say "Card setup (first run this boot):"
    Ctl $ctl @("init") | Out-Null
    Ctl $ctl @("bridge-iowin", "0", "28", "3", "0x8000", "0x8fff") | Out-Null
    Ctl $ctl @("bridge-iowin", "3", "0", "0", "0x8000", "0x8fff") | Out-Null
    Say "Windows: cfg5C = E3008340 (unchanged from the GUS/SB layout), cfg60 = E30087F0 (FDC 3F0h-3F7h at 87F0h). cfg58 is not written."
    Ctl $ctl @("cfgwrite", "0x5C", "4", "0xe3008340") | Out-Null
    Ctl $ctl @("cfgwrite", "0x60", "4", "0xe30087f0") | Out-Null
    Ctl $ctl @("cfgread", "0x60", "4") | Out-Null
    if (-not $DryRun) { "$boot fdc" | Set-Content $mark }
    Say "marker: $boot fdc"
    if (-not $KeepAspm) {
        Say "> it8888ctl_dev.exe aspm off"
        if (-not $DryRun) {
            $r = Invoke-Native $ctlDev @("aspm", "off")
            $r -split "`r?`n" | Where-Object { $_ -match 'link control|writing|read back|already|refus|fail|cannot' } |
                ForEach-Object { Say ($_ -replace '^\s*[0-9.]+ ms\s+', '  ') }
        }
    }
}

# ---- FDC test.  No config access from here on. ----
Say ("--- FDC at 87F0h (DOR gate {0}) ---" -f $(if ($DorGate) {'on'} else {'off'}))
$m0 = InB $MSR
Say ("first MSR read: {0:X2} (FF = nothing decoding)" -f $m0)
if ($m0 -eq 0xFF) { Say "Nothing answers at 87F4h. Check the card is seated and the window (cfg60) read back E30087F0. Stopping."; Finish 1 }

Say "reset: DOR 00 (reset, motors off, DMA/IRQ gate off), CCR 00, DOR 04 (run, no motor, gate off)"
OutB $DOR 0x00
Start-Sleep -Milliseconds 50
Set-Rate 0x00
OutB $DOR (0x04 -bor $gate)
Start-Sleep -Milliseconds 100
for ($i = 0; $i -lt 4; $i++) { $r = Sense-Int; Say ("  sense int {0}: {1}" -f $i, (Hex $r)) }

Say "SPECIFY 03 DF 21 (SRT/HUT, HLT=10h, ND=1 non-DMA)"
if (-not (Send-Cmd @(0x03, 0xDF, 0x21))) { Say "SPECIFY not accepted. Stopping."; Finish 1 }

Say "motor A on: DOR 14 (gate stays off)"
$null = InB $MSR
OutB $DOR (0x14 -bor $gate)
Start-Sleep -Seconds 1

for ($k = 1; $k -le 2; $k++) {
    Say "RECALIBRATE drive 0 (pass $k)"
    if (-not (Send-Cmd @(0x07, 0x00))) { Say "RECALIBRATE not accepted. Stopping."; Finish 1 }
    # The drive 0 busy bit (MSR bit 0) stays set until SENSE INTERRUPT is
    # issued, so wait a fixed time instead (77 steps at <= 8 ms is ~0.6 s).
    Start-Sleep -Milliseconds 1000
    $r = Sense-Int
    Say ("  sense int: {0}   (want 20 00: seek end, cylinder 0)" -f (Hex $r))
}

if ($Cylinder -gt 0) {
    Say "SEEK drive 0 head 0 to physical cylinder $Cylinder"
    if (-not (Send-Cmd @(0x0F, 0x00, $Cylinder))) { Say "SEEK not accepted. Stopping."; Finish 1 }
    Start-Sleep -Milliseconds 1000
    $r = Sense-Int
    Say ("  sense int: {0}   (want 20 {1:X2})" -f (Hex $r), $Cylinder)
    Start-Sleep -Milliseconds 20
}

$rates = @(@{k=500; c=0x00}, @{k=300; c=0x01}, @{k=250; c=0x02})
$good = 0
foreach ($rt in $rates) {
    foreach ($hd in 0, 1) {
        Set-Rate $rt.c
        Start-Sleep -Milliseconds 20
        if (-not (Send-Cmd @(0x4A, ($hd -shl 2)))) { Say "READ ID not accepted. Stopping."; Finish 1 }
        $r = Read-Result 7 2000
        $verdict = "short result"
        if ($r.Count -eq 7) {
            if ((($r[0] -band 0xC0) -eq 0) -and $r[1] -eq 0 -and $r[2] -eq 0) { $verdict = "OK  C=$($r[3]) H=$($r[4]) R=$($r[5]) N=$($r[6])"; $good++ }
            elseif ($r[1] -band 0x01) { $verdict = "missing address mark (ST1=01)" }
            else { $verdict = "error" }
        }
        Say ("READ ID {0} kbps head {1}: {2}   -> {3}" -f $rt.k, $hd, (Hex $r), $verdict)
    }
}

Say "motor off: DOR 04"
$null = InB $MSR
OutB $DOR (0x04 -bor $gate)
$null = InB $MSR
Say "end: $good of 6 READ IDs clean. Expected for a 360K disk in the TEAC FD-55GFR: clean at 300 kbps (and often at 250 too); a 1.2M disk: clean at 500."
Finish 0

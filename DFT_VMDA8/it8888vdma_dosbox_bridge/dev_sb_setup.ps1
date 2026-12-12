# dev_sb_setup.ps1: once-per-boot IT8888 setup for the PicoGUS in Sound
# Blaster mode (2026-12-12).  It replaces `start_isa8888.ps1 -Card sb`, which
# is not part of the SB procedure (the person remembers the earlier SB freeze
# there).  Modelled line by line on the card setup in dev_gus_doom.ps1, which
# has run every boot for days:
#
#   dev_gus_doom.ps1 (GUS)              dev_sb_setup.ps1 (SB)
#   ----------------------------------  ----------------------------------
#   it8888ctl init                      the same
#   bridge-iowin 0 28 3 0x8000 0x8fff   the same
#   bridge-iowin 3 0 0 0x8000 0x8fff    the same
#   cfgwrite 0x5C 4 0xe3008340 (GF1)    not written (init leaves it)
#   cfgwrite 0x60 4 0xe4008240 (240h)   not written (init leaves it)
#   (none)                              cfgwrite 0x58 4 0xe4008220 (SB 220h-22Fh
#                                       at 8220h, 16 ports, fast; the only new
#                                       config write)
#   in 0x8246 1, stop on FF             no card read: sb-step-test 2 is the
#                                       first card access, timed, logged and
#                                       stopping cleanly on FF
#   marker "<boot> gus"                 marker "<boot> sb" (same file)
#   aspm off (it8888ctl_dev.exe)        the same
#
# Not written: cfg5C = e2008788 (OPL 388h at 8788h) - unconfirmed and not used
# by sb-step-test 2-7.
#
# Run elevated from DFT_VMDA8\it8888vdma_dosbox_bridge on the boot AFTER the
# card was switched to SB mode and powered off fully, with DOSBox-X closed:
#
#   .\dev_sb_setup.ps1 -DryRun     # prints the commands, runs nothing
#   .\dev_sb_setup.ps1

param(
    [switch]$KeepAspm,
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$ctl    = Join-Path $here "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
$ctlDev = Join-Path $here "..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe"
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$logf   = Join-Path $here ("sb-setup-{0}.log" -f (Get-Date -Format "yyyyMMdd-HHmmss"))

function Say([string]$s) {
    $line = "{0}  {1}" -f (Get-Date -Format "HH:mm:ss.fff"), $s
    Write-Host $line
    if (-not $DryRun) { Add-Content -Path $logf -Value $line -Encoding UTF8 }   # on disk before the step runs
}
function Finish([int]$code) { if ($DryRun) { Write-Host "(dry run: nothing was run, no marker written)" }; exit $code }
function Ctl([string]$exe, [string[]]$a) {
    Say "> $(Split-Path -Leaf $exe) $($a -join ' ')"
    if ($DryRun) { return "" }
    $r = (& $exe @a 2>&1 | Out-String).TrimEnd()
    if ($r) { $r -split "`r?`n" | ForEach-Object { Say "    $_" } }
    if ($LASTEXITCODE -ne 0) { Say "FAILED (exit $LASTEXITCODE). Stopping. Reboot before trying again."; Finish 1 }
    return $r
}

Say "=== ISA8888 SB-mode setup, once per boot$(if ($DryRun) { ' (DRY RUN)' }) ==="
if (-not $DryRun) { Say "log: $logf" }
foreach ($p in @($ctl, $ctlDev)) { if (-not (Test-Path $p)) { Say "MISSING: $p"; Finish 1 } }
if (-not $DryRun -and (Get-Process dosbox-x, it8888ctl, it8888ctl_dev -ErrorAction SilentlyContinue)) {
    Say "Close DOSBox-X and it8888ctl first (the driver allows one user at a time)."; Finish 1
}

# The shared boot marker: one setup per boot, whichever it is.
$boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString("o")
if (Test-Path $mark) {
    $mw = (Get-Content $mark -Raw).Trim() -split '\s+'
    $what = $(if ($mw.Count -gt 1) { $mw[1] } else { "gus" })
    if ($mw[0] -eq $boot) {
        if ($what -eq "sb") { Say "SB setup already ran this boot ($boot). Nothing to do: go on with sb-step-test." ; Finish 0 }
        Say "This boot was already set up by $(if ($what -eq 'gus') { 'dev_gus_doom.ps1 (GUS)' } else { 'pgus_set_sb_mode_safe.ps1 (mode switch)' })."
        Say "A second init + bridge-iowin in one boot froze the PC (2026-12-11). Shut down, power off fully, boot, then run this first."
        Finish 1
    }
}

# Driver (re)installed after this boot started: setup is fine, DDMA is not.
$dev = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -match 'VEN_1283&DEV_8888' } | Select-Object -First 1
if ($dev) {
    $inst = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_InstallDate -ErrorAction SilentlyContinue).Data
    $bootT = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
    if ($inst -and $inst -gt $bootT) {
        Say "NOTE: the it8888vdma driver was (re)installed at $inst, after this boot started. sb-step-test refuses every stage this boot: shut down, power off, boot again."; Finish 1
    }
}

Say "Card setup (first run this boot):"
Ctl $ctl @("init") | Out-Null
Ctl $ctl @("bridge-iowin", "0", "28", "3", "0x8000", "0x8fff") | Out-Null
Ctl $ctl @("bridge-iowin", "3", "0", "0", "0x8000", "0x8fff") | Out-Null
Say "SB window: cfg58 = E4008220 (SB 220h-22Fh at 8220h). cfg5C and cfg60 are left as init leaves them."
Ctl $ctl @("cfgwrite", "0x58", "4", "0xe4008220") | Out-Null
if (-not $DryRun) { "$boot sb" | Set-Content $mark }
Say "marker: $boot sb"

if (-not $KeepAspm) {
    Say "> it8888ctl_dev.exe aspm off"
    if (-not $DryRun) {
        $r = (& $ctlDev aspm off 2>&1 | Out-String).TrimEnd()
        $r -split "`r?`n" | Where-Object { $_ -match 'link control|writing|read back|already|refus|fail|cannot' } |
            ForEach-Object { Say ($_ -replace '^\s*[0-9.]+ ms\s+', '  ') }
    }
}
Say "end: SB setup done. Next, from ..\it8888vdma_win10_predosbox: .\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe sb-step-test 2"
Finish 0

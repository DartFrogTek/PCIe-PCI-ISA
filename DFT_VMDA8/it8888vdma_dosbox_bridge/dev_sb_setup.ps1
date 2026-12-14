# dev_sb_setup.ps1: once-per-boot IT8888 setup for the PicoGUS in Sound
# Blaster mode (2026-12-12).  It replaces `start_isa8888.ps1 -Card sb`, which
# is not part of the SB procedure (the person remembers the earlier SB freeze
# there).  Modelled line by line on the card setup in dev_gus_doom.ps1, which
# has run every boot for days:
#
#   dev_gus_doom.ps1 (GUS)              dev_sb_setup.ps1 (SB, default)
#   ----------------------------------  ----------------------------------
#   it8888ctl init                      the same
#   bridge-iowin 0 28 3 0x8000 0x8fff   the same
#   bridge-iowin 3 0 0 0x8000 0x8fff    the same
#   cfgwrite 0x5C 4 0xe3008340 (GF1)    the same
#   cfgwrite 0x60 4 0xe4008240 (240h)   cfgwrite 0x60 4 0xe4008220 (SB 220h-22Fh
#                                       at 8220h, 16 ports, fast)
#   (cfg58 not written)                 the same (stays E4000220)
#   in 0x8246 1, stop on FF             no card read: the first card access is
#                                       a timed, logged test
#   marker "<boot> gus"                 marker "<boot> sb" (same file)
#   aspm off (it8888ctl_dev.exe)        the same
#
# 2026-12-12: this GUS-like window layout is the DEFAULT.  The first layout
# (cfg58 = E4008220, with cfg5C = E3000330 and cfg60 = E2000388 left enabled
# as the chip has them) made the first IT8888 config read after one SB port
# read take 45 ms and return all ones (a completion timeout).  Stage 3's
# preflight piled up such timeouts and froze the PC twice.  With the layout
# above the same read is lost in 0.02 ms and the next reads work
# (SB_STEP_TEST_REVIEW.md section 6, E3).  The old layout stays only behind
# -Cfg58Layout, for a diagnostic boot.
#
# -Opl (prepared, NOT proven): also cfgwrite 0x64 4 0xe2008788, OPL 388h-38Bh
# at 8788h (the card decodes 10 address bits; 8788h & 3FFh = 388h; 4 ports,
# fast, alias off).  Register 64h is disabled (0) at power-on and has never
# been written; 58h/5Ch/60h stay exactly as in the proven layout.  Probe it
# alone first: port-cfg-probe 0x8788 (one OPL status read).
#
# Run elevated from DFT_VMDA8\it8888vdma_dosbox_bridge on the boot AFTER the
# card was switched to SB mode and powered off fully, with DOSBox-X closed:
#
#   .\dev_sb_setup.ps1 -DryRun     # prints the commands, runs nothing
#   .\dev_sb_setup.ps1
#   .\dev_sb_setup.ps1 -Opl        # only for the agreed OPL probe boot
#   .\dev_sb_setup.ps1 -Cfg58Layout   # diagnostic only: KNOWN to cause config timeouts

param(
    [switch]$KeepAspm,
    [switch]$GusLikeWindows,   # accepted for compatibility: now the default
    [switch]$Cfg58Layout,      # diagnostic only: the old layout, known to cause 45 ms config timeouts
    [switch]$Opl,              # prepared, unproven: OPL window in cfg64
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$ctl    = Join-Path $here "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
$ctlDev = Join-Path $here "..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe"
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$logf   = Join-Path $here ("sb-setup-{0}.log" -f (Get-Date -Format "yyyyMMdd-HHmmss"))

# Run an it8888ctl program; stdout and stderr together as plain text.
# Windows PowerShell 5.1 makes each stderr line of a native program an error
# record under 2>&1, and $ErrorActionPreference = "Stop" then ends the script
# at once (2026-12-14 23:34: pgus_set_sb_mode_safe.ps1 stopped between two
# card writes on the tool's rule 6 warning).  Here only the exit code decides.
function Invoke-Native([string]$exe, [string[]]$a) {
    $ErrorActionPreference = "Continue"
    $o = & $exe @a 2>&1 | ForEach-Object { if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message } else { "$_" } }
    return (($o | Out-String).TrimEnd())
}
function Say([string]$s) {
    $line = "{0}  {1}" -f (Get-Date -Format "HH:mm:ss.fff"), $s
    Write-Host $line
    if (-not $DryRun) { Add-Content -Path $logf -Value $line -Encoding UTF8 }   # on disk before the step runs
}
function Finish([int]$code) { if ($DryRun) { Write-Host "(dry run: nothing was run, no marker written)" }; exit $code }
function Ctl([string]$exe, [string[]]$a) {
    Say "> $(Split-Path -Leaf $exe) $($a -join ' ')"
    if ($DryRun) { return "" }
    $r = Invoke-Native $exe $a
    if ($r) { $r -split "`r?`n" | ForEach-Object { Say "    $_" } }
    if ($LASTEXITCODE -eq 4) { Say "BUSY (exit 4): the it8888vdma driver is in use by another program; nothing was sent. Close it and run this again. Not a wedge."; Finish 1 }
    if ($LASTEXITCODE -eq 6) { Say "STOPPED (exit 6): the driver measured a slow card access and stopped all card access; nothing was sent. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
    if ($LASTEXITCODE -ne 0) { Say "FAILED (exit $LASTEXITCODE). Stopping. Reboot before trying again."; Finish 1 }
    return $r
}

# Driver owner / abandoned-arm check (2026-12-14): `it8888ctl_dev.exe state` asks
# the one-owner driver (features 10h-400h) for its cached state, no bus cycle.
# Exit 4: another program has the driver (not a wedge); 5: a program exited with
# a DMA channel armed (power off); 6: the driver's slow stop is latched (power
# off, Part E); anything else (0, or an older driver/tool): go on.
function Test-DriverFree([string]$exe) {
    if ($DryRun -or -not (Test-Path $exe)) { return $true }
    $sr = Invoke-Native $exe @("state")
    $sc = $LASTEXITCODE
    if ($sc -eq 4) {
        if ($sr) { $sr -split "`r?`n" | ForEach-Object { Say "    $_" } }
        Say "BUSY: the it8888vdma driver is in use by another program (pid in the line above): DOSBox-X, another it8888ctl, or driver_safety_check.ps1 hold. Nothing was sent to the card. Close it and run this again. This is NOT a wedge: no power-off needed."
        return $false
    }
    if ($sc -eq 5) {
        if ($sr) { $sr -split "`r?`n" | ForEach-Object { Say "    $_" } }
        Say "A program exited with a DMA channel still armed (line above). Nothing was sent. Power off at the wall for 30 s, boot, then run this again."
        return $false
    }
    if ($sc -eq 6) {
        if ($sr) { $sr -split "`r?`n" | ForEach-Object { Say "    $_" } }
        Say "The driver measured a slow card access earlier and stopped all card access (line above). Nothing was sent. Treat it as a wedge: power off at the wall for 30 s, boot, then run this again."
        return $false
    }
    return $true
}

Say "=== ISA8888 SB-mode setup, once per boot$(if ($DryRun) { ' (DRY RUN)' }) ==="
if (-not $DryRun) { Say "log: $logf" }
if ($Cfg58Layout -and $GusLikeWindows) { Say "-Cfg58Layout and -GusLikeWindows contradict each other. Stopping."; Finish 1 }
if ($Cfg58Layout -and $Opl) { Say "-Opl is only prepared for the GUS-like layout. Stopping."; Finish 1 }
foreach ($p in @($ctl, $ctlDev)) { if (-not (Test-Path $p)) { Say "MISSING: $p"; Finish 1 } }
if (-not $DryRun -and (Get-Process dosbox-x, it8888ctl, it8888ctl_dev -ErrorAction SilentlyContinue)) {
    Say "Close DOSBox-X and it8888ctl first (the driver allows one user at a time)."; Finish 1
}

# The shared boot marker: one setup per boot, whichever it is.
# Power-on identity (2026-12-12): the newest Kernel-Boot event 27, written at
# every power-on, including a Windows Fast Startup resume, where LastBootUpTime
# does NOT change (Shut down with Fast Startup on hibernates the kernel; the
# card and the IT8888 lose power, Windows and the it8888vdma driver keep their
# state).  BootType 0 = full boot, 1 = Fast Startup boot, 2 = hibernate resume.
# ISA8888_TEST_BOOT="<id>|<type>" overrides it, for dry runs only.
$bootEv = Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-Boot'; Id=27} -MaxEvents 1 -ErrorAction SilentlyContinue
if ($bootEv) { $boot = $bootEv.TimeCreated.ToString("o"); $bootType = [int]$bootEv.Properties[0].Value }
else { $boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString("o"); $bootType = -1 }
if ($env:ISA8888_TEST_BOOT) { $tb = $env:ISA8888_TEST_BOOT -split '\|'; $boot = $tb[0]; $bootType = [int]$tb[1] }
$fastStartMsg = "This power-on was a Windows Fast Startup resume (boot type $bootType): the card and the IT8888 were powered off, but Windows and the it8888vdma driver kept their state from the boot at $((Get-CimInstance Win32_OperatingSystem).LastBootUpTime). Card setup in that state is untested. Do a full shutdown instead: run  shutdown /s /t 0  then switch off at the wall or PSU switch for 30 s, and boot."
if ($bootType -gt 0) { Say $fastStartMsg; Finish 1 }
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

# Alive gate (2026-12-13): before init's chain of config cycles, one timed
# raw config read of the IT8888 (at most 3, the next only if the one before
# was fast; no card I/O, no DDMA, no write).  A bridge still wedged from
# before a plain restart would make init, bridge-iowin and cfgwrite pile up
# 40-50 ms timeouts, the pattern that froze the PC at 16:28 and 22:17 on
# 2026-12-12.  Exit 0 ALIVE, 3 STILL WEDGED.
Say "> $(Split-Path -Leaf $ctlDev) state"
if (-not (Test-DriverFree $ctlDev)) { Finish 1 }
Say "> $(Split-Path -Leaf $ctlDev) alive"
if (-not $DryRun) {
    $ar = Invoke-Native $ctlDev @("alive")
    $ac = $LASTEXITCODE
    if ($ar) { $ar -split "`r?`n" | ForEach-Object { Say "    $_" } }
    if ($ac -eq 4) {
        Say "BUSY: alive was refused because another program has the it8888vdma driver (error 32). Nothing reached the bus and no setup marker was written. Close that program and run this again. This is NOT a wedge: no power-off needed."
        Finish 1
    }
    if ($ac -ne 0) {
        Say "The IT8888 is not answering normally (alive exit $ac). Nothing else was sent and no setup marker was written."
        Say "Run nothing else: power off at the wall for 30 s, boot, then run this again."
        Finish 1
    }
}
$cardMark = Join-Path (Split-Path -Parent $ctlDev) "sb-card-dirty.txt"
if (Test-Path $cardMark) {
    Say "Card-state marker present: $((Get-Content $cardMark -Raw).Trim())"
    Say "  An earlier SB run did not end cleanly. If the PC was only restarted (the card kept power), the first card run after this setup is: sb-step-test 2 warm=1. After a power-off at the wall it is the usual cardoff=1."
}

Say "Card setup (first run this boot):"
Ctl $ctl @("init") | Out-Null
Ctl $ctl @("bridge-iowin", "0", "28", "3", "0x8000", "0x8fff") | Out-Null
Ctl $ctl @("bridge-iowin", "3", "0", "0", "0x8000", "0x8fff") | Out-Null
if ($Cfg58Layout) {
    Say "WARNING -Cfg58Layout (diagnostic): this layout made the first config read after one SB port read take 45 ms (2026-12-12 08:34) and the stage 3 preflight froze the PC twice. Use it only for an agreed diagnostic, with port-cfg-probe as the only card access."
    Say "SB window: cfg58 = E4008220 (SB 220h-22Fh at 8220h). cfg5C and cfg60 are left as the chip has them (E3000330, E2000388)."
    Ctl $ctl @("cfgwrite", "0x58", "4", "0xe4008220") | Out-Null
} else {
    Say "Windows (GUS-like, proven 2026-12-12 E3): cfg5C = E3008340 (as GUS), cfg60 = E4008220 (SB 220h-22Fh at 8220h). cfg58 is not written."
    Ctl $ctl @("cfgwrite", "0x5C", "4", "0xe3008340") | Out-Null
    Ctl $ctl @("cfgwrite", "0x60", "4", "0xe4008220") | Out-Null
    if ($Opl) {
        Say "OPL window (-Opl, UNPROVEN): cfg64 = E2008788 (OPL 388h-38Bh at 8788h, 4 ports, fast, no alias)."
        Ctl $ctl @("cfgwrite", "0x64", "4", "0xe2008788") | Out-Null
    }
}
if (-not $DryRun) { "$boot sb" | Set-Content $mark }
Say "marker: $boot sb"

if (-not $KeepAspm) {
    Say "> it8888ctl_dev.exe aspm off"
    if (-not $DryRun) {
        $r = Invoke-Native $ctlDev @("aspm", "off")
        $r -split "`r?`n" | Where-Object { $_ -match 'link control|writing|read back|already|refus|fail|cannot' } |
            ForEach-Object { Say ($_ -replace '^\s*[0-9.]+ ms\s+', '  ') }
    }
}
if ($Opl) {
    Say "end: SB setup done, with the UNPROVEN OPL window. Next, from ..\it8888vdma_win10_predosbox, only what was agreed for this boot (.\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe port-cfg-probe 0x8788)"
} elseif ($Cfg58Layout) {
    Say "end: SB setup done (DIAGNOSTIC cfg58 layout). Next: only the agreed port-cfg-probe, then a full shutdown."
} else {
    Say "end: SB setup done. Next, from ..\it8888vdma_win10_predosbox: .\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe sb-step-test 2"
}
Finish 0

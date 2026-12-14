# One-click GUS Doom test: card setup (once per boot) -> DOSBox-X -> report.
# GUS mode only.  Double-click dev_gus_doom.bat (it elevates and runs this).
#
#   .\dev_gus_doom.ps1                   # Doom, GUS uploads by DDMA (PIO fallback), no limit
#   .\dev_gus_doom.ps1 -Upload pio       # uploads by PIO, never arms DMA
#   .\dev_gus_doom.ps1 -MaxUploads 20    # stop uploading after 20
#   .\dev_gus_doom.ps1 -Music            # GUS music too (needs a Gravis patch set,
#                                        # see below)
#   .\dev_gus_doom.ps1 -Music -Emulated  # same Doom + patches on DOSBox-X's own
#                                        # emulated GUS: no card, no bridge (A/B)
#   .\dev_gus_doom.ps1 -NoSkip -Verify   # write every byte; read small uploads back
#   .\dev_gus_doom.ps1 -IrqTrace         # trace every GUS IRQ, 8Fh read, timer ack, voice register
#   .\dev_gus_doom.ps1 -IrqPoll 250       # also read the card IRQ status every 250 us (emulated)
#   .\dev_gus_doom.ps1 -VoiceWatch 5      # read streaming voice positions every 5 ms, log run-aways
#   .\dev_gus_doom.ps1 -App st3          # Scream Tracker 3.21 instead of Doom (see apps\st3)
#   .\dev_gus_doom.ps1 -App secondreality # Future Crew's Second Reality demo
#   .\dev_gus_doom.ps1 -App duke3d       # Duke Nukem 3D shareware 1.3D (GUS sound by DMA, music)
#   .\dev_gus_doom.ps1 -App rott         # Rise of the Triad shareware 1.3 (GUS sound by DMA, music)
#   .\dev_gus_doom.ps1 -NoDoom           # stop at the C:\> prompt
#   .\dev_gus_doom.ps1 -SkipSetup        # never run the card setup
#   .\dev_gus_doom.ps1 -NoPioWord        # PIO with byte address writes (3 per byte, 63% speed)
#   .\dev_gus_doom.ps1 -Silence          # only quiet the card (stop voices, GF1 reset)
#   .\dev_gus_doom.ps1 -KeepAspm         # leave the root port's link power management (ASPM) as it is
#   .\dev_gus_doom.ps1 -DryRun           # print what would run, touch nothing
#
# The card setup runs only once per boot: a second init/bridge-iowin in the
# same boot froze the PC on 2026-12-11.  The boot is recognised by its start
# time, kept in %TEMP%\isa8888-setup-boot.txt, written after setup succeeds.
#
# ASPM: every real-card run turns off L0s/L1 on the card's PCIe root port
# (0:28.3, Link Control bits 1:0 only; `it8888ctl aspm off`).  Windows' power
# setting does not reach this link: the BIOS leaves ASPM on.  Measured
# 2026-12-12: every port access about twice as fast (8-bit 7.0 -> 3.5 us,
# 32-bit upload write 9.5 -> 6.1 us).  It lasts until reboot; the step is
# idempotent, so it runs every time.  -KeepAspm skips it.
param(
    [ValidateSet("pio", "ddma")][string]$Upload = "ddma",  # ddma falls back to pio by itself (driver without DDMA settle, failed upload)
    [int]$MaxUploads = 0,    # 0 = no limit
    [string]$Cycles = "60000",  # a number = fixed; or any DOSBox-X cycles value, e.g. "max" or "auto limit 80000"
    [switch]$NoDoom,
    [ValidateSet("", "st3", "secondreality", "duke3d", "rott")][string]$App = "",  # a DOS program from isa8888-test\apps instead of Doom
    [switch]$Music,
    [switch]$Emulated,      # bridge off, DOSBox-X's emulated GUS on (no card access)
    [switch]$IrqTrace,      # isa8888 gus irq trace=true
    [int]$RegGap = -1,      # gus reg write gap us (default 50)
    [int]$IrqPoll = 0,      # gus irq poll us (0 = off: only the 2 ms status poll)
    [int]$VoiceWatch = 0,   # gus voice watch ms (0 = off): log streaming voices that run past their end
    [switch]$NoPioDword,    # gus pio dword=off: 16-bit address + data write per byte (old path)
    [switch]$NoBatch,       # gus batch=off: one driver call per port write (old path)
    [switch]$NoSkip,        # gus pio skip=false: write every upload byte
    [switch]$Verify,        # gus pio verify=true: read 3 bytes of each small upload back
    [switch]$ReadAfterWrite, # gus read after write=true: read base+6 after a card write before each DDMA arm and at exit (driver rule 6)
    [switch]$SkipSetup,
    [switch]$Silence,
    [switch]$PioWord,       # accepted, no effect: 16-bit address writes are the default
    [switch]$NoPioWord,     # gus pio word=false: two byte writes per DRAM address
    [switch]$KeepAspm,      # do not turn the root port's ASPM off
    [switch]$KeepGameConfig, # -App duke3d/rott: leave the game's sound config as it is (default: set it to UltraSound)
    [switch]$ReportOnly,    # only write the report from the existing isa8888.log and trace.txt (runs nothing)
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
# The -App programs ran at ~60-67% speed at 60000 cycles even on DOSBox-X's own emulated GUS
# (2026-12-11): this PC can't emulate them that fast.  30000 is plenty for them (a fast 486).
if ($App -in @("st3", "secondreality") -and -not $PSBoundParameters.ContainsKey('Cycles')) { $Cycles = "30000" }

$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$ctl    = Join-Path $here "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
# `aspm` is newer than the dist build: use dist if it has it, else the dev build.
$ctlDev = Join-Path $here "..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe"
$dosbox = "C:\Users\Neptune\Documents\GitHub\dosbox-x\bin\x64\Release SDL2\dosbox-x.exe"
$t      = "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test"
$conf   = Join-Path $t "gus-doom.conf"
$trace  = Join-Path $t "trace.txt"
$log    = Join-Path $t "isa8888.log"
$report = Join-Path $t $(if ($ReportOnly) { "report-only.txt" } else { "last-report.txt" })  # -ReportOnly never replaces the last run's report
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$doomDir = Join-Path $t "doom"            # mounted as C: in the guest
$ultra  = Join-Path $doomDir "ULTRASND"    # C:\ULTRASND in the guest

$out = New-Object System.Collections.Generic.List[string]
function Say([string]$s) { Write-Host $s; $out.Add($s) }
function Finish {
    if ($DryRun) { Write-Host "`n(dry run: nothing was run, no report written)"; exit }
    $out | Set-Content -Encoding UTF8 $report
    if (-not $ReportOnly) { try { ($out -join "`r`n") | Set-Clipboard } catch {} }
    Write-Host ""
    Write-Host $(if ($ReportOnly) { "Report saved as $report" } else { "Report copied to clipboard, paste it to Claude.  (Also saved as $report)" })
    exit
}
function Stamp([string]$path) { (Get-Item $path).LastWriteTime.ToString("yyyyMMdd-HHmmss") }
# The report: isa8888.log and trace.txt of the last run.
function Write-Report {
    Say ""
    Say "--- isa8888.log, ISA8888 lines:"
    if (Test-Path $log) { Select-String $log -Pattern "ISA8888" | ForEach-Object { Say $_.Line } }
    if (Test-Path $trace) {
        $tr = @(Get-Content $trace)
        Say ""
        Say "--- trace.txt: $($tr.Count) lines, $(@($tr | Select-String 'arming ch|GUS PIO #').Count) uploads. Warnings:"
        $tr | Select-String "large upload" | Select-Object -First 10 | ForEach-Object { Say $_.Line }
        $big = @($tr | Select-String "large upload done").Count
        if ($big -gt 10) { Say "... $big large uploads in all" }
        $vb = @($tr | Select-String " verify: ").Count
        if ($vb) { Say "VERIFY: $vb mismatches, first ones:"; $tr | Select-String " verify: " | Select-Object -First 8 | ForEach-Object { Say $_.Line } }
        elseif ($Verify) { Say "VERIFY: no mismatches" }
        # GUS DRAM read check: guest peeks that did not return what the guest put there
        # the count is the stats line in isa8888.log; the trace has the first 200 lines
        $dm = "?"
        if ((Test-Path $log) -and ((Get-Content $log -Raw) -match '(\d+) peeks gave a different value')) { $dm = $Matches[1] }
        $dl = @($tr | Select-String "GUS DRAM read ").Count
        Say "GUS DRAM read check: $dm peeks gave a different value ($dl logged in the trace), first ones:"
        $tr | Select-String "GUS DRAM read " | Select-Object -First 12 | ForEach-Object { Say $_.Line }
        # streaming voice watch (-VoiceWatch): voices found far past their end
        $vw = @($tr | Select-String "GUS voice watch: .*past its end")
        if ((Test-Path $log) -and ((Get-Content $log -Raw) -match 'GUS voice watch: (\d+) positions read, (\d+) found')) {
            Say "Streaming voice watch: $($Matches[1]) positions read, $($Matches[2]) found a voice over 1 KB past its end. First ones:"
            $vw | Select-Object -First 16 | ForEach-Object { Say $_.Line }
        }
        Say "GUS DRAM pokes and peeks at 256K boundaries (memory sizing), first ones:"
        $tr | Select-String "GUS DRAM (poke|peek) " | Select-Object -First 16 | ForEach-Object { Say $_.Line }
        $tr | Select-String "WARN|not started|slow to answer|no TC|NOT RESPONDING|retries=[1-9]|uploads stopped|refused" |
            Select-Object -First 15 | ForEach-Object { Say $_.Line }
        $dd = @($tr | Select-String "GUS DMA: (TC|no TC) ")
        if ($dd.Count) { Say "DDMA uploads: $($dd.Count), first ones:"; $dd | Select-Object -First 10 | ForEach-Object { Say $_.Line } }
        $pio = @($tr | ForEach-Object { if ($_ -match 'GUS PIO #\d+: (\d+) bytes.*: (\d+) changed, (\d+) port writes, (\d+) us') {
            [pscustomobject]@{ n = [int]$Matches[1]; c = [int]$Matches[2]; w = [int]$Matches[3]; us = [int]$Matches[4] } } })
        if ($pio.Count) {
            $m = $pio | Measure-Object us -Average -Maximum
            Say ("PIO: {0} uploads, {1:N0} us average, {2} us worst, {3:N0} of {4:N0} bytes changed, {5:N0} port writes per upload" -f $pio.Count, $m.Average, $m.Maximum, ($pio | Measure-Object c -Sum).Sum,
                ($pio | Measure-Object n -Sum).Sum, ($pio | Measure-Object w -Average).Average)
        }
        $lastT = $tr | Where-Object { $_ -match '^\s*([\d.]+) \[emu\s+([\d.]+)\]' } | Select-Object -Last 1
        if ($lastT -and $lastT -match '^\s*([\d.]+) \[emu\s+([\d.]+)\]') {
            $real = [double]$Matches[1] / 1000; $emu = [double]$Matches[2] / 1000
            if ($real -gt 0) {
                $up = @($tr | Select-String 'GUS PIO #|arming ch').Count
                Say ("Speed: {0:N1} s emulated in {1:N1} s real = {2:N0}%; {3:N0} uploads per emulated second" -f $emu, $real, (100 * $emu / $real), $(if ($emu -gt 0) { $up / $emu } else { 0 }))
            }
        }
        Say "16-bit address writes $(if ($Emulated) { 'n/a (emulated GUS)' } elseif ($NoPioWord) { 'OFF' } else { 'on' })"
        Say "--- trace.txt, last 40 lines (PIO upload lines left out):"
        $tr | Where-Object { $_ -notmatch 'GUS PIO #' } | Select-Object -Last 40 | ForEach-Object { Say $_ }
    }
}

Say "=== ISA8888 GUS Doom dev run $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')$(if ($DryRun) {' (DRY RUN)'}) ==="
foreach ($p in @($ctl, $dosbox, $conf)) {
    if (-not (Test-Path $p)) { Say "MISSING: $p"; Finish }
}
if ($ReportOnly) { Say "(-ReportOnly: report from the existing files, nothing was run)"; Write-Report; Finish }

# Previous run: a trace with no "bridge stopped" line never shut down cleanly.
if (Test-Path $trace) {
    $prev = @(Get-Content $trace)
    if ($prev.Count -gt 0 -and -not ($prev | Select-String -SimpleMatch "bridge stopped")) {
        Say ""
        Say "--- previous run ended in a lock (trace has no clean shutdown). Last 40 lines:"
        $prev | Select-Object -Last 40 | ForEach-Object { Say $_ }
    }
}
if (-not $DryRun -and (Get-Process dosbox-x, it8888ctl -ErrorAction SilentlyContinue)) {
    Say "Close DOSBox-X and it8888ctl first (the driver allows one user at a time)."; Finish
}

# Card setup, once per boot.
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
if ($bootType -gt 0 -and -not $Emulated) { Say $fastStartMsg; Say "(-Emulated still works.)"; Finish }
# The boot marker is shared with dev_sb_setup.ps1 and pgus_set_sb_mode_safe.ps1:
# "<boot time> <what>", what = gus, sb or pgus-mode (a marker with no word is
# an older GUS one).  Only one setup per boot, and only the matching one.
$markBoot = ""; $markWhat = ""
if (Test-Path $mark) { $mw = ((Get-Content $mark -Raw).Trim() -split '\s+'); $markBoot = $mw[0]; $markWhat = $(if ($mw.Count -gt 1) { $mw[1] } else { "gus" }) }
$done = ($markBoot -eq $boot)
if ($done -and $markWhat -ne "gus" -and -not $Emulated) {
    Say "This boot was set up by $(if ($markWhat -eq 'sb') { 'dev_sb_setup.ps1 (Sound Blaster mode)' } else { 'pgus_set_sb_mode_safe.ps1 (card mode switch)' }), not for GUS."
    Say "No real-card GUS run this boot: shut down, power off fully, and boot again (-Emulated still works)."
    Finish
}
# Was the it8888vdma driver (re)installed after this boot started?  The setup
# cannot be repeated in the same boot (a second init froze the PC), and PnP
# never re-runs `init` on a driver restart.  PIO kept working after such a
# reinstall (2026-12-11), but a DDMA arm in that state ended in a WHEA blue
# screen the same day: no DDMA until a reboot.
if (-not $Emulated) {
    $dev = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -match 'VEN_1283&DEV_8888' } | Select-Object -First 1
    if ($dev) {
        $inst = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_InstallDate -ErrorAction SilentlyContinue).Data
        $bootT = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
        if ($inst -and $inst -gt $bootT) {
            Say "NOTE: the it8888vdma driver was (re)installed at $inst, after this boot started ($bootT)."
            if ($Upload -eq "ddma") { Say "Using PIO uploads on this boot: no DDMA after a reinstall until a reboot (it blue-screened on 2026-12-11)."; $Upload = "pio" }
            Say "PIO is known to keep working after a reinstall; reboot before any DDMA test."
        }
    }
}
# Run an it8888ctl program and return its output, stdout and stderr together.
# Windows PowerShell 5.1 turns each stderr line of a native program into an
# error record when 2>&1 is used; with $ErrorActionPreference = "Stop" that
# record ends the script at once, in the middle of a sequence (2026-12-14
# 23:34: the tool's rule 6 warning after pgus-write8 03h ended this script
# before CMD_SAVE).  Here stderr lines are plain text; $LASTEXITCODE is the
# program's own exit code.
function Invoke-Native([string]$exe, [string[]]$a) {
    $ErrorActionPreference = "Continue"
    $o = & $exe @a 2>&1 | ForEach-Object { if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message } else { "$_" } }
    return (($o | Out-String).TrimEnd())
}
function Ctl([string[]]$a, [switch]$Quiet) {
    if (-not $Quiet) { Say "> it8888ctl $($a -join ' ')" }
    if ($DryRun) { return "" }
    $r = Invoke-Native $ctl $a
    if ($r -and -not $Quiet) { Say $r }
    if ($LASTEXITCODE -eq 4) { if ($Quiet) { Say "> it8888ctl $($a -join ' ')"; Say $r }; Say "BUSY (exit 4): the it8888vdma driver is in use by another program; nothing was sent. Close it and run this again. Not a wedge."; Finish }
    if ($LASTEXITCODE -eq 6) { if ($Quiet) { Say "> it8888ctl $($a -join ' ')"; Say $r }; Say "STOPPED (exit 6): the driver measured a slow card access and stopped all card access; nothing was sent. Power off at the wall for 30 s, boot, then run this again."; Finish }
    if ($LASTEXITCODE -ne 0) { if ($Quiet) { Say "> it8888ctl $($a -join ' ')"; Say $r }; Say "FAILED (exit $LASTEXITCODE). Stopping. Reboot before trying again."; Finish }
    return $r
}
# Driver state (2026-12-14, drivers with GET_STATE/GET_SAFETY; no bus cycle):
# who owns the driver, an abandoned arm, the slow stop, and the driver's own
# rule 6 / timing counters (cumulative since the driver started).  Exit 4:
# another program has it; 5: a program left a DMA channel armed; 6: the slow
# stop is latched.  Older drivers/tools: printed, not a stop.
function Show-DriverState([string]$when, [switch]$StopOnBad) {
    if ($DryRun -or $Emulated -or -not (Test-Path $ctlDev)) { return }
    $sr = Invoke-Native $ctlDev @("state")
    $sc = $LASTEXITCODE
    Say ""
    Say "--- driver state $when (it8888ctl_dev state, no bus cycle):"
    if ($sr) { $sr -split "`r?`n" | Where-Object { $_ -notmatch 'SIMULATED' } | ForEach-Object { Say "  $_" } }
    if (-not $StopOnBad) { return }
    if ($sc -eq 4) { Say "BUSY: another program has the it8888vdma driver (pid above). Close it and run this again. Not started; not a wedge."; Finish }
    if ($sc -eq 5) { Say "A program exited with a DMA channel still armed (above): power off at the wall for 30 s, boot, then run this again. Not started."; Finish }
    if ($sc -eq 6) { Say "The driver measured a slow card access earlier and stopped all card access (above): power off at the wall for 30 s, boot, then run this again. Not started."; Finish }
}
Show-DriverState "before the run" -StopOnBad
Say ""
if ($Emulated) {
    Say "EMULATED GUS (A/B reference): the bridge is off, the card is not touched, no setup."
} elseif ($SkipSetup) {
    Say "Setup skipped (-SkipSetup)."
} elseif ($done) {
    Say "Card setup already ran this boot ($boot), skipping it."
} else {
    Say "Card setup (first run this boot):"
    Ctl @("init") | Out-Null
    Ctl @("bridge-iowin", "0", "28", "3", "0x8000", "0x8fff") | Out-Null
    Ctl @("bridge-iowin", "3", "0", "0", "0x8000", "0x8fff") | Out-Null
    Ctl @("cfgwrite", "0x5C", "4", "0xe3008340") | Out-Null
    Ctl @("cfgwrite", "0x60", "4", "0xe4008240") | Out-Null
    $st = Ctl @("in", "0x8246", "1")
    if (-not $DryRun) {
        if ($st -notmatch "=0x([0-9a-fA-F]+)") { Say "Could not read the GUS status port. Stopping."; Finish }
        if ([Convert]::ToInt32($Matches[1], 16) -eq 0xFF) {
            Say "GUS status port reads 0xFF: the card is not answering. Stopping."; Finish
        }
        "$boot gus" | Set-Content $mark
    }
}

# Root port ASPM off (see the header).  Reads, then writes Link Control bits
# 1:0 only if they are not 0 already.
if (-not $Emulated -and -not $KeepAspm) {
    $aspmExe = $null
    if (Select-String -Path $ctl -SimpleMatch -Quiet "aspm show|off|restore") { $aspmExe = $ctl }
    elseif (Test-Path $ctlDev) { $aspmExe = $ctlDev }
    Say ""
    if (-not $aspmExe) {
        Say "ASPM: skipped, no it8888ctl with the aspm command (build tools\it8888ctl\x64\Debug\it8888ctl_dev.exe)."
    } else {
        Say "> $(Split-Path -Leaf $aspmExe) aspm off"
        if (-not $DryRun) {
            Push-Location $t
            $r = Invoke-Native $aspmExe @("aspm", "off")
            Pop-Location
            $r -split "`r?`n" | Where-Object { $_ -match 'link control|writing|read back|already|refus|fail|cannot' } |
                ForEach-Object { Say ($_ -replace '^\s*[0-9.]+ ms\s+', '  ') }
        }
    }
}

# -Silence: the same writes the bridge makes when DOSBox-X closes, and nothing
# else: for each of the 32 voices, voice select (base+102h), reg 00h = 03h
# (voice stop) and reg 0Dh = 03h (volume ramp stop), as it8888ctl
# gus-voice-stop does; then reg 4Ch = 00h (GF1 master reset).  Real ports
# 8342/8343/8345 only.
if ($Silence -and -not $Emulated) {
    Say ""
    Say "Quieting the card: 32 x (out 0x8342 1 <voice>; out 0x8343 1 0x00; out 0x8345 1 0x03; out 0x8343 1 0x0D; out 0x8345 1 0x03), then out 0x8343 1 0x4C; out 0x8345 1 0x00"
    for ($v = 0; $v -lt 32; $v++) {
        Ctl @("out", "0x8342", "1", ("0x{0:X2}" -f $v)) -Quiet | Out-Null
        Ctl @("out", "0x8343", "1", "0x00") -Quiet | Out-Null
        Ctl @("out", "0x8345", "1", "0x03") -Quiet | Out-Null
        Ctl @("out", "0x8343", "1", "0x0D") -Quiet | Out-Null
        Ctl @("out", "0x8345", "1", "0x03") -Quiet | Out-Null
    }
    Ctl @("out", "0x8343", "1", "0x4C") | Out-Null
    Ctl @("out", "0x8345", "1", "0x00") | Out-Null
    Say "Card quiet (all voices stopped, GF1 held in reset)."
    Finish
}
# -Music: Doom plays music on the GUS itself (DMX), which loads instrument
# patches from %ULTRADIR%\MIDI\*.PAT at startup.  Doom 1.9 device numbers:
# 0 none, 1 PC speaker, 2 AdLib, 3 Sound Blaster, 4 PAS, 5 GUS (the working
# DOOMGUS.CFG already uses sfx device 5).
$doomCfg = "doomgus.cfg"
if ($Music) {
    $pats = @(Get-ChildItem (Join-Path $ultra "MIDI") -Filter *.pat -ErrorAction SilentlyContinue)
    if ($pats.Count -eq 0) {
        Say ""
        Say "-Music needs a Gravis UltraSound patch set, and there is none yet."
        Say "Put it here (the folder Doom sees as C:\ULTRASND):"
        Say "    $ultra\MIDI\*.PAT    (the instrument patches, e.g. ACPIANO.PAT)"
        Say "    $ultra\ULTRASND.INI  (if your set has one)"
        Say "From an UltraSound driver/install disk you own. DOSBox-X was not started."
        Finish
    }
    Say ""
    Say "Music on the GUS: $($pats.Count) patches in $ultra\MIDI, ULTRADIR=C:\ULTRASND."
    Say "Doom loads the instruments into the card at startup (by $(if ($Upload -eq 'ddma') { 'DDMA, about 8 ms per KB' } else { 'PIO' }): expect a few seconds with the window frozen)."
    $orig = Join-Path $doomDir "DEFAULT.ORG"
    $cfgPath = Join-Path $doomDir "DOOMGUSM.CFG"
    if (-not $DryRun) {
        (Get-Content $orig) -replace '^(snd_musicdevice\s+)\d+', '${1}5' -replace '^(snd_sfxdevice\s+)\d+', '${1}5' |
            Set-Content -Encoding ascii $cfgPath
    }
    Say "Wrote $cfgPath (snd_sfxdevice 5, snd_musicdevice 5)."
    $doomCfg = "doomgusm.cfg"
}
# Never overwrite an old trace or log.
foreach ($f in @($trace, $log)) {
    if (Test-Path $f) {
        $new = [IO.Path]::GetFileNameWithoutExtension($f) + "-" + (Stamp $f) + [IO.Path]::GetExtension($f)
        Say "Keeping old $(Split-Path -Leaf $f) as $new"
        if (-not $DryRun) { Rename-Item $f $new -Force }
    }
}

# DOSBox-X.
$dbArgs = @("-conf", $conf,
            "-set", "log logfile=$log",
            "-set", "cpu cycles=$(if ($Cycles -match '^\d+$') { "fixed $Cycles" } else { $Cycles })",
            "-set", "isa8888 trace file=$trace",
            "-set", "isa8888 gus upload=$Upload")
if ($Emulated) {
    $dbArgs += @("-set", "isa8888 enabled=false", "-set", "gus gus=true", "-set", "gus gusbase=240",
                 "-set", "gus gusirq=5", "-set", "gus gusdma=1", "-set", "gus ultradir=C:\ULTRASND")
}
if ($RegGap -ge 0 -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus reg write gap us=$RegGap"); Say "Voice register write gap: $RegGap us (-RegGap)" }
if ($NoPioDword -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus pio dword=false"); Say "32-bit upload writes OFF (-NoPioDword)" }
if ($NoBatch -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus batch=off"); Say "Batched uploads OFF (-NoBatch)" }
if ($NoSkip -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus pio skip=false"); Say "Skip of unchanged bytes OFF (-NoSkip)" }
if ($Verify -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus pio verify=true"); Say "Upload readback verify ON (-Verify)" }
if ($ReadAfterWrite -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus read after write=true"); Say "Rule 6 read of base+6 after a card write, before each DDMA arm and at exit, ON (-ReadAfterWrite; needs the DOSBox-X build with 'gus read after write')" }
if ($VoiceWatch -gt 0 -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus voice watch ms=$VoiceWatch"); Say "Streaming voice positions read every $VoiceWatch ms (-VoiceWatch)" }
if ($IrqPoll -gt 0 -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus irq poll us=$IrqPoll"); Say "GUS IRQ status also read every $IrqPoll us (-IrqPoll)" }
if ($IrqTrace -and -not $Emulated) { $dbArgs += @("-set", "isa8888 gus irq trace=true"); Say "GUS IRQ trace on" }
if ($Emulated) {} elseif ($NoPioWord) { $dbArgs += @("-set", "isa8888 gus pio word=false"); Say "16-bit address writes OFF (-NoPioWord)" }
else { $dbArgs += @("-set", "isa8888 gus pio word=true"); Say "16-bit address writes on (default)" }
if ($MaxUploads -gt 0) { $dbArgs += @("-set", "isa8888 gus dma max uploads=$MaxUploads") }
if ($Music) { $dbArgs += @("-c", "SET ULTRADIR=C:\ULTRASND") }
if ($App) {
    # The program's folder is D: (C: stays the Doom folder from gus-doom.conf).
    # ULTRASND=240,1,1,5,5 comes from gus-doom.conf.
    $appDir = Join-Path $t "apps\$App\c"
    if (-not (Test-Path $appDir)) { Say "No ${appDir}: the program is not there."; Finish }
    switch ($App) {
        "st3" {
            $appCmd = "ST3 -s2 -a240"
            Say "Scream Tracker 3.21 (-s2 = Gravis UltraSound, -a240 = port 240)."
            Say "Inside: ESC, Enter (File), Enter (Load), Tab, Enter on ARMANI.S3M, then F5 = play, F8 = stop, Ctrl-Q = quit."
        }
        "secondreality" {
            $appCmd = "SECOND"
            Say "Second Reality. Its setup screen should say Soundcard: Gravis Ultrasound (left/right arrows change it); Enter starts."
            Say "Expect a pause at the start while it loads ~330 KB of samples into the card. ESC quits."
        }
        # Apogee Sound System games: digital sound streams into GUS DRAM by GF1 DMA
        # (about 60-120 DMA uploads a second in emulated runs, 2026-12-12); music
        # from the patch set in C:\ULTRASND (the Doom folder).
        "duke3d" {
            $appCmd = @("cd DUKE3D", "DUKE3D")
            $gcfg = Join-Path $appDir "DUKE3D\DUKE3D.CFG"
            if (-not $KeepGameConfig -and -not $DryRun) {
                # FXDevice/MusicDevice 9 = UltraSound (the shipped defaults are in DUKE3D.ORG)
                (Get-Content $gcfg) -replace '^(FXDevice\s*=\s*)\d+', '${1}9' -replace '^(MusicDevice\s*=\s*)\d+', '${1}9' |
                    Set-Content -Encoding ascii $gcfg
                # ULTRAMID.INI (Duke reads its own copy): the 1024K column uses the 768K patches.
                # The shipped column fills the 1 MB card (1,043,596 of 1,048,576 bytes written,
                # one 896-byte effects buffer left at FFC40, emulated 2026-12-12); the 768K one
                # writes 855,383 bytes and leaves ~188 KB.  Shipped file: ULTRAMID.ORG.
                $udir = Join-Path $appDir "DUKE3D"
                $ini = Get-Content (Join-Path $udir "ULTRAMID.ORG") | ForEach-Object {
                    if ($_ -match '^\d') { $f = $_ -split ','; $f[4] = $f[3]; $f -join ',' } else { $_ } }
                $ini | Set-Content -Encoding ascii (Join-Path $udir "ULTRAMID.INI")
            }
            Say "Duke Nukem 3D shareware. DUKE3D.CFG$(if ($KeepGameConfig) { ' (kept as it is)' } else { ' (set to UltraSound)' }), 9 = UltraSound: $((Select-String $gcfg -Pattern '^(FX|Music)Device' | ForEach-Object { $_.Line.Trim() }) -join ', ')"
            if (-not $KeepGameConfig) { Say "ULTRAMID.INI: 1 MB uses the 768K patch choice, so the effects have card memory left (shipped file: ULTRAMID.ORG)." }
            Say "The title and demos play with sound and music. Space or Enter starts a game, Esc opens the menu, Quit there ends it."
        }
        "rott" {
            $appCmd = @("cd ROTT", "ROTT")
            $gdir = Join-Path $appDir "ROTT"
            $gcfg = Join-Path $gdir "SOUND.ROT"
            if (-not $KeepGameConfig -and -not $DryRun) {
                # SOUND.GUS: SNDSETUP's own file with FX and music on UltraSound (SOUND.SPK: PC speaker effects)
                Copy-Item (Join-Path $gdir "SOUND.GUS") $gcfg -Force
                # GUSMIDI.INI: the 1024K column uses the 768K patches.  With this patch set
                # the shipped 1024K column fills the card (1,040,081 bytes) and GUSWAVE
                # then has no room, on DOSBox-X's own GUS too (2026-12-12).  Shipped file: GUSMIDI.ORG.
                $ini = Get-Content (Join-Path $gdir "GUSMIDI.ORG") | ForEach-Object {
                    if ($_ -match '^\d') { $f = $_ -split ','; $f[4] = $f[3]; $f -join ',' } else { $_ } }
                $ini | Set-Content -Encoding ascii (Join-Path $gdir "GUSMIDI.INI")
            }
            Say "Rise of the Triad shareware. SOUND.ROT$(if ($KeepGameConfig) { ' (kept as it is)' } else { ' (set to UltraSound)' }), 1 = UltraSound, 10 = PC speaker: $((Select-String $gcfg -Pattern '^(FX|Music)Mode' | ForEach-Object { $_.Line -replace '\s+', ' ' }) -join ', ')"
            if (-not $KeepGameConfig) { Say "GUSMIDI.INI: 1 MB uses the 768K patch choice, so the effects have card memory left (shipped file: GUSMIDI.ORG)." }
            Say "The title and demos play with sound and music. Any key for the menu, Esc backs out, Quit ends it."
        }
    }
    $dbArgs += @("-c", "mount d $appDir", "-c", "d:")
    if ($App -in @("duke3d", "rott") -and -not $Music) { $dbArgs += @("-c", "SET ULTRADIR=C:\ULTRASND") }
    foreach ($ac in @($appCmd)) { $dbArgs += @("-c", $ac) }
} elseif (-not $NoDoom) { $dbArgs += @("-c", "doom -config $doomCfg") }
$quoted = $dbArgs | ForEach-Object { if ($_ -match '[\s=]') { "`"$_`"" } else { $_ } }
Say ""
Say "> dosbox-x $($quoted -join ' ')"
Say "GUS uploads by $Upload. Upload limit: $(if ($MaxUploads -gt 0) { $MaxUploads } else { 'none' }). Quit Doom, then close the DOSBox-X window."
if ($DryRun) { Finish }
$p = Start-Process -FilePath $dosbox -ArgumentList $quoted -WorkingDirectory $t -PassThru
$p.WaitForExit()
Say "DOSBox-X exited (code $($p.ExitCode))."
Show-DriverState "after the run"

Write-Report
Finish

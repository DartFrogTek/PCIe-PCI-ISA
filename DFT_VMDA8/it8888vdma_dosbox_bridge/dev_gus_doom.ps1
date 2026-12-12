# One-click GUS Doom test: card setup (once per boot) -> DOSBox-X -> report.
# GUS mode only.  Double-click dev_gus_doom.bat (it elevates and runs this).
#
#   .\dev_gus_doom.ps1                   # Doom, GUS uploads by PIO, no limit
#   .\dev_gus_doom.ps1 -Upload ddma      # uploads by DDMA, stops after 8
#   .\dev_gus_doom.ps1 -MaxUploads 20    # stop uploading after 20
#   .\dev_gus_doom.ps1 -Music            # GUS music too (needs a Gravis patch set,
#                                        # see below)
#   .\dev_gus_doom.ps1 -Music -Emulated  # same Doom + patches on DOSBox-X's own
#                                        # emulated GUS: no card, no bridge (A/B)
#   .\dev_gus_doom.ps1 -NoSkip -Verify   # write every byte; read small uploads back
#   .\dev_gus_doom.ps1 -IrqTrace         # trace every GUS IRQ, 8Fh read, timer ack
#   .\dev_gus_doom.ps1 -App st3          # Scream Tracker 3.21 instead of Doom (see apps\st3)
#   .\dev_gus_doom.ps1 -App secondreality # Future Crew's Second Reality demo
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
    [ValidateSet("pio", "ddma")][string]$Upload = "pio",
    [int]$MaxUploads = -1,   # -1: 0 (no limit) for pio, 8 for ddma
    [string]$Cycles = "60000",  # a number = fixed; or any DOSBox-X cycles value, e.g. "max" or "auto limit 80000"
    [switch]$NoDoom,
    [ValidateSet("", "st3", "secondreality")][string]$App = "",  # a DOS program from isa8888-test\apps instead of Doom
    [switch]$Music,
    [switch]$Emulated,      # bridge off, DOSBox-X's emulated GUS on (no card access)
    [switch]$IrqTrace,      # isa8888 gus irq trace=true
    [int]$RegGap = -1,      # gus reg write gap us (default 50)
    [switch]$NoPioDword,    # gus pio dword=off: 16-bit address + data write per byte (old path)
    [switch]$NoBatch,       # gus batch=off: one driver call per port write (old path)
    [switch]$NoSkip,        # gus pio skip=false: write every upload byte
    [switch]$Verify,        # gus pio verify=true: read 3 bytes of each small upload back
    [switch]$SkipSetup,
    [switch]$Silence,
    [switch]$PioWord,       # accepted, no effect: 16-bit address writes are the default
    [switch]$NoPioWord,     # gus pio word=false: two byte writes per DRAM address
    [switch]$KeepAspm,      # do not turn the root port's ASPM off
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
# The -App programs ran at ~60-67% speed at 60000 cycles even on DOSBox-X's own emulated GUS
# (2026-12-11): this PC can't emulate them that fast.  30000 is plenty for them (a fast 486).
if ($App -and -not $PSBoundParameters.ContainsKey('Cycles')) { $Cycles = "30000" }
if ($MaxUploads -lt 0) { $MaxUploads = if ($Upload -eq "ddma") { 8 } else { 0 } }

$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$ctl    = Join-Path $here "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
# `aspm` is newer than the dist build: use dist if it has it, else the dev build.
$ctlDev = Join-Path $here "..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe"
$dosbox = "C:\Users\Neptune\Documents\GitHub\dosbox-x\bin\x64\Release SDL2\dosbox-x.exe"
$t      = "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test"
$conf   = Join-Path $t "gus-doom.conf"
$trace  = Join-Path $t "trace.txt"
$log    = Join-Path $t "isa8888.log"
$report = Join-Path $t "last-report.txt"
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$doomDir = Join-Path $t "doom"            # mounted as C: in the guest
$ultra  = Join-Path $doomDir "ULTRASND"    # C:\ULTRASND in the guest

$out = New-Object System.Collections.Generic.List[string]
function Say([string]$s) { Write-Host $s; $out.Add($s) }
function Finish {
    if ($DryRun) { Write-Host "`n(dry run: nothing was run, no report written)"; exit }
    $out | Set-Content -Encoding UTF8 $report
    try { ($out -join "`r`n") | Set-Clipboard } catch {}
    Write-Host ""
    Write-Host "Report copied to clipboard, paste it to Claude.  (Also saved as $report)"
    exit
}
function Stamp([string]$path) { (Get-Item $path).LastWriteTime.ToString("yyyyMMdd-HHmmss") }

Say "=== ISA8888 GUS Doom dev run $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')$(if ($DryRun) {' (DRY RUN)'}) ==="
foreach ($p in @($ctl, $dosbox, $conf)) {
    if (-not (Test-Path $p)) { Say "MISSING: $p"; Finish }
}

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
$boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString("o")
$done = (Test-Path $mark) -and ((Get-Content $mark -Raw).Trim() -eq $boot)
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
            if ($Upload -eq "ddma") { Say "Refusing -Upload ddma until a reboot (DDMA after a reinstall blue-screened on 2026-12-11)."; Finish }
            Say "PIO is known to keep working after a reinstall; reboot before any DDMA test."
        }
    }
}
function Ctl([string[]]$a, [switch]$Quiet) {
    if (-not $Quiet) { Say "> it8888ctl $($a -join ' ')" }
    if ($DryRun) { return "" }
    $r = (& $ctl @a 2>&1 | Out-String).TrimEnd()
    if ($r -and -not $Quiet) { Say $r }
    if ($LASTEXITCODE -ne 0) { if ($Quiet) { Say "> it8888ctl $($a -join ' ')"; Say $r }; Say "FAILED (exit $LASTEXITCODE). Stopping. Reboot before trying again."; Finish }
    return $r
}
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
        $boot | Set-Content $mark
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
            $r = (& $aspmExe aspm off 2>&1 | Out-String).TrimEnd()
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
    }
    $dbArgs += @("-c", "mount d $appDir", "-c", "d:", "-c", $appCmd)
} elseif (-not $NoDoom) { $dbArgs += @("-c", "doom -config $doomCfg") }
$quoted = $dbArgs | ForEach-Object { if ($_ -match '[\s=]') { "`"$_`"" } else { $_ } }
Say ""
Say "> dosbox-x $($quoted -join ' ')"
Say "GUS uploads by $Upload. Upload limit: $(if ($MaxUploads -gt 0) { $MaxUploads } else { 'none' }). Quit Doom, then close the DOSBox-X window."
if ($DryRun) { Finish }
$p = Start-Process -FilePath $dosbox -ArgumentList $quoted -WorkingDirectory $t -PassThru
$p.WaitForExit()
Say "DOSBox-X exited (code $($p.ExitCode))."

# Report.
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
Finish

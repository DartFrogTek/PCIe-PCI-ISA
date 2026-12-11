# One-click GUS Doom test: card setup (once per boot) -> DOSBox-X -> report.
# GUS mode only.  Double-click dev_gus_doom.bat (it elevates and runs this).
#
#   .\dev_gus_doom.ps1                   # Doom, GUS uploads by PIO, no limit
#   .\dev_gus_doom.ps1 -Upload ddma      # uploads by DDMA, stops after 8
#   .\dev_gus_doom.ps1 -MaxUploads 20    # stop uploading after 20
#   .\dev_gus_doom.ps1 -NoDoom           # stop at the C:\> prompt
#   .\dev_gus_doom.ps1 -SkipSetup        # never run the card setup
#   .\dev_gus_doom.ps1 -NoPioWord        # PIO with byte address writes (3 per byte, 63% speed)
#   .\dev_gus_doom.ps1 -Silence          # only quiet the card (stop voices, GF1 reset)
#   .\dev_gus_doom.ps1 -DryRun           # print what would run, touch nothing
#
# The card setup runs only once per boot: a second init/bridge-iowin in the
# same boot froze the PC on 2026-12-11.  The boot is recognised by its start
# time, kept in %TEMP%\isa8888-setup-boot.txt, written after setup succeeds.
param(
    [ValidateSet("pio", "ddma")][string]$Upload = "pio",
    [int]$MaxUploads = -1,   # -1: 0 (no limit) for pio, 8 for ddma
    [int]$Cycles = 60000,
    [switch]$NoDoom,
    [switch]$SkipSetup,
    [switch]$Silence,
    [switch]$PioWord,       # accepted, no effect: 16-bit address writes are the default
    [switch]$NoPioWord,     # gus pio word=false: two byte writes per DRAM address
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
if ($MaxUploads -lt 0) { $MaxUploads = if ($Upload -eq "ddma") { 8 } else { 0 } }

$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$ctl    = Join-Path $here "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
$dosbox = "C:\Users\Neptune\Documents\GitHub\dosbox-x\bin\x64\Release SDL2\dosbox-x.exe"
$t      = "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test"
$conf   = Join-Path $t "gus-doom.conf"
$trace  = Join-Path $t "trace.txt"
$log    = Join-Path $t "isa8888.log"
$report = Join-Path $t "last-report.txt"
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"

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
function Ctl([string[]]$a, [switch]$Quiet) {
    if (-not $Quiet) { Say "> it8888ctl $($a -join ' ')" }
    if ($DryRun) { return "" }
    $r = (& $ctl @a 2>&1 | Out-String).TrimEnd()
    if ($r -and -not $Quiet) { Say $r }
    if ($LASTEXITCODE -ne 0) { if ($Quiet) { Say "> it8888ctl $($a -join ' ')"; Say $r }; Say "FAILED (exit $LASTEXITCODE). Stopping. Reboot before trying again."; Finish }
    return $r
}
Say ""
if ($SkipSetup) {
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

# -Silence: the same writes the bridge makes when DOSBox-X closes, and nothing
# else: for each of the 32 voices, voice select (base+102h), reg 00h = 03h
# (voice stop) and reg 0Dh = 03h (volume ramp stop), as it8888ctl
# gus-voice-stop does; then reg 4Ch = 00h (GF1 master reset).  Real ports
# 8342/8343/8345 only.
if ($Silence) {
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
            "-set", "cpu cycles=fixed $Cycles",
            "-set", "isa8888 trace file=$trace",
            "-set", "isa8888 gus upload=$Upload")
if ($NoPioWord) { $dbArgs += @("-set", "isa8888 gus pio word=false"); Say "16-bit address writes OFF (-NoPioWord)" }
else { $dbArgs += @("-set", "isa8888 gus pio word=true"); Say "16-bit address writes on (default)" }
if ($MaxUploads -gt 0) { $dbArgs += @("-set", "isa8888 gus dma max uploads=$MaxUploads") }
if (-not $NoDoom) { $dbArgs += @("-c", "doom -config doomgus.cfg") }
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
    $tr | Select-String "WARN|not started|slow to answer|no TC|NOT RESPONDING|retries=[1-9]" |
        Select-Object -First 15 | ForEach-Object { Say $_.Line }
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
    Say "16-bit address writes $(if ($NoPioWord) { 'OFF' } else { 'on' })"
    Say "--- trace.txt, last 40 lines (PIO upload lines left out):"
    $tr | Where-Object { $_ -notmatch 'GUS PIO #' } | Select-Object -Last 40 | ForEach-Object { Say $_ }
}
Finish

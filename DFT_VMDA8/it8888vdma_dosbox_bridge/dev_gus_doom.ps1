# One-click GUS Doom test: card setup (once per boot) -> DOSBox-X -> report.
# GUS mode only.  Double-click dev_gus_doom.bat (it elevates and runs this).
#
#   .\dev_gus_doom.ps1                   # Doom, GUS uploads by PIO, no limit
#   .\dev_gus_doom.ps1 -Upload ddma      # uploads by DDMA, stops after 8
#   .\dev_gus_doom.ps1 -MaxUploads 20    # stop uploading after 20
#   .\dev_gus_doom.ps1 -NoDoom           # stop at the C:\> prompt
#   .\dev_gus_doom.ps1 -SkipSetup        # never run the card setup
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
function Ctl([string[]]$a) {
    Say "> it8888ctl $($a -join ' ')"
    if ($DryRun) { return "" }
    $r = (& $ctl @a 2>&1 | Out-String).TrimEnd()
    if ($r) { Say $r }
    if ($LASTEXITCODE -ne 0) { Say "FAILED (exit $LASTEXITCODE). Stopping. Reboot before trying again."; Finish }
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
    Say "--- trace.txt, last 40 lines:"
    $tr | Select-Object -Last 40 | ForEach-Object { Say $_ }
}
Finish

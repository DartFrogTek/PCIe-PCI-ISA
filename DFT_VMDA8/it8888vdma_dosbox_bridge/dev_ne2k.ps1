# dev_ne2k.ps1: run DOSBox-X with the real NE2000 (EN-2000PXA) through the
# ISA8888 bridge, card = ne2k (2026-12-14).
#
# The card setup (IT8888 window cfg64 for 300h-31Fh at 8300h) is done by
# dev_ne2k_prom.ps1, once per boot.  This script checks that it ran this boot,
# then starts DOSBox-X with isa8888-test\ne2k.conf and drive C: =
# isa8888-test\net.  If NE2000.COM (Crynwr packet driver) is there it is
# loaded at INT 60h, IRQ 3, 300h; with mTCP's DHCP.EXE and PING.EXE there too,
# -Ping runs DHCP then pings the default gateway.
#
#   cd C:\Users\Neptune\Documents\GitHub\PCIe-PCI-ISA\DFT_VMDA8\it8888vdma_dosbox_bridge
#   .\dev_ne2k_prom.ps1            # once per boot (after a full power-off)
#   .\dev_ne2k.ps1                 # DOSBox-X, packet driver loaded, you type
#   .\dev_ne2k.ps1 -Ping           # + DHCP and a ping of the gateway
#
# The bridge polls the 8390 ISR every emulated ms (the board has no IRQ
# line); -PollUs 250 adds a poll every 250 us between them.

param(
    [switch]$Ping,
    [int]$PollUs = 0,
    [switch]$Trace,            # bridge trace file in isa8888-test: every card access, IRQ, guest CS:IP each 100 ms
    [switch]$NoDriver,
    [switch]$NoIdle,           # DOSBox-X "dos idle api=false": INT 2Fh AX=1680h no longer halts the CPU
    [switch]$MtcpLog,          # mTCP's own debug log: SET DEBUGGING=255, LOGFILE=C:\MTCP.LOG (isa8888-test\net\MTCP.LOG)         # do not load NE2000.COM: you type it at the DOS prompt
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$dosbox = "C:\Users\Neptune\Documents\GitHub\dosbox-x\bin\x64\Release SDL2\dosbox-x.exe"
$t      = "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test"
$conf   = Join-Path $t "ne2k.conf"
$net    = Join-Path $t "net"
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$logf   = Join-Path $here ("ne2k-dosbox-{0}.log" -f (Get-Date -Format "yyyyMMdd-HHmmss"))

function Say([string]$s) {
    $line = "{0}  {1}" -f (Get-Date -Format "HH:mm:ss.fff"), $s
    Write-Host $line
    if (-not $DryRun) { Add-Content -Path $logf -Value $line -Encoding UTF8 }
}

Say "=== ISA8888 NE2000 in DOSBox-X$(if ($DryRun) { ' (DRY RUN)' }) ==="
foreach ($p in @($dosbox, $conf)) { if (-not (Test-Path $p)) { Say "MISSING: $p"; exit 1 } }
if (-not $DryRun -and (Get-Process dosbox-x, it8888ctl, it8888ctl_dev -ErrorAction SilentlyContinue)) {
    Say "Close DOSBox-X and it8888ctl first (the driver allows one user at a time)."; exit 1
}

# the window must have been set up this boot by dev_ne2k_prom.ps1
$bootEv = Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-Boot'; Id=27} -MaxEvents 1 -ErrorAction SilentlyContinue
if ($bootEv) { $boot = $bootEv.TimeCreated.ToString("o") } else { $boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString("o") }
$mw = $(if (Test-Path $mark) { (Get-Content $mark -Raw).Trim() -split '\s+' } else { @() })
if ($mw.Count -lt 2 -or $mw[0] -ne $boot -or $mw[1] -ne "ne2k-300") {
    Say "The NE2000 window is not set up this boot. Run .\dev_ne2k_prom.ps1 first (after a full power-off and boot), then this again."
    if (-not $DryRun) { exit 1 }
}

$haveDrv  = Test-Path (Join-Path $net "NE2000.COM")
$haveDhcp = Test-Path (Join-Path $net "DHCP.EXE")
$havePing = Test-Path (Join-Path $net "PING.EXE")
Say ("drive C: = $net  (NE2000.COM {0}, DHCP.EXE {1}, PING.EXE {2})" -f $(if ($haveDrv) {'yes'} else {'MISSING'}), $(if ($haveDhcp) {'yes'} else {'no'}), $(if ($havePing) {'yes'} else {'no'}))

$dlog = Join-Path $t ("ne2k-dosbox-{0}.log" -f (Get-Date -Format "yyyyMMdd-HHmmss"))
$dbArgs = @("-conf", $conf, "-set", "log logfile=$dlog")
if ($NoIdle) { $dbArgs += @("-set", "dos dos idle api=false"); Say "-NoIdle: INT 2Fh AX=1680h (release time slice) does not halt the CPU" }
if ($PollUs -gt 0) { $dbArgs += @("-set", "isa8888 ne2k irq poll us=$PollUs") }
$tracef = Join-Path $t ("trace-ne2k-{0}.txt" -f (Get-Date -Format "yyyyMMdd-HHmmss"))
if ($Trace) { $dbArgs += @("-set", "isa8888 trace file=$tracef", "-set", "isa8888 trace io=true"); Say "trace: $tracef (every card access, IRQ, and the guest CS:IP every 100 ms)" }
$dbArgs += @("-c", "SET MTCPCFG=C:\MTCP.CFG")
if ($MtcpLog) {
    $ml = Join-Path $net "MTCP.LOG"; if (Test-Path $ml) { Remove-Item $ml }
    $dbArgs += @("-c", "SET DEBUGGING=255", "-c", "SET LOGFILE=C:\MTCP.LOG"); Say "mTCP debug log: $ml"
}
if ($haveDrv -and -not $NoDriver) { $dbArgs += @("-c", "NE2000 0x60 3 0x300") }
elseif ($NoDriver) { Say "-NoDriver: at the C:\> prompt type   NE2000 0x60 3 0x300" }
else { Say "No NE2000.COM in $net : DOSBox-X starts without a packet driver. Put the Crynwr NE2000.COM there to load it." }
if ($Ping -and $NoDriver) { Say "-Ping needs the driver loaded: leave out -NoDriver."; exit 1 }
if ($Ping) {
    if (-not ($haveDrv -and $haveDhcp -and $havePing)) { Say "-Ping needs NE2000.COM, DHCP.EXE and PING.EXE in $net."; exit 1 }
    $gw = (Get-NetRoute -DestinationPrefix 0.0.0.0/0 -ErrorAction SilentlyContinue | Sort-Object RouteMetric | Select-Object -First 1).NextHop
    $dbArgs += @("-c", "DHCP")
    if ($gw) { $dbArgs += @("-c", "PING $gw") }
}
$quoted = $dbArgs | ForEach-Object { if ($_ -match '[\s=]') { "`"$_`"" } else { $_ } }
Say "> dosbox-x $($quoted -join ' ')"
if ($DryRun) { Write-Host "(dry run: DOSBox-X not started)"; exit 0 }
$p = Start-Process -FilePath $dosbox -ArgumentList $quoted -WorkingDirectory $t -PassThru
$p.WaitForExit()
Say "DOSBox-X exited (code $($p.ExitCode))."
if (Test-Path $dlog) {
    Say "ISA8888 lines from the DOSBox-X log ($dlog):"
    Get-Content $dlog | Where-Object { $_ -match 'ISA8888' } | ForEach-Object { Say "  $_" }
}
Say "Paste this output."

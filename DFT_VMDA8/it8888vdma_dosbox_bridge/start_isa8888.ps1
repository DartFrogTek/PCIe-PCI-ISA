# Point the IT8888's ISA decode windows at the card before starting DOSBox-X.
# Run elevated from DFT_VMDA8\it8888vdma_dosbox_bridge, then close it8888ctl
# (it opens the driver exclusively).
#
#   .\start_isa8888.ps1 -Card sb
#   .\start_isa8888.ps1 -Card gus
#
# ONCE PER BOOT, BEFORE THIS SCRIPT, run from it8888vdma_win10_predosbox:
#
#   .\dist\Debug_x64\it8888ctl.exe init
#   .\dist\Debug_x64\it8888ctl.exe bridge-iowin 0 28 3 0x8000 0x8fff
#   .\dist\Debug_x64\it8888ctl.exe bridge-iowin 3 0 0 0x8000 0x8fff
#
# Never run those a second time in the same boot: on 2026-12-11 a second
# init + bridge-iowin on an already configured bridge froze the machine.  This
# script therefore does neither.  It only checks that the IT8888 still answers
# and writes the positive-decode windows.  The bridge allocates the <16 MB DMA
# buffer itself when DOSBox-X starts.
#
# Windows written (alias = ISA port + 8000h unless noted):
#   sb : cfg58 = e4008220  SB 220h-22Fh at 8220h            (16 ports)
#        cfg5C = e2008788  OPL 388h-38Bh at 8788h            (4 ports)
#        cfg60 untouched, so a PicoGUS control window at 81D0h survives.
#        OPL is NOT at 8388h: the driver's init puts the IT8888 DDMA
#        registers at 8380h-83FFh.  NOT YET CONFIRMED ON HARDWARE.
#   gus: cfg5C = e3008340  GF1 340h-347h at 8340h
#        cfg60 = e2008240  240h at 8240h (proven 2026-12-01; the e2 size code
#        may cover only 4 ports, see README "Open hardware questions").
param(
    [ValidateSet("gus", "sb")][string]$Card = "gus",
    [string]$Ctl = "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
)
$ErrorActionPreference = "Stop"
# 2026-12-12: -Card sb is retired.  The person remembers the earlier SB freeze
# at this script; the SB procedure uses dev_sb_setup.ps1 (SB_STEP_TEST_REVIEW.md).
if ($Card -eq "sb") { throw "start_isa8888.ps1 -Card sb is retired: use dev_sb_setup.ps1 (see SB_STEP_TEST_REVIEW.md). Nothing was run." }
if (-not (Test-Path $Ctl)) { throw "Missing $Ctl" }
function Run { & $Ctl @args; if ($LASTEXITCODE -ne 0) { throw "it8888ctl $($args -join ' ') failed" } }

# (a) The IT8888 must still answer config space.  If cmd/status reads all
# ones it has dropped off the bus: touch nothing more and reboot.
$info = & $Ctl info 2>&1 | Out-String
if ($LASTEXITCODE -ne 0) { Write-Host $info; throw "it8888ctl info failed. Is the it8888vdma driver bound and started?" }
Write-Host $info
if ($info -notmatch 'cmd/status\s+0x([0-9a-fA-F]+)') { throw "Could not find cmd/status in 'it8888ctl info' output. Stopping." }
if ($Matches[1] -ieq 'ffffffff') { throw "IT8888 cmd/status reads 0xFFFFFFFF: the device is not answering. Reboot before anything else." }

# (b) Positive-decode windows only.
if ($Card -eq "gus") {
    Run cfgwrite 0x5C 4 0xe3008340
    Run cfgwrite 0x60 4 0xe2008240
} else {
    Run cfgwrite 0x58 4 0xe4008220
    Run cfgwrite 0x5C 4 0xe2008788
}
Write-Host "IT8888 decode windows set for card '$Card'. Close it8888ctl and start DOSBox-X."

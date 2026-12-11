# Prepare the IT8888 for the DOSBox-X bridge.  Run elevated from
# DFT_VMDA8\it8888vdma_dosbox_bridge before starting DOSBox-X, and close
# it8888ctl afterwards (it opens the driver exclusively).
#
#   .\start_isa8888.ps1 -Card gus
#   .\start_isa8888.ps1 -Card sb
#
# This is the same sequence DDMA_PROVEN_2026-12-01.md uses: init, open the
# 8000-8FFF I/O window on both bridges, then one IT8888 positive-decode window
# per port range the card needs.  The bridge allocates the <16 MB DMA buffer
# itself when DOSBox-X starts.
param(
    [ValidateSet("gus", "sb")][string]$Card = "gus",
    [string]$Ctl = "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe",
    [int]$RootBus = 0, [int]$RootDev = 28, [int]$RootFunc = 3,
    [int]$It8893Bus = 3, [int]$It8893Dev = 0, [int]$It8893Func = 0
)
$ErrorActionPreference = "Stop"
if (-not (Test-Path $Ctl)) { throw "Missing $Ctl" }
function Run { & $Ctl @args; if ($LASTEXITCODE -ne 0) { throw "it8888ctl $($args -join ' ') failed" } }

Run init
Run bridge-iowin $RootBus $RootDev $RootFunc 0x8000 0x8fff
Run bridge-iowin $It8893Bus $It8893Dev $It8893Func 0x8000 0x8fff

if ($Card -eq "gus") {
    # proven 2026-12-01: GUS at 240h seen at 8240h / 8340h
    Run cfgwrite 0x5C 4 0xe3008340
    Run cfgwrite 0x60 4 0xe2008240
} else {
    # from picogus_sb_dma_test.ps1: SB at 220h seen at 8220h
    Run cfgwrite 0x58 4 0xe4008220
    # OPL at 388h seen at 8388h.  Same encoding as the 240h window above;
    # not yet confirmed on hardware.
    Run cfgwrite 0x60 4 0xe2008388
}
Run info
Write-Host "IT8888 ready for card '$Card'. Start DOSBox-X now."

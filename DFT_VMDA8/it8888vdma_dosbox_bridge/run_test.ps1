# One runner for every program on every card, in the simulator or on the card.
# It composes a card profile (testkit\cards) and a program profile
# (testkit\programs) and hands them to the card's runner:
#
#   .\run_test.ps1 -List                                      # cards, programs, who runs what
#   .\run_test.ps1 -Program st3 -Sim                          # simulator (sim\simrun.ps1)
#   .\run_test.ps1 -Program secondreality -Sim -Seconds 180 -DspLog 60
#   .\run_test.ps1 -Program duke3d                            # card: dev_sb.ps1 -Program duke3d
#   .\run_test.ps1 -Program st3 -Card gus-picogus             # card: dev_gus_doom.ps1 -App st3
#   .\run_test.ps1 -Program doom -Sim -DryRun                 # print what would run
#
# The card runners keep every safety check they have (setup marker of this
# boot, Fast Startup, driver reinstall, one user at a time, no kill path); the
# simulator runner refuses any DOSBox-X build with driver code in it.  Configs
# a program needs are written before the run and put back after it.  Each run
# ends with pass checks (testkit.ps1 Test-TestRun): DSP commands unknown to
# the bridge, back-to-back card writes, bridge writes during a transfer, the
# ring exit, and in the simulator the byte compare and the speaker state.  A
# HOLD line means the program sent a DSP command that the card profile does
# not list as tested on that card: run a tool stage for it before a card run.
param(
    [string]$Program = "",
    [string]$Card = "sb20-picogus",
    [switch]$Sim,           # the simulator instead of the card
    [string]$Name = "",     # simulator run folder name (default: <program>-<card>)
    [int]$Seconds = 120,    # simulator: close DOSBox-X after this long if the program has not quit
    [int]$DspLog = 0,       # log the first N DSP commands and resets (sb cards)
    [int]$OplLog = 0,       # log the first N OPL writes (sb cards)
    [string]$Cycles = "",   # override the program profile's cycles
    [int]$MusicVol = -1,    # card: Doom music_volume 0-15, Duke3D/ROTT MusicVolume 0-255 (-1: the defaults)
    [int]$SfxVol = -1,      # card: Doom sfx_volume 0-15, Duke3D/ROTT FXVolume 0-255
    [switch]$NoSfx,         # card: music only (effects device off, no SB DMA): Doom, Duke3D, ROTT
    [switch]$Stereo,        # card: Duke3D/ROTT set up as SB Pro 2 stereo, 11000 Hz a side (sb_games.ps1; for -Card sbpro-picogus)
    [int]$Rate = 0,         # card: the program's Rate variable (ST3's -m mixing rate; 0 = the profile's default)
    [switch]$ArmViaDriver,  # card: session ring armed by the driver's auto-init flag (unproven; default the proven path)
    [switch]$MixerRestore,  # no-op: sb mixer restore is the default since 2026-12-14
    [switch]$NoMixerRestore, # card: isa8888 sb mixer restore=false (the old clock fallback)
    [switch]$DryRun,
    [switch]$List
)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $here "testkit\testkit.ps1")

if ($List -or -not $Program) {
    "Cards (testkit\cards):"
    foreach ($n in Get-TestCardNames) { $c = Get-TestCard $n; "  {0,-14} {1}; card runner {2}; simulator {3}" -f $n, $c.Description, $c.CardRunner, $(if ($c.SimRunner) { 'yes' } else { 'no' }) }
    "Programs (testkit\programs):"
    foreach ($n in Get-TestProgramNames) { $p = Get-TestProgram $n; "  {0,-14} {1} ({2}); devices: {3}" -f $n, $p.Title, $p.Licence, ($p.Devices.Keys -join ', ') }
    if (-not $Program) { ""; "Give -Program <name> [-Card <name>] [-Sim]." }
    exit
}
$cardP = Get-TestCard $Card
$progP = Get-TestProgram $Program
if (-not $progP.Devices[$cardP.Kind]) { throw "$($progP.Title) has no setup for a '$($cardP.Kind)' card" }

if ($Sim) {
    if (-not $cardP.SimRunner) { throw "card $Card has no simulator" }
    $a = @{ Name = $(if ($Name) { $Name } else { "$Program-$Card" }); Program = $Program; Card = $Card; Seconds = $Seconds; DspLog = $DspLog; OplLog = $OplLog }
    if ($Cycles) { $a.Cycles = $Cycles }
    if ($DryRun) { $a.DryRun = $true }
    & (Join-Path $here $cardP.SimRunner) @a
    exit
}
switch ($cardP.Kind) {
    "sb" {
        $a = @{ Program = $Program; Card = $Card; DspLog = $DspLog; OplLog = $OplLog }
        if ($Cycles) { $a.Cycles = $Cycles }
        if ($DryRun) { $a.DryRun = $true }
        if ($Program -eq "doom") { $a.CardOpl = $true }   # Doom with music on the card's OPL, as the other programs
        if ($MusicVol -ge 0) { $a.MusicVol = $MusicVol }
        if ($SfxVol -ge 0) { $a.SfxVol = $SfxVol }
        if ($NoSfx) { $a.NoSfx = $true }
        if ($Stereo) { $a.Stereo = $true }
        if ($Rate) { $a.Rate = $Rate }
        if ($ArmViaDriver) { $a.ArmViaDriver = $true }
        if ($NoMixerRestore) { $a.NoMixerRestore = $true }
        & (Join-Path $here $cardP.CardRunner) @a
    }
    "gus" {
        $a = @{}
        if ($Program -ne "doom") { $a.App = $progP.Devices.gus.Native }
        if ($Cycles) { $a.Cycles = $Cycles }
        if ($DryRun) { $a.DryRun = $true }
        if ($DspLog -or $OplLog) { Write-Host "-DspLog/-OplLog are for sb cards: ignored" }
        & (Join-Path $here $cardP.CardRunner) @a
    }
    default { throw "no runner for card kind '$($cardP.Kind)'" }
}

# Sound Blaster 2.0 + AdLib setup for the Apogee Sound System games in
# isa8888-test\apps (2026-12-13), shared by dev_sb.ps1 -Game and
# sim\simrun.ps1 -Game.  Dot-source it, then:
#
#   $g = Set-SbGameConfig -Game duke3d -Tests $t [-DryRun]
#   ... run DOSBox-X with $g.Commands after the conf's autoexec ...
#   Restore-SbGameConfig $g
#
# What it writes (each game's GUS setup stays as it was):
#   duke3d: DUKE3D.CFG [Sound Setup] FXDevice = 0 (Sound Blaster),
#           MusicDevice = 3 (AdLib, OPL2 at 388h), NumVoices = 8,
#           NumChannels = 1 (mono), NumBits = 8, MixRate = 11000,
#           BlasterAddress = 0x220, BlasterType = 3 (SB 2.0),
#           BlasterInterrupt = 5, BlasterDma8 = 1.  Everything else in the
#           file is kept.  A copy goes to DUKE3D.SB; the file as it was is
#           put back after the run (Duke rewrites DUKE3D.CFG when it quits,
#           and dev_gus_doom.ps1 only changes the two device lines).
#   rott:   SOUND.ROT from SOUND.GUS with MusicMode 10 (AdLib), FXMode 2
#           (Sound Blaster), NumVoices 8, NumChannels 1, NumBits 8, plus ROTT's
#           own Sound Blaster keys: SBType 3, SBPort $220, SBIrq 5, SBDma8 1,
#           SBDma16 5, SBMidi $330, SBEmu $620 (it seems not to use BLASTER=).  A copy goes to SOUND.SB; the old SOUND.ROT is
#           put back after the run (dev_gus_doom.ps1 copies SOUND.GUS over it
#           anyway).
# Device numbers: Duke3D 1.3D SETUP (9 = UltraSound, 13 = none, as in
# DUKE3D.ORG); ROTT's own list at the top of SOUND.GUS.  Duke's FXDevice 0 /
# MusicDevice 3 and BlasterType 3 = SB 2.0 are from the Apogee Sound System
# source as I remember it: a guess until a run shows "SB DSP commands".

# Levels (2026-12-13, line-in level calibration): -MusicVol / -SfxVol 0-255
# set the game's own MusicVolume / FXVolume (both games, same file; -1 keeps
# the file's value: 200 / 220 in the shareware setups).  -NoSfx turns the
# effects device off (Duke FXDevice 13 = none, as DUKE3D.ORG; ROTT FXMode 0 =
# Off, SOUND.GUS's list): music only, no SB DMA at all.  Nothing else the
# card sees changes.
function Set-SbGameConfig([string]$Game, [string]$Tests, [switch]$DryRun, [int]$MusicVol = -1, [int]$SfxVol = -1, [switch]$NoSfx) {
    if ($MusicVol -lt -1 -or $MusicVol -gt 255 -or $SfxVol -lt -1 -or $SfxVol -gt 255) { throw "Set-SbGameConfig: -MusicVol/-SfxVol 0-255 (-1 keeps the file's value)" }
    $root = Join-Path $Tests "apps\$Game\c"
    switch ($Game) {
        "duke3d" {
            $dir = Join-Path $root "DUKE3D"; $live = Join-Path $dir "DUKE3D.CFG"; $copy = Join-Path $dir "DUKE3D.SB"
            $append = $null
            $set = [ordered]@{ FXDevice = "0"; MusicDevice = "3"; NumVoices = "8"; NumChannels = "1"; NumBits = "8";
                               MixRate = "11000"; BlasterAddress = "0x220"; BlasterType = "3"; BlasterInterrupt = "5"; BlasterDma8 = "1" }
            if ($NoSfx) { $set.FXDevice = "13" }
            $src = $live; $sep = " = "; $cmds = @("cd DUKE3D", "DUKE3D")
            $what = "Duke Nukem 3D shareware: DUKE3D.CFG FXDevice 0 = Sound Blaster, MusicDevice 3 = AdLib, BlasterType 3 = SB 2.0, 220h IRQ 5 DMA 1, mono 8-bit 11000 Hz, 8 voices (copy in DUKE3D.SB; the old file is put back after the run)"
        }
        "rott" {
            $dir = Join-Path $root "ROTT"; $live = Join-Path $dir "SOUND.ROT"; $copy = Join-Path $dir "SOUND.SB"
            $set = [ordered]@{ MusicMode = "10"; FXMode = $(if ($NoSfx) { "0" } else { "2" }); NumVoices = "8"; NumChannels = "1"; NumBits = "8" }
            # ROTT's own SB keys (in ROTT.EXE's SOUND.ROT template after "; Sound Blaster
            # Settings"; SOUND.GUS has none, and without them ROTT never touched 220h:
            # sim 2026-12-13 13:27, 0 DSP resets, "Sound Blaster not responding").
            # SBType 3 = SB 2.0 in the Apogee Sound System's numbering: a guess.
            $append = [ordered]@{ SBType = "3"; SBPort = '$220'; SBIrq = "5"; SBDma8 = "1"; SBDma16 = "5"; SBMidi = '$330'; SBEmu = '$620' }
            $src = Join-Path $dir "SOUND.GUS"; $sep = $null; $cmds = @("cd ROTT", "ROTT")
            $what = "Rise of the Triad shareware: SOUND.ROT MusicMode 10 = AdLib, FXMode 2 = Sound Blaster, mono 8-bit, 8 voices, SBType 3 (SB 2.0) SBPort `$220 SBIrq 5 SBDma8 1 (copy in SOUND.SB; the old SOUND.ROT is put back after the run)"
        }
        default { throw "Set-SbGameConfig: unknown game '$Game'" }
    }
    foreach ($p in @($dir, $src)) { if (-not (Test-Path $p)) { throw "missing: $p" } }
    if ($MusicVol -ge 0) { $set.MusicVolume = [string]$MusicVol }
    if ($SfxVol -ge 0)   { $set.FXVolume = [string]$SfxVol }
    $lv = @()
    if ($NoSfx) { $lv += "effects device OFF (music only, no SB DMA)" }
    if ($MusicVol -ge 0) { $lv += "MusicVolume $MusicVol" }
    if ($SfxVol -ge 0) { $lv += "FXVolume $SfxVol" }
    if ($lv.Count) { $what += "; levels: " + ($lv -join ", ") }
    $lines = @(Get-Content $src)
    foreach ($k in $set.Keys) {
        $pat = if ($sep) { "^(\s*$k\s*=\s*).*$" } else { "^($k\s+).*$" }
        $hit = $false
        $lines = @($lines | ForEach-Object { if ($_ -match $pat) { $hit = $true; $Matches[1] + $set[$k] } else { $_ } })
        if (-not $hit) { throw "$(Split-Path -Leaf $src): no '$k' line to set" }
    }
    if ($append) {
        $lines = @($lines | Where-Object { $_ -notmatch '^(SB\w+)\s' -and $_ -ne '; Sound Blaster Settings' })
        $lines += @(";", "; Sound Blaster Settings")
        foreach ($k in $append.Keys) { $lines += ("{0,-17}{1}" -f $k, $append[$k]) }
    }
    $old = if (Test-Path $live) { [IO.File]::ReadAllBytes($live) } else { $null }
    if (-not $DryRun) {
        $lines | Set-Content -Encoding ascii $copy
        Copy-Item $copy $live -Force
    }
    [pscustomobject]@{ Game = $Game; Dir = $root; Live = $live; Old = $old; DryRun = [bool]$DryRun; What = $what;
                       Commands = @("mount d $root", "d:") + $cmds }
}

function Restore-SbGameConfig($g) {
    if (-not $g -or $g.DryRun) { return }
    if ($null -ne $g.Old) { [IO.File]::WriteAllBytes($g.Live, $g.Old); "Put back the old $(Split-Path -Leaf $g.Live)." }
}

# Program profile: Doom 1.9 shareware.  Its setup lives in the runners
# (dev_sb.ps1, sim\simrun.ps1, dev_gus_doom.ps1: -MusicVol, -SfxVol, -DoomArgs,
# -CardOpl ...), so the device entries only say "native".
@{
    Name    = 'doom'
    Title   = 'Doom'
    Licence = 'shareware (id Software)'
    Dir     = 'doom'
    Cycles  = '30000'
    Dosbox  = @{}
    Devices = @{
        sb  = @{ Native = 'doom'; ExpectDsp = @() }   # not logged yet: the DSP log came after the Doom runs
        gus = @{ Native = 'doom' }
    }
}

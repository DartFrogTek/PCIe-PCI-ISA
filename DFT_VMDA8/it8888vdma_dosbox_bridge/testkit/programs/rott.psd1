# Program profile: Rise of the Triad shareware 1.3 (Apogee Sound System).
@{
    Name    = 'rott'
    Title   = 'ROTT'
    Licence = 'shareware (Apogee)'
    Dir     = 'apps\rott\c'
    Cycles  = '30000'
    Dosbox  = @{}
    Devices = @{
        sb  = @{
            Config    = 'sbgame:rott'        # SOUND.ROT with ROTT's own SB keys; put back after
            Music     = 'adlib'
            Start     = @('cd ROTT', 'ROTT')
            Steps     = @('The title and demos play with sound and music.', 'Any key for the menu, Esc backs out, Quit ends the game.')
            ExpectDsp = @('1C', '40', '48', 'D1')
            # SB16 card (SBType 6, 16-bit): GUESS from Duke3D (same Apogee Sound System), NOT YET RUN
            ExpectDspByCard = @{ 'sb16-picogus' = @('41', 'B6', 'D1') }
        }
        gus = @{ Native = 'rott' }
    }
}

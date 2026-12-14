# Program profile: Duke Nukem 3D shareware 1.3D (Apogee Sound System).
@{
    Name    = 'duke3d'
    Title   = 'Duke3D'
    Licence = 'shareware (3D Realms)'
    Dir     = 'apps\duke3d\c'
    Cycles  = '30000'
    Dosbox  = @{}
    Devices = @{
        sb  = @{
            Config    = 'sbgame:duke3d'      # sb_games.ps1 Set-SbGameConfig (220h/5/1, SB 2.0, 11000 Hz, AdLib music); put back after
            Music     = 'adlib'
            Start     = @('cd DUKE3D', 'DUKE3D')
            Steps     = @('The title and demos play with sound and music.', 'Esc opens the menu; Quit ends the game (then DOSBox-X closes by itself in the simulator; on the card close the window).')
            ExpectDsp = @('1C', '40', '48', 'D1')   # sim and card 2026-12-13
            # SB16 card (BlasterType 6, 16-bit mono): 41h/42h 2A F8, D1h, B6h 10 FF 00 (card 2026-12-14 02:28)
            ExpectDspByCard = @{ 'sb16-picogus' = @('41', 'B6', 'D1') }
        }
        gus = @{ Native = 'duke3d' }
    }
}

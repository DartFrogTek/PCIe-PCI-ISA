# Program profile: Second Reality (Future Crew, 1993), freeware.
# apps\secondreality\SOURCES.txt: files.scene.org 2nd_real.zip, SHA-256 9DFDB9C3...
# README.1ST: Sound Blaster and SB Pro need 1 MB of EMS; card and mixing
# frequency are chosen on its SETUP screen at start (no command line for it).
@{
    Name    = 'secondreality'
    Title   = 'Second Reality'
    Licence = 'freeware (README.1ST)'
    Dir     = 'apps\secondreality\c'
    Cycles  = '30000'
    Dosbox  = @{ 'dos ems' = 'true' }
    Devices = @{
        sb  = @{
            Start     = @('SECOND')
            Music     = 'none'
            Steps     = @('On the SETUP screen choose Sound Blaster (NOT Pro), port {Base}, IRQ {Irq}, DMA {Dma},',
                          'and the lowest mixing frequency offered at or below 22 kHz. Enter starts.',
                          'Let it run a minute or two, then Esc (it exits to DOS; the simulator closes DOSBox-X).')
            # sbpro-picogus: its SETUP menu then offers only SB Pro stereo, GUS and SB mono, no
            # rate choice; SB Pro stereo = 0Eh 22, 40h E7 (40000 bytes/s, 20000 Hz a side),
            # 48h E8 FD + 91h at each IRQ (2026-12-14 01:55, stereo heard, all PASS)
            StepsByCard = @{
                'sbpro-picogus' = @('On the SETUP screen choose SB Pro stereo (the menu offers only SB Pro stereo, GUS and SB mono; no rate choice),',
                                    'port {Base}, IRQ {Irq}, DMA {Dma} if asked. Enter starts.',
                                    'Let it run a minute or two, then Esc (it exits to DOS); then close the DOSBox-X window.')
            }
            ExpectDsp = @()
        }
        gus = @{ Native = 'secondreality' }  # dev_gus_doom.ps1 -App secondreality
    }
}

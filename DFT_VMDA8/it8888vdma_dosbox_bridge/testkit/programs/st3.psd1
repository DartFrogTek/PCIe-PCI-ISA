# Program profile: Scream Tracker 3.21 (Future Crew), freeware.
# apps\st3\SOURCES.txt: files.scene.org scrmt321.zip, SHA-256 B24A25FA...
# Switches (ST3.DOC 2.x): -s1 Sound Blaster, -s2 GUS, -m### mixing speed (SB
# only), -a### port, -i### IRQ, -c### DMA, -b012 force a 512/1024/2048-byte SB
# buffer.  {Base} {Irq} {Dma} come from the card profile.
@{
    Name    = 'st3'
    Title   = 'Scream Tracker 3'
    Licence = 'freeware (ST3.DOC 1.3)'
    Dir     = 'apps\st3\c'
    Cycles  = '30000'
    # ST3 keeps samples in EMS.  'cpu core = normal': on the dynamic core DOSBox-X died after
    # 30 s of playing with "E_Exit: Ran out of CacheBlocks" (sim, 2026-12-13); the normal
    # core has no code cache.  Guess why only ST3: its mixer is code it writes and rewrites
    # at run time (self-modifying), which the dynamic core recompiles each time.
    Dosbox  = @{ 'dos ems' = 'true'; 'cpu core' = 'normal' }
    Devices = @{
        sb  = @{
            # -m20000: below 22222 Hz, the SB 2.0 limit for normal (not high-speed) DMA;
            # whether ST3 switches to high-speed 90h/91h at some rate is not known (a guess):
            # the first run's DSP command line shows it
            Start     = @('ST3 -s1 -a{Base} -i{Irq} -c{Dma} -m{Rate}')
            Vars      = @{ Rate = '20000' }  # mixing rate (-m); run_test.ps1 -Rate 11000 overrides it (2026-12-14)
            Music     = 'none'
            Steps     = @('ESC, then Enter (File), Enter (Load), Tab, Enter on ARMANI.S3M.',
                          'F5 plays the song; let it play about a minute; F8 stops.',
                          'Ctrl-Q quits to DOS (the simulator then closes DOSBox-X by itself).')
            ExpectDsp = @()                  # unknown until the first simulator run
        }
        gus = @{ Native = 'st3' }            # dev_gus_doom.ps1 -App st3 (ST3 -s2 -a240)
    }
}

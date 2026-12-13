# Card profile: the PicoGUS in GUS mode behind the IT8888 (the 2026-12-11/12 path).
@{
    Name        = 'gus-picogus'
    Description = 'PicoGUS as Gravis UltraSound at 240h, IRQ 5, DMA 1'
    Kind        = 'gus'
    Devices     = @('gus')
    Base        = '240'
    Irq         = 5
    Dma         = 1
    Ports       = ''                    # set by gus-doom.conf
    Blaster     = ''
    Ultrasnd    = '240,1,1,5,5'
    Bridge      = @{}
    Dosbox      = @{}
    SetupScript = 'dev_gus_doom.ps1 (its own first-run-this-boot setup)'
    SetupMarker = 'gus'
    CardRunner  = 'dev_gus_doom.ps1'
    SimRunner   = ''                    # no GUS simulator
    Caps        = @{ Pcm = 'GF1, 32 voices, 1 MB'; Opl = 'none' }
    TestedDsp   = @()
}

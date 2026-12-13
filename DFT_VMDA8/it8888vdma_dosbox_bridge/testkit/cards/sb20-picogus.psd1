# Card profile: the PicoGUS v4.1.1 in Sound Blaster mode behind the IT8888.
# What sits behind the bridge, and how the bridge and DOSBox-X are set for it.
# Read by testkit.ps1; used by run_test.ps1, dev_sb.ps1 -Program and
# sim\simrun.ps1 -Program.
@{
    Name        = 'sb20-picogus'
    Description = 'PicoGUS v4.1.1 SB build as Sound Blaster 2.0 (DSP 2.01) at 220h, IRQ 5, DMA 1, OPL2 at its base+0..3'
    Kind        = 'sb'                  # the sound device a program is told about: sb (with adlib)
    Devices     = @('sb', 'adlib')      # program device entries this card can serve
    Base        = '220'
    Irq         = 5
    Dma         = 1
    Ports       = '220-22f,388-38b:8220'  # guest ports -> real ports (OPL 388h-38Bh to the card's base+0..3)
    Blaster     = 'A220 I5 D1 T3'       # T3 = SB 2.0
    Ultrasnd    = ''
    # DOSBox-X [isa8888] options for a card run ("isa8888 <key>=<value>")
    Bridge      = @{
        'sb ring'                             = 'true'
        'sb irq from card'                    = 'true'
        'sb lag us'                           = '0'
        'sb opl read after write'             = 'true'
        'sb read after write during transfer' = 'true'
    }
    # Output levels, ONE setting for every program on this card (2026-12-13: the person
    # wants a general balance, not values per game).  The bridge writes them to the
    # card's mixer once at start with the card idle (isa8888 sb mixer fm / voice).
    # dev_sb.ps1 -MixerFm / -MixerVoice override them for one run (measuring).
    #   MixerFm    26h FM (OPL) volume: FFh = loudest, already the top.
    #   MixerVoice 04h voice (PCM) volume: AAh.  v4.1.1 firmware: each nibble step
    #              is 3.0 dB (99h -3, BBh +3, CCh +6, DDh +9, EEh +12 dB from AAh).
    #   Measured with tools\audiocap\levels.ps1 (music-only and effects-only
    #   recordings of each program; it recommends one MixerVoice for all of them).
    # The games' own volumes follow ONE convention, not tuned per game:
    #   music at the game's maximum, effects at the game's shipped default.
    #   Doom: music_volume 15 (max), sfx_volume 8 (DEFAULT.ORG).  Duke3D and ROTT:
    #   their files' MusicVolume 200 / FXVolume 220 for now (music not yet at their
    #   maximum 255: left as it was until the line-in measurements; a guess that
    #   255 is about +2 dB).  -MusicVol / -SfxVol / -NoSfx override them for one run.
    Levels      = @{
        MixerFm    = 255
        MixerVoice = 170
    }
    # DOSBox-X's own devices that must stay off this card's ports
    Dosbox      = @{
        'sblaster sbtype'   = 'none'
        'sblaster sbbase'   = '2a0'
        'sblaster oplmode'  = 'none'
        'mixer nosound'     = 'true'
        'speaker pcspeaker' = 'false'
    }
    # Per-boot card setup, once after a full power-on (the runner checks the marker; it never runs it)
    SetupScript = 'dev_sb_setup.ps1'
    SetupMarker = 'sb'
    CardRunner  = 'dev_sb.ps1'          # the card run (all the safety checks live there)
    SimRunner   = 'sim\simrun.ps1'      # the simulator run (simulator-only DOSBox-X)
    Caps        = @{
        Dsp            = '2.01'
        Pcm            = '8-bit mono only'
        MaxRateNormal  = 22222           # 40h up to D3h on a real SB 2.0; the PicoGUS takes any time constant
        HighSpeed      = 'firmware: 90h/91h start auto-init/single-cycle like 1Ch/14h and do not lock out commands (real SB: only a DSP reset ends them)'
        Opl            = 'OPL2 (the SB build decodes 388h-38Bh at base+0..3)'
        Mixer          = 'none on SB 2.0 except 82h (IRQ status), 04h/26h volumes'
        Speaker        = 'D1h on; D3h and a DSP reset off; output is 0 while off (sbdsp_sample_stereo)'
    }
    # DSP commands whose bus traffic has passed on this card (it8888ctl sb-step-test
    # stages 3-7 and apogee=, Doom, Duke3D and ROTT through the bridge).  A command a
    # program sends that is not here is flagged as "not yet tested on this card".
    TestedDsp   = @('14', '1C', '40', '48', 'D0', 'D1', 'D3', 'DA', 'E1', 'F2')
    # Rates (Hz) the bridge has played on this card in DOSBox-X runs (isa8888*.log, 2026-12-13:
    # Doom 11111, Duke3D/ROTT 10989) or a tool stage has played on it with the ring armed
    # (sb-step-test 7 mode=scloop, 2026-12-13: 20000 Hz steps 1/3-5, 8000 Hz step 2).
    # Anything else: HOLD until a tool stage plays it.
    TestedRates = @(8000, 10989, 11111, 20000)
    # Transfer kinds proven on this card ('sc-loop' = a single-cycle 14h longer than the
    # guest's looping auto-init 8237 buffer, as ST3 / Second Reality use: tool stage
    # sb-step-test 7 mode=scloop steps 2-5 passed, 2026-12-13).
    TestedModes = @('sc-loop')
    # Ring exits proven on this card (start of the 'SB ring exit:' text).  'single cycle
    # still playing' = DSP reset on the live channel mid-14h (mode=scloop step=4).
    TestedExits = @('card idle', 'DAh, block-end IRQ', 'single cycle still playing')
}

# Card profile (2026-12-14): the PicoGUS v4.1.1 SB build set to SB type 6 (DSP 4.05)
# with CMD_SBTYPE 31h (pgus_set_sb_mode_safe.ps1 -SbType 6).  PROVEN on the card for the
# Tested lists below (tool sb-step-test 7 sb16=1..4 with recordings 02:15-02:24; Doom,
# Duke3D mono/stereo, ROTT through the bridge 02:26-02:38); anything outside them is still
# flagged "not yet tested on this card".  Firmware facts are from the v4.1.1 source (sbdsp.cpp): the type
# changes only the DSP version reply (E1h) and the speaker default (always on for SB16);
# all DSP commands and the SB16-style mixer (82h: bit 0 8-bit IRQ, bit 1 16-bit IRQ)
# exist in every type.  BLASTER H1: the PicoGUS has one 8-bit DRQ/DACK pair, so 16-bit transfers use DMA 1.
@{
    Name        = 'sb16-picogus'
    Description = 'PicoGUS v4.1.1 SB build as Sound Blaster 16 (DSP 4.05, SB type 6) at 220h, IRQ 5, DMA 1 (16-bit data over the same 8-bit DMA 1), OPL3 at its base+0..3 (proven for the Tested lists, 2026-12-14)'
    SbType      = 6                   # CMD_SBTYPE 31h value the card must hold (runner check: to do)
    Draft       = $false                # 2026-12-14: proven for the Tested lists (every list non-empty, so they still gate)
    Kind        = 'sb'                  # the sound device a program is told about: sb (with adlib)
    Devices     = @('sb', 'adlib')      # program device entries this card can serve
    Base        = '220'
    Irq         = 5
    Dma         = 1
    Ports       = '220-22f,388-38b:8220'  # guest ports -> real ports (OPL 388h-38Bh to the card's base+0..3)
    Blaster     = 'A220 I5 D1 H1 T6'
    Ultrasnd    = ''
    # DOSBox-X [isa8888] options for a card run ("isa8888 <key>=<value>")
    Bridge      = @{
        'sb ring'                             = 'true'
        'sb irq from card'                    = 'true'
        'sb lag us'                           = '0'
        'sb opl read after write'             = 'true'
        'sb read after write during transfer' = 'true'
    }
    # Output levels: card defaults, nothing written (2026-12-14, the person: "set it
    # to what it should be default ... we shouldn't mess with this").  Empty Levels:
    # dev_sb.ps1 passes isa8888 sb mixer fm/voice = -1, which the bridge reads as
    # "do not write" (isa8888.cpp: -1 -> cfg 0; sb_mixer_init writes nothing for 0),
    # so the card keeps its own mixer values.  PicoGUS v4.1.1 power-on values
    # (sbdsp.cpp sbdsp_init -> sbmixer_reset): voice 04h = EEh, FM 26h = EEh,
    # master 22h = FFh.  A mixer value written by an earlier run or tool step stays
    # until the card is powered off (or a mixer reset, 00h).
    # dev_sb.ps1 -MixerFm / -MixerVoice still write a value for one run (measuring;
    # 04h/26h nibble steps are 3.0 dB each, v4.1.1 table).  Put MixerFm/MixerVoice
    # keys here to make a written value the default again.
    # The games keep their own shipped volumes: Doom sfx_volume 8 and
    # music_volume 8 (DEFAULT.ORG); Duke3D and ROTT MusicVolume 200 / FXVolume
    # 220 (their files).  -MusicVol / -SfxVol / -NoSfx override them for one run.
    # Earlier tuned values (2026-12-13): FM FFh, voice AAh, Doom music 15;
    # measurements in SB_STEP_TEST_REVIEW.md 42f-42g (tools\audiocap\levels.ps1).
    Levels      = @{}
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
        Dsp            = '4.05'
        Pcm            = '8/16-bit mono and stereo; 16-bit samples go over the 8-bit DMA 1 (BLASTER H1 = D1); bridge 2026-12-14: Bxh/Cxh on the session ring, 82h bit 1 + 2xFh for 16-bit, D9h exit, D5h/D6h (unit tests only, NOT YET RUN ON THE CARD)'
        MaxRateNormal  = 22222           # 40h up to D3h on a real SB 2.0; the PicoGUS takes any time constant
        HighSpeed      = 'firmware: 90h/91h start auto-init/single-cycle like 1Ch/14h and do not lock out commands (real SB: only a DSP reset ends them)'
        Opl            = 'OPL3 (dbopl3 build; 388h-38Bh at base+0..3 proven as OPL2 only, bank 2 / OPL3 mode unproven)'
        Mixer          = 'SB16 mixer (30h-47h, 80h/81h IRQ/DMA select, 82h IRQ status: bit 0 8-bit, bit 1 16-bit, acknowledged by 2xEh / 2xFh reads)'
        Speaker        = 'always on for SB16 (sbdsp_set_type: speaker_on = major >= 4); D1h/D3h ignored'
    }
    # DSP commands whose bus traffic has passed on this card (it8888ctl sb-step-test
    # stages 3-7 and apogee=, Doom, Duke3D and ROTT through the bridge).  A command a
    # program sends that is not here is flagged as "not yet tested on this card".
    # 2026-12-14 02:15 (boot 02:14:08, type 6, DSP 4.05): sb-step-test 7 session=1 sb16=1 = D1h, 41h 56 22
    # (22050 Hz), C6h 00 FF 07 over the armed ring, DAh exit: 107 card IRQs, 0 timed, health OK.
    TestedDsp   = @('41','42','B6','C6','D0','D1','D3','D5','D9','DA','E1','F2')   # 42h/D0h/D3h/D5h: Duke3D 02:28 (D5h pause at quit, then reset)   # B6h/D9h: sb16=2 02:22 (tool 02:21), clean recording; F2h: Doom through the bridge 02:26 (DMX IRQ check, ring not armed)
    # Rates (Hz) the bridge has played on this card in DOSBox-X runs (isa8888*.log, 2026-12-13:
    # Doom 11111, Duke3D/ROTT 10989) or a tool stage has played on it with the ring armed
    # (sb-step-test 7 mode=scloop, 2026-12-13: 20000 Hz steps 1/3-5, 8000 Hz step 2).
    # Anything else: HOLD until a tool stage plays it.
    TestedRates = @(22000, 22050, 44000)   # 22000: Duke3D B6h mono 11000 Hz (22000 bytes/s) 02:28; 44000: Duke3D -Stereo B6h mode 30h, 0 timed at 30000 and 60000 cycles 02:36/02:38   # sb16=1, 8-bit mono (C6h), 02:15
    # Transfer kinds proven on this card ('sc-loop' = a single-cycle 14h longer than the
    # guest's looping auto-init 8237 buffer, as ST3 / Second Reality use: tool stage
    # sb-step-test 7 mode=scloop steps 2-5 passed, 2026-12-13).
    TestedModes = @('sb16-8bit','sb16-16bit')   # tool sb16=1..4 (mono and stereo, mode 00h/10h/20h/30h) 02:15-02:24; bridge: Doom C6h mode 20h (41h 11025, 22050 bytes/s) 02:26
    # Ring exits proven on this card (start of the 'SB ring exit:' text).  'single cycle
    # still playing' = DSP reset on the live channel mid-14h (mode=scloop step=4).
    TestedExits = @('card idle')   # bridge: Doom 02:26 (DSP reset by the game, then 'SB ring exit: card idle: read 022C ... finish')
}

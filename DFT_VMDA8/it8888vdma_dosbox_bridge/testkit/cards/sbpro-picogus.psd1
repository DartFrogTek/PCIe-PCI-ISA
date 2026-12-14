# Card profile (2026-12-14; Draft off 2026-12-14 02:40): the PicoGUS v4.1.1 SB build set to SB type 4
# (DSP 3.01) with CMD_SBTYPE 31h (pgus_set_sb_mode_safe.ps1 -SbType 4).  PARTLY PROVEN
# (boot 2026-12-14 00:13): sb-step-test 2/4/7 (11111 Hz, 14h, 48h+1Ch, DAh) and Doom
# twice (00:15:37, 00:20:30 -DspLog 60: 22222 Hz, 48h+90h high-speed auto-init, SB Pro
# stereo by mixer 0Eh=02 during play, FAh in detection).  Only what is in the Tested
# lists below ran in this type; anything else is flagged "not yet tested on this card".  Firmware facts are from the v4.1.1 source (sbdsp.cpp): the type
# changes only the DSP version reply (E1h) and the speaker default (always on for SB16);
# all DSP commands and the SB16-style mixer (82h: bit 0 8-bit IRQ, bit 1 16-bit IRQ)
# exist in every type.  Type 4 (Pro 2) rather than 2 (Pro, dual OPL2): the card has an OPL3.
# 00:26-00:48: Duke3D, ROTT (mono and -Stereo: 0Eh=22, 40h D2, 48h FF 01, 1Ch), ST3 -m11000
# (sc-loop), all clean.  Both Apogee games write mixer 04h mid-transfer in this type: dev_sb
# now always passes isa8888 sb mixer restore=true (index 82h back after it; proven: tool
# mixwrite=200 and Duke3D/ROTT 00:45-00:48 with every IRQ from the card); -NoMixerRestore
# for the old clock fallback.
@{
    Name        = 'sbpro-picogus'
    Description = 'PicoGUS v4.1.1 SB build as Sound Blaster Pro 2 (DSP 3.01, SB type 4) at 220h, IRQ 5, DMA 1, OPL3 at its base+0..3 (proven for the Tested lists, 2026-12-13/14)'
    SbType      = 4                   # CMD_SBTYPE 31h value the card must hold (runner check: to do)
    Draft       = $false                # 2026-12-14: proven for the Tested lists below (type 4 runs 00:11-01:55); the lists still gate
    Kind        = 'sb'                  # the sound device a program is told about: sb (with adlib)
    Devices     = @('sb', 'adlib')      # program device entries this card can serve
    Base        = '220'
    Irq         = 5
    Dma         = 1
    Ports       = '220-22f,388-38b:8220'  # guest ports -> real ports (OPL 388h-38Bh to the card's base+0..3)
    Blaster     = 'A220 I5 D1 T4'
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
        Dsp            = '3.01'
        Pcm            = '8-bit mono and stereo (mixer 0Eh bit 1; the time constant is set for twice the rate)'
        MaxRateNormal  = 22222           # 40h up to D3h on a real SB 2.0; the PicoGUS takes any time constant
        HighSpeed      = 'firmware: 90h/91h start auto-init/single-cycle like 1Ch/14h and do not lock out commands (real SB: only a DSP reset ends them)'
        Opl            = 'OPL3 (dbopl3 build; 388h-38Bh at base+0..3 proven as OPL2 only, bank 2 / OPL3 mode unproven)'
        Mixer          = 'SB16-style mixer chip in the firmware; SB Pro registers 04h/22h/26h/0Eh are among its registers; 82h is the IRQ status'
        Speaker        = 'D1h on; D3h and a DSP reset off; output is 0 while off (sbdsp_sample_stereo)'
    }
    # DSP commands whose bus traffic has passed on this card (it8888ctl sb-step-test
    # stages 3-7 and apogee=, Doom, Duke3D and ROTT through the bridge).  A command a
    # program sends that is not here is flagged as "not yet tested on this card".
    # Type 4, 2026-12-14: tool stages 2/4/7 (14h 1Ch 40h 48h D1h D3h DAh E1h) and Doom
    # (14h 40h 48h 90h D1h E1h F2h FAh).
    # 91h: Second Reality "SB Pro stereo" 2026-12-14 01:55:58 (DOSBox-X 01:55:07): 48h E8 FD + 91h
    # at each IRQ, transfers 8-20+ each ended by the card's IRQ (0 timed), stereo heard, all PASS.
    TestedDsp   = @('14','1C','40','48','90','91','D0','D1','D3','DA','E1','F2','FA')   # D0h: Duke3D, ROTT 00:26-00:27
    # Rates (Hz) the bridge has played on this card in DOSBox-X runs (isa8888*.log, 2026-12-13:
    # Doom 11111, Duke3D/ROTT 10989) or a tool stage has played on it with the ring armed
    # (sb-step-test 7 mode=scloop, 2026-12-13: 20000 Hz steps 1/3-5, 8000 Hz step 2).
    # Anything else: HOLD until a tool stage plays it.
    # Type 4, 2026-12-14: 11111 (40h A6, tool stages 4 and 7), 22222 (40h D3, Doom, 90h,
    # stereo: 11111 Hz a side).
    TestedRates = @(8000, 10989, 11111, 21739, 22222, 40000)   # 40000: Second Reality SB Pro stereo (40h E7, 20000 Hz a side) 01:55   # 8000: ST3 detection (40h 83, 5-byte 14h) 00:35; 10989: Duke3D, ROTT (40h A5) 00:26-00:27; 21739: Duke3D, ROTT -Stereo (40h D2, 1Ch) 00:33-00:34
    # Transfer kinds proven on this card ('sc-loop' = a single-cycle 14h longer than the
    # guest's looping auto-init 8237 buffer, as ST3 / Second Reality use: tool stage
    # sb-step-test 7 mode=scloop steps 2-5 passed, 2026-12-13).
    # Type 4, 2026-12-14: 'hs-autoinit-stereo' = 48h + 90h with mixer 0Eh bit 1 (Doom).
    # 'sc-loop' (ST3 / Second Reality) has not run in type 4 yet.
    # 2026-12-14 01:31 (tool built 01:29): sb-step-test 7 stereo=2 = 40h D3 (22222 bytes/s stereo,
    # 11111 Hz a side), 48h FF 01, 90h high-speed auto-init driven by the tool, stopped by a DSP
    # reset with the channel live; 780 card IRQs, 0 timed, 0 back-to-back writes, recording L/R
    # correct.  Block 23.0617 ms (-932 ppm; firmware model -967).  01:13: stereo=1 (1Ch, 40h D2)
    # twice, -573/-518 ppm (model -558).  Duke3D -Stereo 01:27 with sb clock steer: all PASS.
    # NOTE: mixer 0Eh is NOT reset by a DSP reset nor by the bridge's exit: after a stereo run
    # the card stays stereo until power-off (or a 0Eh/00h mixer write).
    # 'hs-single-stereo' = 48h + 91h high-speed single cycle with 0Eh bit 1, re-issued at each IRQ
    # over the guest's looping 4096-byte buffer (Second Reality, 01:55).
    TestedModes = @('hs-autoinit-stereo', 'autoinit-stereo', 'sc-loop', 'hs-single-stereo')   # sc-loop: ST3 -m11000 00:35 (31 over a 1024-byte looping buffer); autoinit-stereo: 48h + 1Ch with mixer 0Eh bit 1 (Duke3D, ROTT -Stereo)
    # Ring exits proven on this card (start of the 'SB ring exit:' text).  'single cycle
    # still playing' = DSP reset on the live channel mid-14h (mode=scloop step=4).
    # Type 4, 2026-12-14: Doom twice; tool stage 7 ended by DAh and its block-end IRQ.
    TestedExits = @('card idle', 'DAh, block-end IRQ')
}

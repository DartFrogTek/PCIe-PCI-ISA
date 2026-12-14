# DFT_VMDA8 (IT8888 driver and DOSBox-X bridge): roadmap

Items for later, in no fixed order.

## Card control app: taskbar icon and volume control

Added 2026-12-14.

**Why:** a small program for users of the it8888vdma driver: a taskbar (tray) icon that manages the card. When the card behind the IT8888 is a sound card, it also gives volume sliders or boxes for the card itself.

For now everything stays stock: no mixer writes, and the games keep their shipped volumes. Line-in recordings measured the card's FM music 3 to 14 dB under its digital effects (SB_STEP_TEST_REVIEW.md 42f-42g). But the speakers in use are poor, so it isn't clear how much of what was heard is the card and how much the speakers. Instead of fixed per-game or per-card values, users get a control.

**Scope, first cut:**

- **Status in the tray:**
  - the card found (IT8888 link, windows, which card profile);
  - the driver loaded or not;
  - whether DOSBox-X or a tool has the driver open.
- **For Sound Blaster cards** (sb20-picogus): sliders for FM (mixer 26h), voice (04h) and master (22h, if the card build honours it). Each control steps 3 dB per nibble, from the PicoGUS v4.1.1 table, with a "card default" button that puts back the power-on values (04h EEh, 26h EEh, 22h FFh).
- **Where the values live:** saved to the card profile's `Levels` (testkit\cards\<card>.psd1), or the app's own settings. The bridge writes them once at start with the card idle, the path proven 2026-12-13. An empty `Levels` means nothing written, which is today's default.
- **Later:** a GUS (gus-picogus) page with the matching controls.

**Safety rules to settle before building:**

- Only one opener of the driver at a time. While DOSBox-X has it, the app must not open the card. A live change would go through the bridge itself, queued between guest accesses:
  - save and restore the game's 224h index (the bridge tracks it as `sb_mix_idx`);
  - a read after each write (no back-to-back card writes).
- Until a tool stage proves a mixer write in the middle of a transfer on the card, "live" means: applied at the next start, or with the card idle.
- Games that write the mixer themselves (SB Pro and later; none in the current SB 2.0 set) are logged by the bridge as "SB mixer write by the game". The app's levels would apply on top of these as a scale, decided once such a game is tested.

**Tools already there for it:**

- it8888ctl `sb-step-test 2 mixdump=1 [mixset=RR:VV,...]` reads or sets the mixer with the card idle.
- dev_sb.ps1 `-MixerFm`/`-MixerVoice`.
- tools\audiocap (record and levels.ps1) to measure with line-in.

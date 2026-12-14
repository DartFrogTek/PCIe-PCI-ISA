# ISA8888 DOSBox-X bridge

Run a DOS program in DOSBox-X on Windows 10 and have it talk to the **real** ISA
card behind the ISA8888: port I/O, IRQ and 8-bit DMA. The card makes the sound;
DOSBox-X only emulates the PC around it.

It sits on top of the `it8888vdma` driver in `../it8888vdma_win10_predosbox` and
uses only IOCTLs that driver already has, in the order `it8888ctl
gus-ddma-tone-test` proved on 2026-12-01. **No driver change is needed.**

## Status

| Piece | State |
|---|---|
| Bridge core (`core/isa8888_bridge.c`) | Passes `tests/test_bridge.c` against a simulated IT8888 + GF1 + SB DSP. |
| Windows backend (`core/isa8888_backend_win32.c`) | Runs against the it8888vdma driver (VS2022 build). |
| DOSBox-X glue (`dosbox-x/isa8888.cpp`) | Built into DOSBox-X (VS2022, Release SDL2 x64) and run on the ISA8888 machine. |

**Proven on hardware, 2026-12-11 (GUS mode only):** shareware Doom runs on the
PicoGUS in GUS mode with clean sound, uploads by PIO, no lock, clean shutdown.
With 16-bit address writes (`gus pio word`, now the default): 91.7 s emulated
in 95.2 s real (96% speed), 7,811 uploads, 6.7 ms and 873 port writes per
512-byte upload, 4 us per port access. With byte address writes: 246 s real,
19,411 uploads, 9.5 ms and 1,317 port writes per upload, 63% speed.

**SB mode: step tests 2-7 pass on the card (2026-12-12); DOSBox-X not yet.**
The earlier lock-ups came from the IT8888 window layout. With 8220h in
cfg58, and the chip's default windows cfg5C = E3000330 and cfg60 = E2000388
left enabled, one SB port read made the next IT8888 config read take 45 ms
(all ones: a completion timeout), and a burst of those froze the PC. With
the GUS-like layout (cfg5C = E3008340, cfg60 = E4008220, cfg58 not written)
that read is lost in 0.02 ms and the next reads work. `dev_sb_setup.ps1`
uses that layout by default. See `SB_STEP_TEST_REVIEW.md` section 6.

**GUS uploads by DDMA: working (2026-12-12).** Doom ran at 96% speed with
clean sound: 5,178 DDMA uploads, no timeouts, no fallbacks
(`dev_gus_doom.ps1 -Upload ddma -MaxUploads 0`, settle driver). Since then
DDMA is the default (`gus upload = ddma`, `dev_gus_doom.ps1` with no options),
and PIO is the automatic fallback. After any ISA
I/O cycle, the IT8888's DDMA window answers again only once a bus-3 config cycle
has run. A window access before that hangs the PC (`ddma-step-test 12`,
2026-12-12). The driver now does one throw-away config read before every
window burst (`IOCTL_IT8888_GET_FEATURES` bit 2). With it, `ddma-step-test`
stages 1-8 passed on 2026-12-12: 386 of 386 transfers, every one verified,
no freeze (`DDMA_LOCK_INVESTIGATION.md`).

**IRQs are always polled.** On the rev 00 board the IT8888's SERIRQ pin only
has its pull-up, and the PCI INTA#-INTD# pins are not connected (checked in
`ISA8888_KiCAD\ISA8888.kicad_pcb`), so no card IRQ can reach the host.

## What works, by card type

`card = generic` passes ports through and nothing else. Enough for AdLib/OPL
music, MPU-401 output, and card setup tools such as `pgusinit`.

`card = gus` (PicoGUS in GUS mode, or a real GUS), the proven profile:

- All GF1 ports go to the card, so voices, DRAM pokes and timers work as PIO.
- **DMA sample upload** (GF1 reg 41h bit 0), `gus upload = pio` (default): the
  bridge copies the guest's buffer from emulated memory and writes it into GUS
  DRAM itself, byte by byte with the address set per byte (as
  `gus-known-good-selftest-safe` does), applying the GF1's MSB-invert
  transforms. No DDMA is armed and bit 0 of reg 41h never reaches the card.
  The guest gets TC (reg 41h bit 6), the 8237 at terminal count and, if asked
  for, the DMA IRQ (status bit 7) from latches. The emulator is stalled for
  the upload.
- `gus upload = ddma` runs the DDMA sequence (arm, kick, poll, finish) that
  stages 6-8 proved. It needs a driver that reports DDMA config settle;
  without one the bridge logs a warning and uploads by PIO. After one failed
  upload (arm failure, no TC, or a TC poll slower than 20 ms) the rest of the
  session uploads by PIO.
- **IRQ**: the status port (base+6) is polled every `status poll ms` (default 2)
  of emulated time and the guest IRQ follows it. The game's IRQ/DMA latch
  writes (base+0Bh) stay in the bridge (`gus pass latches = false`).

`card = sb` (PicoGUS in SB mode, or a real Sound Blaster): unsupported for now, it locked the PC four times on 2026-12-11. Kept for reference:

- All DSP, mixer and OPL ports go to the card.
- **8-bit DMA playback**: the bridge follows the DSP command stream (time
  constant, block size, `14h`, `1Ch`, `90h`/`91h`, ADPCM, SB16 `Cxh`, pause,
  continue, exit auto-init, reset) and arms the DDMA channel just before the
  last command byte reaches the card.
  - Single cycle: armed for exactly the block; finished a few ms after the
    predicted end; then the IRQ is raised.
  - Auto-init: armed in segments of whole blocks (32 KB by default) with 2 KB
    of slack. The IT8888 reads the *host* buffer, so the part the card is about
    to play is re-copied from guest RAM every millisecond (games refill after
    each IRQ). At the end of a segment the channel is masked and re-armed from
    where the 8237 shadow stands.
  - **Session ring (`sb ring = true`, the default since 2026-12-13; NOT yet
    run on hardware).** The channel is armed ONCE, right after the game's
    first `40h xx` (time constant) has reached the card - the point every
    clean step test armed at (21:16: gate after A6h, ARM, settle, 839Bh
    auto-init, START, then `48h FF 07 1Ch` with the channel live, 30 s clean;
    a config cycle after `48h FF 07` failed 3 of 7) - as an 8237 auto-init
    ring over a fixed 32 KB host buffer, and finished only when DOSBox-X lets
    go of the card. No DDMA call happens in between (the bridge refuses and
    counts any). Single-cycle blocks are written into the ring where the card
    will take them (the count is exact); auto-init data is written half a ring
    ahead of the card's position and refreshed every 4 ms. The position comes
    from the DSP rate plus the card's own block IRQ (mixer 82h bit 0, read only
    near each block end), so the card clock (-932 ppm) does not add up. A game
    with no 40h gets the arm at its start command ("LATE arm" in the log).
    Exit: DAh and the card's block-end IRQ (or a DSP reset + 2 ms), a card
    read, then the finish behind the backend gate. Unproven parts and the
    design: SB_DDMA_PLAN.md section 8. Segments (`sb ring = false`,
    `dev_sb.ps1 -Segments`) remain as they were.
  - Stop rule (rule 5, 2026-12-12): never leave the card's channel masked
    while the card may still ask for a byte. PicoGUS v4.1.1 keeps its last
    DMA request (DREQ high) after D0h or a DSP reset until one more DACK, and
    the command after a run that finished under a playing card froze. So the
    guest's DSP reset is let through on a live channel and the finish waits
    2 ms; D0h no longer finishes; DAh finishes one block + 50 ms after the
    last block's IRQ; a guest mask keeps the real channel live on silence
    until unmask, reset or exit; emulator exit and the 20 ms slow-access stop
    send a DSP reset on the live channel before the finish. Segments mode
    still finishes under the card if the emulator stalls past a segment's
    watchdog deadline; the session ring has no deadline and never finishes
    under a playing card (a guest reset or D0h leaves its last request to the
    live channel).
  - Read-after-write rule (rule 6, 2026-12-12, UNPROVEN: a config cycle after a
    guard read still wedged at 19:26, and the guard read is no longer issued
    before a finish, see SB_STEP_TEST_REVIEW.md section 15): in SB mode a config cycle or a
    DDMA-window access is never the next bus cycle after a card write. A write
    to 22Ch followed directly by a config read wedged the IT8888 and the IT8893
    3 times out of 3 (root port logs a non-fatal error, the IT8893's own config
    space stops answering, 100 ms of waiting does not clear it, only a power-off
    does); the same write followed by one card read, then config, was clean 12
    times out of 12. The bridge reads base+0Ch (DSP write-buffer status, no
    side effect; base+0Eh would acknowledge the guest's IRQ) after any card
    write before every DDMA arm and ring arm (not before a finish: rule 2 comes
    first), and when it lets go of
    the card. The Windows backend does the same for the watchdog's and close's
    finishes. Finish gate: before every DDMA_ARM and DDMA_FINISH the backend
    times one raw config read; 20 ms or a refusal refuses that IOCTL and every
    later one (the driver FINISH chain after a wedge froze the PC, 19:51).
    A guard read that fails or takes 20 ms stops all DDMA calls (no
    finish either) and asks for a power-off. The exit line counts the guard
    reads. GUS mode is unchanged. it8888ctl does the same for every command
    (`port-cfg-probe guard=0` turns it off to reproduce the wedge on purpose).
  - A card port access of 20 ms or more stops the bridge (channel finished,
    no more card access, the game hears silence). The bridge refuses to start
    unless cfg5C = E3008340 and cfg60 = E4008220 (`dev_sb_setup.ps1`).
- **IRQ**: segments predict block IRQs from the sample rate on the host
  clock. The session ring raises the game's IRQ when the card's own block IRQ
  shows in mixer 82h bit 0 (PicoGUS answers it; read near each expected block
  end, the game's mixer index put back), and from time if it does not show
  within 5 ms (`sb irq from card = false`: time only). The game's read of 2xEh
  still goes to the card and drops its line. `F2h` raises the IRQ immediately.
- The emulated 8237's address and count advance in step, for games that read
  the DMA count to find the play position.

Not supported yet: recording and GUS DRAM readback (ISA to RAM), 16-bit DMA
channels (5 to 7, SB16 `Bxh`), more than one card at a time.

## OPL (AdLib) music on the card (SB mode, 2026-12-13)

**Port mapping:**
- `dev_sb.ps1 -CardOpl` maps the game's 388h-38Bh to real **8220h-8223h**.
  The PicoGUS SB firmware also decodes the OPL at SB base +0..3, so the
  proven SB window (cfg60 = E4008220) carries the music and no new IT8888
  window is needed.
- Reads of 389h/38Bh are answered by the bridge: on the card base+1/+3 are
  DSP reads.
- 388h status is answered from the card's idle status, except while the
  game runs an OPL timer.

**Rule: a read of base+0 (8220h) after every card write**, the "sb opl read
after write" and "sb read after write during transfer" options, both on by
default.
- **Evidence:** a card write made during SB DMA can wedge the IT8888 (config
  reads then take about 45 ms and return FFFFFFFF).

  | Writes during SB DMA | Wedges |
  |---|---|
  | plain OPL writes | 3 in about 492 000 |
  | mixer writes | several, earlier |
  | `sb-step-test 7 opl=2000 oplread=2` (select, read 8220, data, read 8220) | 0 in 600 000 |
  | Doom runs on the card with the rule | 0 |
  | 1.2 M reads during DMA | 0 (reads have never wedged) |

- Every wedge trace ends with a write not closely preceded by a read.
- **The mechanism is still open.** "A write right after a write" fits the
  traces, but it is a hypothesis.
- Unchanged values are skipped as a whole select + data pair
  (`sb opl all writes=true` sends every one).

**After a wedge:**
- A Start-menu restart does **not** clear it: the PC hung on a black screen
  after Windows shut down. Power off at the wall.
- `it8888ctl_dev.exe alive` and `dev_sb_setup.ps1` check this first.

**Volume:**
- Doom's AdLib music is about 20 dB below the test note: average carrier
  level 24-31 against 0.
- The card plays OPL during DMA at full level (stage 7 `oplnote=1|2`).
- `-CardOpl` now defaults to Doom music_volume 15 and sfx_volume 8, plus
  card mixer **26h (FM) = FFh** and **04h (voice) = AAh**. Each mixer value
  is written once at the game's first SB access, card idle, each write
  followed by a read.
- 2026-12-14: back to stock. Doom keeps its DEFAULT.ORG volumes (music_volume
  8, sfx_volume 8) and nothing is written to the card's mixer unless
  `-MixerFm`/`-MixerVoice` is given (card profile `Levels = @{}`). The PicoGUS
  powers on with 04h = EEh and 26h = EEh. Measurements: SB_STEP_TEST_REVIEW.md
  42f-42g.
  - Heard: "works way better".
  - Override with `-MusicVol`, `-SfxVol`, `-MixerFm`, `-MixerVoice`; -1
    leaves the mixer alone.
  - The card keeps mixer values until power-off (a guess).
  - Levels vary from song to song: E1M1 music is loud, the first demo's
    quiet. These defaults are a middle ground the person chose by ear.
    A per-output level tool and a measured calibration (line-in recording
    with tools/audiocap) are later items.

**At exit:**
- The bridge keys off every OPL channel, and the rhythm keys, that the game
  left playing.
- This runs after the ring has finished; each write is followed by a read,
  and the last access is a read.
- It fixes the note left playing when DOSBox-X closes.

**Diagnostics:**
- the "AdLib detail" exit line;
- `-OplLog N` (`sb opl log=N`): the game's first N OPL writes in
  isa8888.log. It slows startup.
- sim `-OplStatus 0` makes the sim card answer status 00h like the
  dbopl3 card.

### Duke Nukem 3D and Rise of the Triad (SB 2.0 + AdLib on the card, 2026-12-13)

- Commands:
  - `.\dev_sb.ps1 -Game duke3d`
  - `.\dev_sb.ps1 -Game rott`
  - `sim\simrun.ps1 -Game duke3d|rott` (simulator)
- Same bridge options as Doom `-CardOpl`.
- `sb_games.ps1` writes the game's sound config and puts the old one back
  after the run:
  - Duke3D: `DUKE3D.CFG`, FXDevice 0, MusicDevice 3, BlasterType 3,
    11000 Hz mono 8-bit.
  - ROTT: `SOUND.ROT`, FXMode 2, MusicMode 10.
- Static review and unit test: `SB_STEP_TEST_REVIEW.md` section 37.
- PROVEN on the card (boot 06:07:41, runs 10:10:08 and 10:11:56; section 38a):
  music and sound effects in both games, 99% speed, 0 back-to-back card writes,
  all IRQs from the card, clean exit ("card idle: read, finish").
- Speaker: on the PicoGUS in SB 2.0 mode, the sound only plays while the
  speaker is on. D1h turns it on; D3h and a DSP reset turn it off. Both games
  send their one D1h after their last reset, right before 1Ch. The simulator's
  exit line "N bytes played with the speaker OFF" must be 0. Sequences and
  the `it8888ctl sb-step-test 7 mode=autoinit apogee=start|stop|restart`
  stages: section 38.
- Levels still open: the music is low and the effects far too loud (worse than
  Doom). Calibrate with measured levels once the audio cable is here.
- Quit the game, then close DOSBox-X. Never kill DOSBox-X during a card run:
  the bridge's exit (stop the card, finish the channel, key off the OPL) would
  not run.

### One runner: card profiles x program profiles (testkit, 2026-12-13)

`run_test.ps1` combines a card profile with a program profile and passes the run to that card's runner:
- `testkit\cards\<name>.psd1`: what sits behind the bridge. It holds the port map, IRQ/DMA, BLASTER/ULTRASND, bridge options, the setup marker for this boot, the card runner and simulator runner, the card's capabilities, and the DSP commands already tested on that card.
- `testkit\programs\<name>.psd1`: one game, demo or tracker. It holds the folder, the start commands for each sound device (`{Base} {Irq} {Dma}` are filled in from the card), any config hook (the old file is put back after the run), the extra DOSBox-X settings, the steps for you, and the DSP commands expected.
- `testkit\testkit.ps1`: loads the profiles, writes and restores the config, and runs the pass checks at the end of every run:
  - PASS/FAIL on DSP commands unknown to the bridge, back-to-back card writes, bridge writes during a transfer, refused DDMA calls and the ring exit;
  - in the simulator, also the byte compare and the bytes played with the speaker off;
  - **HOLD** when a program sends a DSP command that the card profile does not list as tested on that card. Run a tool stage for it before a card run.

| What | Command |
|---|---|
| list cards and programs | `.\run_test.ps1 -List` |
| simulator | `.\run_test.ps1 -Program st3 -Sim -DspLog 60` (= `sim\simrun.ps1 -Name st3-sb20-picogus -Program st3 ...`) |
| card, SB | `.\run_test.ps1 -Program duke3d` (= `.\dev_sb.ps1 -Program duke3d`, the same as `-Game duke3d`) |
| card, GUS | `.\run_test.ps1 -Program st3 -Card gus-picogus` (= `.\dev_gus_doom.ps1 -App st3`) |
| what would run | add `-DryRun` |

- The old commands still work: `dev_sb.ps1 -Game duke3d|rott`, `-CardOpl`, `simrun.ps1 -Game`, and every Doom option.
- The card runners keep all their checks: the setup marker for this boot, Fast Startup, a driver reinstall, one user at a time, and no kill path.
- The read after every card write is forced in `dev_sb.ps1`, so a profile cannot turn it off.
- A new card of a kind that already exists (for example an SB Pro mode) needs only a new profile. A new kind needs a profile plus a runner.
- Programs so far: doom, duke3d, rott, st3, secondreality.

## Safety rules it enforces

These come straight from `DDMA_PROVEN_2026-12-01.md`; the tests check them.

1. Nothing ever reads the IT8888 DDMA window or config space. Completion comes
   from the card (GUS) or the clock (SB).
2. Once a transfer is known complete, the next access to the bridge is
   `DDMA_FINISH`. No grace sleep.
3. Only DMA channel 1 or 3 can be configured, and only that channel is ever
   unmasked. Anything else is refused at startup (the channel-0 freeze).
4. If `DDMA_FINISH` reports the IT8888 is still not answering, the bridge goes
   dead: every later read returns FFh and nothing touches the hardware until
   DOSBox-X is restarted. Reboot before more DDMA, as the notes say.
5. A watchdog thread in the Windows backend finishes a transfer the emulator
   left armed past its deadline (pause, menu, debugger, slow disk), so a
   stalled emulator cannot leave a channel unmasked past terminal count.
6. DDMA uploads only with a driver that reports DDMA config settle
   (`GET_FEATURES` bit 2). After one failed DDMA upload the bridge falls back
   to PIO. A TC poll slower than 20 ms ends polling at once, because the
   IT8888 hangs after a few timed-out accesses.

## Layout

```
core/isa8888_bridge.[ch]          the logic; plain C, no emulator or OS in it
core/isa8888_backend_win32.[ch]   DeviceIoControl on \\.\IT8888VDMA + watchdog
core/it8888_public.h              forwards to the driver's public.h
dosbox-x/isa8888.cpp              DOSBox-X adapter and [isa8888] config section
dosbox-x/install_into_dosbox-x.sh copies the files into a DOSBox-X tree, wires them in
dosbox-x/isa8888.conf.example     config blocks for GUS, SB and OPL-only
start_isa8888.ps1                 IT8888 window setup before starting DOSBox-X
tests/                            simulated-card tests, no hardware needed
```

The core talks to the emulator through a small callback table
(`isa8888_host`), so a DOSBox Staging adapter would be one more file like
`dosbox-x/isa8888.cpp`.

## Build

1. Get DOSBox-X source (tested against v2024.03.01).
2. From MSYS2 or Git Bash:
   `dosbox-x/install_into_dosbox-x.sh /path/to/dosbox-x`
3. Build DOSBox-X.
   - MinGW (MSYS2): `./build-mingw-sdl2` as in DOSBox-X's `BUILD.md`. The
     script already added the files to `src/hardware/Makefile.am`.
   - Visual Studio: add `isa8888.cpp`, `isa8888_bridge.c` and
     `isa8888_backend_win32.c` from `src/hardware` to the `dosbox-x` project
     (existing items), then build.

If the script cannot make its edits on a newer DOSBox-X, do them by hand:

- `src/dosbox.cpp`: declare `void ISA8888_AddConfigSection(void);` and call it
  in `DOSBOX_SetupConfigSections()` just before the `autoexec` section is added.
- `src/gui/sdlmain.cpp`: declare `void ISA8888_Init();` and call it after
  `DONGLE_Init();` in the init list.

## Run

**Quick GUS Doom test:** double-click `dev_gus_doom.bat`. It elevates, runs the
card setup only on the first run after each boot, starts DOSBox-X with
`isa8888-test\gus-doom.conf`, a crash-safe trace and Doom, keeps old
traces/logs, and copies a report to the clipboard (also
`isa8888-test\last-report.txt`): uploads, time per upload, emulated vs real
seconds and the speed percentage. Switches: `-NoPioWord` (byte DRAM address
writes instead of the default 16-bit ones), `-Silence` (only quiet the card: stop all voices,
GF1 reset), `-NoDoom`, `-SkipSetup`, `-DryRun`, `-App duke3d` / `-App rott` (Apogee shareware games that stream sound by GUS DMA; see `DDMA_LOCK_INVESTIGATION.md`), `-Upload pio` (never arm
DMA; the default `ddma` falls back to PIO by itself), `-MaxUploads N` (stop
uploading after N; default no limit).

By hand:

1. Bind the IT8888 to the `it8888vdma` driver. The floppy driver
   (`dftfdc`) matches the same hardware ID and has a newer date, so pick
   "IT8888 PCI-to-ISA VDMA/DDMA Diagnostic Driver" by hand in Device Manager
   (Update driver > Browse > Let me pick).
2. **Once per boot**, elevated, from `..\it8888vdma_win10_predosbox\dist\Debug_x64`:
   ```
   it8888ctl init
   it8888ctl bridge-iowin 0 28 3 0x8000 0x8fff
   it8888ctl bridge-iowin 3 0 0 0x8000 0x8fff
   it8888ctl cfgwrite 0x5C 4 0xe3008340
   it8888ctl cfgwrite 0x60 4 0xe4008240
   it8888ctl in 0x8246 1
   ```
   The last line must not read FFh. Use `e4008240` (16 ports, 240h-24Fh), not
   the old `e2008240` (4 ports): with `e2`, the status port 8246h is outside the
   window and every access to it takes about 1.5 ms. A second init/bridge-iowin
   in the same boot froze the PC once.
3. In DOSBox-X: `[isa8888] enabled=true, card=gus, base=240, irq=5, dma=1`,
   the emulated GUS off, and `ULTRASND=240,1,1,5,5` in the guest (see
   `isa8888-test\gus-doom.conf`).
4. The log shows the port mapping and on exit the counters, the PIO totals and
   the port access time (7 us average on 2026-12-11).
5. If the card keeps looping a sound after a crash: `dev_gus_doom.ps1 -Silence`,
   or `it8888ctl out 0x8343 1 0x4C` then `it8888ctl out 0x8345 1 0x00`.

PIO details: the bridge keeps a copy of every GUS DRAM byte it has written
(1 MB plus a valid bit per byte) and skips bytes the card already holds (15%
in the Doom run); a guest write to base+107h forgets that byte, a GF1 reset
(reg 4Ch bit 0 clear) forgets all of it. A changed byte costs 3 port writes
(104h, 105h: the GF1 only acts on a 16-bit register when 105h is written; then
107h), or 2 with `gus pio word = true` (the default; the IT8888 splits the
16-bit write to 104h into 104h then 105h, proven on 2026-12-11), or 1 with
`gus pio dword = true` (the default since 2026-12-11; script `-NoPioDword` turns it off): one
32-bit write to 104h that the IT8888 splits into 104h (address low), 105h (address high,
executes 43h), 106h (filler 0; the GF1 has no write port there, the PicoGUS firmware ignores
it) and 107h (data). `it8888ctl io-timing` measured every PCI I/O transaction at about 6 us
plus about 0.9 us per ISA byte cycle, so a changed byte costs 9.5 us this way instead of 15
(16-bit address write + data write), and read the byte back correctly. Per-upload trace lines are not
committed to disk one by one (that cost about 6 ms each). When the bridge is
destroyed (DOSBox-X exit or reset) it stops all 32 voices and leaves the GF1 in
reset, as it8888ctl gus-voice-stop and gus-enable-dac do.

**GUS music (`dev_gus_doom.ps1 -Music`).** Doom plays music on the GUS itself and loads instrument patches from `%ULTRADIR%\MIDI\*.PAT` at startup. Put a Gravis patch set in `isa8888-test\doom\ULTRASND\MIDI` (plus `ULTRASND.INI` if the set has one); the script writes `DOOMGUSM.CFG` (sfx and music device 5 = GUS), sets `ULTRADIR=C:\ULTRASND` and refuses to start without patches. The patch load goes through the PIO path: at the measured ~13 us per byte, about 7 s per 512 KB, with the DOSBox-X window frozen meanwhile; uploads over 4 KB get a `large upload` trace line before and after. Voice (wave/ramp) and timer IRQs are polled; a guest read of reg 8Fh or write of reg 45h acknowledges them, so one still pending at the next poll is raised again.

DDMA history: 512-byte uploads every ~7 ms locked the PC on the 17th cycle
with a 10 ms TC poll, and on the 2nd with a 1 ms poll and a clean finish
(driver: cfg04=02800007, no retries, no overflow bits); the lock is inside the
next arm. Traces: `isa8888-test\trace-lock1.txt`, `trace-lock2.txt`.

`[isa8888]` settings: `enabled`, `card` (`generic`/`gus`/`sb`), `base`, `irq`,
`dma`, `ports`, `alias` (default `8000`), `status poll ms` (default 2; 1
starved DOSBox-X with `cycles=max`), `trace file` (every bridge message,
committed to disk line by line so it survives a hard freeze, except the
per-upload lines). GUS: `gus upload` (`ddma` default, `pio`), `gus pio word` (on), `gus pio dword` (on),
`gus pass latches` (off), `gus dma max uploads` (0 = no limit),
`gus reg write gap us` (50, confirmed drone-free in a Doom music run; 100 is the fallback via -RegGap 100: after the game writes a voice register 00h-0Dh,
its next GF1 register write waits until this much real time has passed; the
PicoGUS misses voice stops written in a burst, which left music notes droning
in attract mode; 0 = off), `gus pio skip` (on; script `-NoSkip` writes every
byte), `gus pio verify` (off; script `-Verify` reads 3 bytes of each upload
of 512 bytes or less back and warns on a mismatch), `gus irq trace` (off;
script `-IrqTrace`). DDMA only:
`ddma rate` (default 120000 bytes/s), `gus dma poll ms` (1),
`gus min dma gap ms` (2), `gus raw kick` (off: the kick goes out with the rate
bits and DMA IRQ enable cleared, as the proven tool sends it).

Batched uploads (`gus batch`, default `auto`; script `-NoBatch` = `off`): with an it8888vdma
build that has `IOCTL_IT8888_PORT_BATCH` (added 2026-12-11, additive: same port allowlist
and port access as PORT_WRITE, at most 4096 ops / 500 us per op / 50 ms of delays per call),
the bridge sends a GUS PIO upload's port writes in one driver call per 4096 writes instead of
one call per write, in exactly the same order (simulator-tested). With an older driver it
falls back by itself. isa8888.log says which: `GUS uploads: batched port writes` or
`one driver call per port write (...)`; the exit summary adds `GUS port batches: ...`.

Other GUS programs: `.\dev_gus_doom.ps1 -App st3` (Scream Tracker 3.21 with its example song
ARMANI.S3M) or `-App secondreality` (Future Crew's demo) run a freeware DOS program from
`isa8888-test\apps\<name>\c` (drive D:) instead of Doom; `-Emulated` works with them too.
On DOSBox-X's emulated GUS both load their samples by DRAM pokes (107h), use no GF1 DMA,
no GF1 timers and no GUS IRQs during play (tempo from the PC timer), so they test the plain
port pass-through rather than the PIO/IRQ paths Doom needs.


`ports` is a hex list of guest ranges. Each range goes to guest port + `alias`,
or to an explicit real port after `:`: `388-38b:8788` sends 388h-38Bh to real
8788h-878Bh. Defaults: gus `240-24f,340-347`; sb `220-22f`. AdLib on the
card in SB mode: add `388-38b:8220` (the PicoGUS SB build decodes OPL at its
base+0..3; `dev_sb.ps1 -CardOpl`; SB_STEP_TEST_REVIEW.md section 26). In SB
mode every real port must be inside 8220-822F.
**Real ports 8380h-83FFh are the IT8888's own DDMA registers** (the driver's
init puts channel 0 at 8380h), so the bridge refuses to start if any range
lands there; that is why OPL cannot use the plain 8000h alias.

### Root port ASPM (measured 2026-12-12)

The BIOS of this PC (ThinkCentre M93p, Intel 8 Series root port 0:28.3)
leaves PCIe ASPM (L0s+L1) on for the card's link, and Windows' "Link State
Power Management = Off" does not change it. With the root port's Link
Control ASPM bits cleared (`it8888ctl aspm off`), `it8888ctl io-timing`
(batched) went from:

| access | ASPM on | ASPM off |
|---|---|---|
| 8-bit read 8246 / 8343 | 7.00 / 7.03 us | 3.52 / 3.42 us |
| 8-bit write 8343 | 6.91 us | 3.45 us |
| 16-bit write 8344 | 7.84 us | 4.32 us |
| upload pattern (16-bit + 8-bit) | 7.49 us/op | 3.86 us/op |
| one 32-bit upload write | 9.47 us | 6.09 us |

Half of the old "6 us per PCI I/O" was the link waking from L0s. The driver
call (~3.4 us, one call per op: 6.7-9.1 us) is now as large as the bus
access, so batching matters more. `dev_gus_doom.ps1` runs `aspm off` before
every real-card run (it lasts until reboot; `-KeepAspm` skips it).

## Bring-up order

1. **GUS PIO, no DMA** (`gus-pio.conf`): proven 2026-12-11.
2. **GUS uploads by PIO** (`gus-doom.conf`, Doom): proven 2026-12-11.
3. **16-bit address writes** (`gus pio word`): proven 2026-12-11, 96% speed.
4. **One 32-bit write per byte** (`gus pio dword`): io-timing check passed 2026-12-11; game runs pending.
5. Batched port writes did not help (the bus round trip is the cost, not the driver call).
6. GUS DDMA uploads: proven 2026-12-12 with the settle driver
   (`ddma-step-test` 1-8, then Doom: 5,178 uploads at 96% speed). SB mode: unsupported, it locks the PC.

## Open hardware questions

- **CPU I/O during a live DDMA transfer.** The tools stayed off the bridge
  while a transfer ran, and an early poll once put the IT8888 into its
  retry-overflow state. SB playback cannot avoid it: music and IRQ
  acknowledges overlap the transfer. If step 4 misbehaves, try the
  non-concurrent setting from the notes (`cfgwrite 0x54 4 0x0C003F3F`).
- **Finishing mid-transfer.** Auto-init segments end with a mask while the
  card is still requesting. The driver's DPC path was written for this, but it
  has not been exercised.
- **SB IRQ timing is predicted, not observed.** A re-arm can repeat or drop a
  byte or two per segment (the simulation shows one byte over six segments).
  If the IT8888 turns out to route the ISA IRQ to INTx, the bridge should use
  it instead; the driver's `WAIT_IRQ` would first need its own queue, because
  the default queue is sequential and a blocked wait would stall all I/O.
- **Driver cleanup on close.** If DOSBox-X crashes with a channel armed, the
  watchdog dies with it. The driver should finish the channel when its handle
  closes.
- **OPL window.** Not needed: AdLib goes to 8220h-8223h inside the SB
  window (section 26 of SB_STEP_TEST_REVIEW.md). `dev_sb_setup.ps1 -Opl`
  (cfg64 = E2008788) is unused and unproven. The SB window is proven only as
  cfg60 = E4008220 with cfg5C = E3008340 (2026-12-12 E3). The old layout,
  `cfg58 = e4008220`, causes config timeouts.
- **Second init in one boot froze the machine (2026-12-11).** The old
  `start_isa8888.ps1` re-ran `init` and both `bridge-iowin` commands on a
  bridge that was already set up that boot, and the PC hard-froze. The script
  no longer does either; do them once per boot by hand.
- **58h/60h read back as FFFFFFFF (2026-12-11).** After
  `cfgwrite 0x58 4 0xe4008220`, `cfgread` of 58h and of 60h both returned
  0xFFFFFFFF. The window written to 60h just before had worked (PicoGUS
  firmware string read through it). Cause not known: the registers may not
  read back through this path, or the IT8888 had stopped answering config
  space. `start_isa8888.ps1` now checks `info` first.
- **Window size code.** The low bits of the top byte of a decode window are a
  size code: `e2` = 4 ports, `e3` = 8, `e4` = 16 (as in `applydefs.ps1`: 220h
  `e4`, 330h `e3`, 388h `e2`). Confirmed for GUS on 2026-12-11: with
  `e2008240` the status port 8246h is outside the window; `e4008240` is the
  value to use.

## Tests

```
tests/run_tests.sh
```

Simulates the clock, the DDMA channel, a GF1 and an SB DSP, plus a guest with
an 8237 and RAM. It checks data integrity end to end (GUS upload including a
wrap inside the 64 KB page; SB single cycle; 8 seconds of SB auto-init with a
game-style refill after every IRQ), IRQ counts and timing, the 8237 shadow,
the `ports` syntax including `:realport`, the refusal of ranges that land on
8380h-83FFh, and the safety rules above.

## When DDMA falls back to PIO

The report then shows `uploads by PIO` on the `ISA8888: gus card at ...` line,
plus one of these:
- `gus upload = ddma refused: this it8888vdma does not report DDMA config
  settle`: an older driver. Install the current one.
- `GUS DMA uploads stopped (<reason>): PIO uploads from now on.`: an upload
  failed. The stats line shows `N fallbacks to PIO` and, for no TC,
  `N without TC`.
- `Using PIO uploads on this boot: no DDMA after a reinstall until a reboot`:
  the driver was reinstalled after this boot started (dev_gus_doom.ps1).

## Roadmap

See [../ROADMAP.md](../ROADMAP.md). First item: a taskbar icon and card control app with volume sliders (FM, voice, master) for sound cards. Design notes: SB_STEP_TEST_REVIEW.md 42f; measurements: 42g. Tools already there: it8888ctl `sb-step-test 2 mixdump=1 [mixset=...]`, tools\audiocap, levels.ps1.

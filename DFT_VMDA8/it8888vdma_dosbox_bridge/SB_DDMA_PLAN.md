# Sound Blaster over DDMA: inventory, design and staged test plan

Status 2026-12-12: this is a plan only. Nothing has been run and no code has
changed for it. Statements marked "guess" are not verified.

Status 2026-12-13: sections 1-7 are the original plan. Section 8 records the
recipe the step tests proved on 2026-12-12/13 and the session ring the bridge
now uses by default (`sb ring = true`, bridge option (a)). The bridge with the
session ring has NOT been run on hardware yet.

## 1. What already exists

### Bridge (`core/isa8888_bridge.c`, card `sb`)
- **Ports.** The SB base is 220h; the defaults are IRQ 5 and DMA 1. Guest
  ports pass through to the real alias, as for the GUS. The README documents
  the mapping.
- **DSP command parser.** `sb_write` and `sb_exec` follow every 2xCh command
  and its argument bytes.
  - 40h sets a time constant; 41h/42h set the SB16 rate; 48h sets the block
    size.
  - Single-cycle commands: 14h, the ADPCM commands 74h-77h and 16h/17h, and
    91h.
  - Auto-init commands: 1Ch, 90h, 7Dh, 7Fh, 1Fh, and Cxh with bit 2.
  - Silence: 80h. Pause and continue: D0h/D4h. Exit auto-init: DAh. Forced
    IRQ: F2h.
  - Not supported, with a warning: 16-bit Bxh, and recording.
  - The parser runs before the last command byte reaches the card. So the
    DDMA channel is armed before the card can raise DREQ.
- **Streaming (`sb_arm_segment`, `sb_service`, `sb_refresh`):**
  - The bridge copies the guest's 8237 buffer into the host DMA buffer and
    arms DDMA for one segment.
  - Single-cycle: the exact count. The bridge finishes the channel after the
    predicted end plus `sb_single_guard_us` (3 ms), then raises the IRQ.
  - Auto-init: whole blocks up to `sb_run_max` (32 KB) plus `sb_slack`
    (2 KB). At the end of a segment it finishes and re-arms from where the
    guest's 8237 shadow stands.
  - Progress comes from time and rate (`sb_estimate`), not from reading the
    IT8888 or the card. It advances the emulated 8237 and raises the guest
    IRQ at each block boundary.
  - `sb_refresh` re-copies the part the card has yet to play, so the guest
    can mix ahead.
  - The SB IRQ is synthesized from time. Reading 2xEh lowers it.
- **Unit tests** in `tests/test_bridge.c`: `test_sb_single` and
  `test_sb_autoinit` ("SB auto-init streaming: segments=6 glitch bytes=1
  card stall=0 us").
- **Not yet built:**
  - Launcher support: `dev_gus_doom.ps1` is GUS-only. A `dev_sb.ps1` or an
    `-Card sb` would be needed.
  - The settle-era fixes from the GUS work: the arm/kick/finish ordering,
    trace commit cost, and the PIO fallback. Those live in the GUS path. The
    SB path calls the same `ddma_arm` and `ddma_finish`, but it has never run
    on hardware.
  - The OPL ports (388h-38Bh) are not mapped.

### Driver (it8888vdma, source in `it8888vdma_win10_predosbox/driver`)
- **DDMA IOCTLs:** ARM (master clear, address, count, command, mode, unmask),
  START, POLL, STATUS, CLEAR, FINISH (posted mask plus master clear, then
  one config read).
- **Mode byte** (`ddma.c BuildMode`): channel, direction, and 40h single
  transfer. No auto-init bit (10h) is ever set.
- **Settle.** `DdmaSettle()` makes one bus-3 config cycle before every DDMA
  window access (`IT8888_DDMA_CFG_SETTLE`, features 00000003). That is the
  fix for the window dying after an ISA I/O cycle.
- **Interrupts.** The ISR claims every interrupt, and the DPC auto-finishes
  an armed channel. Whether any ISA IRQ reaches the host on this board is
  unknown. The GUS work assumed none and polled.

### Tools (it8888ctl)
- There are `pgus-*` commands: protocol, fwstring, write8 and so on, used by
  `pgus_set_gus_mode_safe.ps1`.
- The `ddma-*` commands include `ddma-step-test`.
- There are no SB-specific commands. `picogus_sb_dma_test.ps1` (older) runs
  DSP reset, the F2h IRQ test and playback from PowerShell through
  `it8888ctl in/out` one call at a time.

### PicoGUS SB mode
Facts from the polpo/picogus main branch, not checked against the 4.1.1 tag:
- `common/picogus.h`, SHA-256 0e40ac69...:
  - `SB_MODE = 5`
  - `CMD_BOOTMODE 03h`, `CMD_SBPORT 06h`, `CMD_SBTYPE 31h`, `CMD_SBIRQ 32h`,
    `CMD_SBDMA 33h`, `CMD_SBOPTS 34h`
  - `CMD_SAVE E1h`, `CMD_REBOOT E2h`
  - The control port is 1D0h. Every command starts with the knock CCh.
- `sw/sbdsp/sbdsp.cpp`, SHA-256 ba4d474f...:
  - The DSP counts its own block (`dma_xfer_count_left`). It ignores the
    ISA TC.
  - It raises its IRQ when its own count reaches 0. In auto-init it reloads
    the count and goes on.
  - It requests the next DMA byte whenever its sample ring has room. So DREQ
    is paced by ring space, and the card reads up to a ring's worth ahead
    (`ring_free()` is a uint8_t, so 255 samples or fewer).

## 2. The earlier SB attempt

The repo holds no trace or log of an SB run that locked the PC. What is
there:
- `picogus_sb_dma_test.ps1 -RequestSbMode` sends CMD_BOOTMODE=5 and then
  CMD_REBOOT, and reads the card about 1.5 s later through the IT8888.
  `pgus_set_gus_mode_safe.ps1` was written afterwards. Its notes say not to
  send CMD_REBOOT and to cold-boot instead, with "No reads after this".
- `it8888vdma_crash_dumps` holds three dumps and unclean-shutdown events
  from 2026-05-12.

Guess, in light of what we know now: the lock came from either the card
rebooting live under the bridge (reads of a vanished ISA device), or a DDMA
window access after ISA I/O without a settle. The second was the GUS lock
mechanism, which the driver settle now covers. The person may remember which
step it was.

## 3. How SB playback would work through DDMA

1. **The guest programs its 8237 channel 1** (emulated by DOSBox-X): address,
   count and mode, auto-init or not. It sends the DSP rate (40h or 41h) and
   the length (48h, or inline with 14h/Cxh).
2. **On the last command byte,** the bridge reads the 8237 state, copies the
   guest buffer into the host DMA buffer, and arms DDMA for the segment
   (ARM + START, each settled by the driver). Then it lets the byte through
   to the card.
3. **The card raises DREQ** whenever its ring has room. The IT8888 serves it
   from the host buffer. This needs no CPU involvement and no ISA I/O from
   the bridge.
4. **The bridge estimates progress from time** (rate x elapsed). The card's
   ring prefetch of up to 255 samples (about 23 ms at 11 kHz) means the card
   reads somewhat ahead of the estimate (guess, size not measured).
   - It advances the emulated 8237 count, so games that read the 8237
     position see it move.
   - It raises the guest IRQ at each block boundary.
   - It refreshes the not-yet-played part of the host buffer as the guest
     mixes ahead.
5. **Single-cycle end.** The card stops by its own count. The bridge's armed
   count equals the block length, so the IT8888 TC also coincides. The
   bridge finishes the channel 3 ms after the predicted end, then raises the
   IRQ.
6. **Auto-init.** The card never stops. The bridge arms 32 KB segments plus
   2 KB slack. At a segment end it finishes (mask plus master clear) and
   re-arms. During that gap the card's DREQ waits, giving a small gap in
   sound and no data loss. Because the card ignores the ISA TC, the
   IT8888's count ending is harmless.
7. **Guest DSP I/O during a live transfer.** Games write 2xCh, read 2xAh and
   2xEh, and read mixer 2x4h/2x5h while a transfer runs. The GUS path did the
   same: 41h polls and voice register I/O while DDMA ran, 6,359 transfers
   clean with the settle driver.
   - The rule we found concerns the next DDMA window access after ISA I/O,
     and each IOCTL now settles first. So interleaved DSP I/O should be safe
     (guess, consistent with the GUS evidence).
   - The bridge itself touches the window only at arm and finish: twice per
     single-cycle block, and once per segment boundary in auto-init.
8. **What the driver needs.** Probably nothing new for the first stages:
   - Single transfer mode is fine.
   - Auto-init in the IT8888 is not needed, because the bridge re-arms
     segments.
   - Position readback from the IT8888 during a transfer is not needed,
     because the bridge uses time.
   - Whether the IT8888 DDMA register set honours the 8237 auto-init mode
     bit is unknown. I have not found it stated in the material in this
     repo. Leave it unused.

## 4. PicoGUS steps for SB mode (for the coordinator to review, not sent)

Modelled on `pgus_set_gus_mode_safe.ps1` (no live reboot):
1. Open the bridge windows and map 1D0h to 81D0h (cfg60). Check the
   protocol and the fwstring.
2. `pgus-write8 0x03 0x05` (CMD_BOOTMODE = SB_MODE).
3. Set the SB port to 220h (CMD_SBPORT 06h, 16-bit), IRQ 5 (32h), DMA 1
   (33h), and type (31h; the old script used 3 = SB 2.0).
4. `pgus-write8 0xE1 0xFF` (CMD_SAVE). Do not send CMD_REBOOT.
5. Restore the bridges, then fully power off and on. After boot, check that
   fwstring and mode read back as SB.

On firmware 4.1.1, check before running that the mode numbers and command
codes match that tag, not just main. Going back to GUS is the existing safe
script.

## 5. Staged test plan (ddma-step-test style)

Each stage logs its plan and every step to a file, committed line by line,
before it runs, so a freeze leaves the last step on disk. Stop at the first
failure.

| Stage | What | Pass | Needs |
|---|---|---|---|
| S0 | Card in SB mode (section 4), cold boot, `it8888ctl` init. Read the protocol, fwstring and mode. | Mode reads 5 and the fwstring is sane. | Existing pgus commands; a mode readback may need a `pgus-read8`. |
| S1 | Map 220h to 8220h. DSP reset (2x6 = 1, wait, 0), read 2xEh/2xAh, expect AAh. Then E1h (version). Port I/O only, no DMA. | AAh, and a version that matches the SB type. | New `it8888ctl sb-reset`/`sb-version` in C, polling in-process instead of one process per byte. |
| S2 | F2h (forced IRQ), then read 2xEh to acknowledge. | No hang. Whether the host sees an IRQ is logged but optional. | `sb-irq-test`. |
| S3 | One short single-cycle DMA: 2 KB of tone in a low buffer. Arm ch1 for exactly 2 KB, then 40h (rate), then 14h with length 2047. Wait for the predicted time plus 5 ms with no ISA I/O, then finish. | An audible tone, finish cfg04 not FFFFFFFF, no freeze. | New `sb-ddma-tone` modelled on `gus-ddma-tone-test`. Sound from the card is the TC check, because the card ignores TC and the window must not be read. |
| S4 | As S3, but poll 2xEh every 1 ms during the transfer (DSP I/O on a live DDMA). | As S3. | Flag on `sb-ddma-tone`. This is the stage the GUS lock taught us to fear. |
| S5 | 8-16 consecutive single-cycle blocks, re-armed back to back. | Continuous tone, all finishes clean. | `sb-ddma-stream`. |
| S6 | Auto-init (48h + 1Ch) with segment re-arm as in the bridge, 10 s. | Steady tone, glitches only at segment boundaries. | `sb-ddma-stream -auto`. |
| S7 | DOSBox-X with `[isa8888] card=sb`, ports 220-22F: one single-cycle game, then an auto-init one (a Doom SFX test or a mod player). | Sound and the speed line in the report. | `dev_sb.ps1` (launcher plus report); bridge trace lines for the SB arm/finish. |

**Driver changes:** none expected for S0-S7. The only candidate is a
`pgus-read8`-style IOCTL, if the existing port read is not enough, and that
is a tool change, not a driver change. Any driver change means a reinstall
and reboot by the person.

## 6. Open questions

- **Window layout: answered 2026-12-12.** cfg58 = E4008220, with the
  defaults cfg5C = E3000330 and cfg60 = E2000388 left on, makes the first
  IT8888 config read after one SB port read time out at 45 ms. The GUS-like
  layout (cfg5C = E3008340, cfg60 = E4008220) does not, and step tests 2-7
  then passed on the card. The OPL window (cfg64 = E2008788, `-Opl`) is
  unproven. See SB_STEP_TEST_REVIEW.md section 6.

- Does any ISA IRQ reach the host? Not needed: the bridge synthesizes the SB
  IRQ.
- The PicoGUS ring prefetch size, and how far the card reads ahead of the
  time estimate. This matters for `sb_refresh`: data the card already
  fetched cannot be refreshed.
- `CMD_SBOPTS` (34h): which options to set. `fixTC` maps classic time
  constants to exact rates.

## 7. Driver note for later: a guard read inside the driver (not built)

Rule 6 (SB_STEP_TEST_REVIEW.md section 13) is enforced in user mode: it8888ctl
wraps every IOCTL and the bridge/backend read base+0Ch after a card write before
any config or DDMA call. Every caller has to get this right. A driver option
would make it airtight for all callers:

- a `GuardReadPort` value (0 = off), set by an IOCTL or the registry, and a
  per-device "last card access was a write" flag set by PORT_WRITE and
  PORT_BATCH (writes), cleared by PORT_READ;
- before the settle read that already precedes every config access, and
  before DDMA_ARM / START / FINISH window writes, the driver does one
  READ_PORT_UCHAR(GuardReadPort) when the flag is set, timed with KeQueryPerformanceCounter, and
  refuses the request (STATUS_IO_DEVICE_ERROR) if it took 20 ms or more;
- GET_FEATURES reports it as a new feature bit, so the tools can see it.

It needs a driver rebuild and reinstall, so it waits for the coordinator. The
user-mode guards stay in place either way.

## 8. Session ring (bridge option (a), 2026-12-13)

### 8.1 What is proven (sb-step-test, boots 19:47, 20:25, 21:11)

- **Arm point.** A config cycle (the gate read, then DDMA_ARM's own) right
  after the guest's `40h xx` (time constant, `A6h` in the tests) has never
  failed. Right after `48h FF 07` it failed 3 times out of 7 (16:59 hang;
  19:26 and 20:43 slow gate reads, even with a guard read and 10 ms).
- **Order that passed (21:16, stage 7 reordered):** guard read of 2xCh,
  10 ms off the bus, timed raw config read (the gate), DDMA_ARM, settle read,
  8237 mode write 839Bh = 59h (auto-init), DDMA_START; then `48h FF 07` and
  `1Ch` with the channel live. 10 s clean, then 30 s clean with irqtime.
- **Card clock (irqtime, 21:16):** 162 block IRQs read from mixer 82h bit 0,
  block period 184.4938 ms against 184.3218 ms expected: the card runs
  -932 ppm against the host clock; largest single-period error 0.719 ms; no
  missing period (the ring never starved the card).
- **Ring stop:** DAh, read mixer 82h about every 1 ms until bit 0 (the card's
  last block end, 47.7 ms after DAh), then the finish with nothing between:
  the last card access was a read; no guard read before the finish (rule 2
  before rule 6: the 19:51 freeze had a guard read there); the backend gate
  (one timed raw config read) and FINISH. Then read 2xEh.
- **Finish gate:** a slow (40-46 ms) or refused raw config read means a
  wedged IT8888: no FINISH (the driver's FINISH chain on a wedge is what froze
  the PC). About 50 clean finishes had a throw-away read of 88881283 first.
- **Card facts (PicoGUS v4.1.1):** 48h only stores the block size; DREQ only
  after 1Ch/14h; a 2xCh read has no side effect; a 2xEh read acknowledges the
  8-bit IRQ; E1h needs its reply read (4 of 4 wedged without, 22 of 22 clean
  with).

### 8.2 What the bridge does now (`core/isa8888_bridge.c`, `ses_*`)

- The channel is armed ONCE per session, right after the guest's first `40h
  xx` has reached the card: guard read of 2xCh + 10 ms, the backend gate,
  DDMA_ARM, settle, 839Bh auto-init, DDMA_START (the backend's
  `ddma_arm_ring`, the same path stage 7 used) over a fixed 32 KB host buffer
  of silence (`sb ring len`, default 32768). It stays armed until DOSBox-X
  lets go of the card. The backend no longer counts the 839Bh write (an
  IT8888 DDMA register, 8380h-83FFh) as a card write, so DDMA_START follows
  it with no guard read, as at 21:16 (839Bh, then START 4.5 ms later).
- From then until the exit there is no DDMA call: no config cycle, no DDMA
  window access. `ddma_arm` and `ddma_finish` refuse anything else mid-session
  and count it (`sb_ring_ddma_late`, printed at exit, must be 0). The guest's
  48h, 1Ch, 14h, D0h, D4h, DAh and DSP resets pass to the card with the
  channel live.
- **(i) Position.** No 8237 count reads. The bridge keeps C, the bytes the
  card has taken from the ring since the arm: C runs at the DSP rate while the
  card plays and stops when it stops. Near each expected block end it reads
  mixer 82h (index write, data read, the guest's mixer index written back);
  bit 0 set = the card's block IRQ: C is set to that exact block boundary and
  the guest's IRQ is raised. So the -932 ppm never adds up. With no card IRQ
  5 ms + 0.2 % after the expected end (the guest read 2xEh first, or the mixer
  answers FFh), the IRQ comes from time and C runs on (`sb irq from card =
  false` makes that the only way).
- **(ii) Ring length.** Independent of the guest's block size (the 40h comes
  before any 48h). Every write goes to C % 32768 and is split at the wrap.
  The card's DSP counts its own bytes for its block IRQ; the 8237's terminal
  count at the ring wrap is not a block end for it (guess from sbdsp.cpp: the
  PicoGUS does not watch T/C). UNPROVEN: stage 7 used a ring of exactly 8
  blocks, so a wrap in the middle of a card block has not been heard yet.
- **(iii) Single cycle and auto-init.** 14h (and 74h-77h, 16h/17h, C0h-CBh):
  the card takes exactly n bytes, so the guest's n bytes go into the ring at
  C .. C+n-1 before the command's last byte reaches the card, and after the
  block C is exactly s0+n. 1Ch (90h, 7Dh, 7Fh, 1Fh, C4h-CEh): the guest's
  buffer is read through its 8237 state and written half a ring ahead of C,
  re-read every 4 ms, so a refill the game makes after an IRQ reaches the ring
  before the card gets there. Doom/DMX on an SB 2.0 most likely uses 1Ch
  (guess); both are covered by tests.
- **(iv)** A new 40h mid-session only changes the rate C runs at. No re-arm.
- **(v) Late arm.** A game that starts playback without a 40h first gets the
  arm at its start command, before the command's last byte (the old arm
  point, behind the same guard read and gate). Logged as "LATE arm" and
  counted (`sb_late_arms`). After 48h FF 07 this is the order that failed 3 of
  7 in the step tests.
- **(vi) DSP reset mid-play.** A reset does not withdraw a raised DREQ; with
  the channel permanently live, that request is simply served (an advantage
  over segments, which had to wait 2 ms and then finish). The transfer ends,
  the ring stays armed, C moves on by that one byte, and silence is written
  around C so the next transfer does not start on old bytes. D0h is treated
  the same way: one more byte served, the card's block count does not include
  it (PicoGUS reading, not measured).
- **(vii) Exit.** Playing auto-init: DAh, mixer 82h about every 1 ms for the
  block-end IRQ (at most one block + 50 ms), then the finish. Single cycle
  still playing, or no IRQ: DSP reset with the channel live, 2 ms, read 2xCh,
  finish. Idle or paused: read 2xCh, finish. Every time the last card access
  before the finish is a read, and there is no guard read or wait in front of
  the finish; the backend gate decides whether FINISH runs. Then read 2xEh.
- **(viii) Silence costs nothing.** The ring is live; an idle card asks for
  nothing and the bridge only keeps silence ahead of C.
- The guest's 8237 mask: masked = silence goes into the ring (the card keeps
  playing, unlike a real 8237, where it would wait); unmask = the guest's data
  again from its 8237 state.
- Segments mode (`sb ring = false`) is unchanged, behind the same guard read
  and gates.

### 8.3 Unit tests (`tests/test_bridge.c`)

The sim card runs at -932 ppm and shows its block IRQ in mixer 82h. New:
`test_sb_ring` (auto-init game loop for 8 s across five ring wraps, exact
stream, IRQs from the card, period follows the card clock, mixer index put
back, D0h/D4h, 40h change, mask/unmask, DAh then idle then a restart, exit
by DAh), `test_sb_ring_single` (14 single-cycle blocks across the wrap, exact
stream, IRQ timing, TC shown only with the IRQ, exit mid-block by a reset),
`test_sb_ring_events` (reset mid-play then a new stream, exit while paused
after a guest write, late arm, mixer answering FFh). Every session test ends
with the invariant: after the first DSP write the only DDMA calls are the
session arm (right after a complete 40h xx, or the late arm) and the exit
finish, and the finish follows a card read. The police is shown to catch the
segments path. All existing tests still pass.

### 8.4 Not proven / to watch on hardware

- The whole bridge path (DOSBox-X + session ring) has not run on the card.
- A ring wrap in the middle of a card block (8.2 ii).
- Mixer 82h reads interleaved with a game's own DSP traffic (stage 7 read it
  only with no other traffic). The guest's mixer index is restored; an SB 2.0
  has no mixer, so Doom should never touch it.
- The extra byte after D0h or a reset (PicoGUS reading). At worst the stream
  is one byte off until the next card IRQ re-anchors it.
- The guest masking its channel lets the card run on silence instead of
  waiting; the game's IRQs then come earlier by the masked time (rare).
- A late arm (no 40h) is at the arm point that failed 3 of 7.

## 9. OPL (AdLib) music on the card (SB mode, 2026-12-13)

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

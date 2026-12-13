# Sound Blaster over DDMA: inventory, design and staged test plan

Status 2026-12-12: this is a plan only. Nothing has been run and no code has
changed for it. Statements marked "guess" are not verified.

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


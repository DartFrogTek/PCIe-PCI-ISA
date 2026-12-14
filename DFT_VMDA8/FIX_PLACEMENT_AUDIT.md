# Fix placement audit, and what to support next (2026-12-14)

The person asked two things:

- **Which other cards does the PicoGUS support?**
- **Is each fix in the right place?** In their words: "if a fix can be applied over the entire driver but is only applied in dosbox, does that make sense and should that exist in the driver instead, or vice versa. real dos is a first class citizen. we must be able to do anything in the driver/dosbox as we do in dos."

This is a reading-only audit. No code was changed and nothing was run.

**Sources**

- The kernel driver (`it8888vdma_win10_predosbox\driver\*.c`).
- The DOS tool (`it8888vdma_dos\*`).
- The bridge core, win32 backend and DOSBox-X glue (`it8888vdma_dosbox_bridge\core`, `dosbox-x\isa8888.cpp`).
- it8888ctl and the PowerShell scripts.
- SB_STEP_TEST_REVIEW.md (REV), SB_DDMA_PLAN.md (PLAN), DDMA_LOCK_INVESTIGATION.md (LOCK).
- PicoGUS v4.1.1 source: CMakeLists.txt, picogus.cpp/.h, pgusinit.c, flash_settings.c, bootloader.c, sbdsp.cpp, mpu401, mke and isa.
- The v4.2.0 tree, used only to note what changed after v4.1.1.

File:line references are as read on 2026-12-14. A few key ones were checked by hand (the vdma8237 decode bug, the DPC auto-finish, the MASK_FIX default, the port allow-list). Guesses are labelled.

---

## Part A: what the PicoGUS can be

### Limits that apply to every mode (v4.1.1 source)

- **10-bit address decode** (A0-A9, `isa\isa_io.pio`). Every port aliases every 400h, which is why our 8220h window reaches 220h. Data is 8-bit only, and the card holds IOCHRDY on slow cycles.
- **One IRQ output.** The ISA IRQ number is a jumper. Our rev 00 IT8888 board has SERIRQ/INTx unconnected, so the bridge polls and synthesizes every IRQ.
- **One DRQ/DACK pair**, 8-bit, host to card only:
  - no recording DMA;
  - no 16-bit DMA;
  - no ISA memory window (there are no MEMR/MEMW pins).

### Modes

Build names are from v4.1.1 CMakeLists.txt.

| Mode (boot #) | Ports | IRQ / DMA | What our path needs | Status |
|---|---|---|---|---|
| GUS (1) | 240h; base+0..F and base+100h..10Fh | IRQ: voice, timer, DMA TC. DMA: host to card only | done (port window + DDMA + polled IRQ) | works (DOOM, Duke3D, ROTT) |
| SB (5): DSP type 1 (1.05), 2 (Pro 3.00), 3 (2.01), 4/5 (Pro 2 3.01), 6 (SB16 4.05, the firmware default) | 220h-22Fh; OPL3 at base+0..3 / +8,9; AdLib alias 388h | IRQ 5 / DMA 1 (jumpers). SB16 16-bit audio goes over the same 8-bit channel (pgusinit requires H = D). Recording is faked (timer IRQs, no data) | done for type 3 (SB 2.0). Pro and SB16 need only DSP-command and mixer work in the bridge: no new DMA channel | SB 2.0 works |
| AdLib (2) | 388h (+2 for OPL3) | none | port window only | covered by the SB build's OPL |
| MPU-401 (3) | 330h/331h | IRQ only in the MPU-only build; UART + intelligent mode | port window. IRQ synthesis for intelligent mode. MIDI out goes to the card's TRS jack, so a MIDI synth is needed | not tried |
| PSG (4): Tandy 3-voice + CMS/Game Blaster | Tandy 2C0h; CMS 220h-22Fh | none | port window only, write-mostly | easiest new mode |
| USB (6): serial mouse + CD-ROM | COM ports, CD 250h | mouse IRQ not confirmed | the mouse needs an IRQ; the CD is programmed I/O | low value |
| NE2000 (7) | 300h-31Fh | IRQ; DMA not confirmed | Pico W board only; not in the multi-firmware image | out of scope |
| CD-ROM (MKE/Panasonic) | 250h | programmed I/O; no IRQ/DMA found | port window only | low value |
| WSS/AD1848 | 530h alias; IRQ 7 / DMA 1 hard-coded | build option only; source not on disk | unconfirmed | n/a |
| Joystick 201h | from a USB gamepad | none | **timing-sensitive** (one-shots of 88-806 us read by polling). The PCIe round trip (about 6-10 us a port read) limits resolution: a guess at a usable but coarse joystick | not tried |

### Changing mode

- **Mechanism:** plain port I/O on the control ports 1D0h-1D2h. No DOS or BIOS is needed.
  1. Write CCh to 1D0h to unlock, then write a register number to 1D0h, then the value through 1D1h/1D2h (writing 1D2h commits it).
  2. Register 03h sets the boot mode, E1h saves to flash (the card is deaf for about 100 ms), E2h reboots.
- **We already use this:** `pgus_set_sb_mode_safe.ps1` maps 1D0h at 81D0h through cfg60.
- **Within the SB mode:** the DSP type is register 31h. No reflash is needed for SB Pro or SB16 behaviour.
- **Which image is on the card:** not confirmed from source. A single-mode image forces its mode at boot; a multi-firmware image holds 6 slots and the switch selects one.

### Recommendation: next card

1. **SB Pro and SB16 on the same card** (DSP type 4/5 and 6 through 31h). This needs no new DMA channel or IRQ, because the PicoGUS sends 16-bit audio over DMA 1. It covers far more games (stereo, SB16 auto-init Bxh/Cxh commands). Bridge work:
   - Bxh/Cxh in `sb_exec`, which today refuses Bxh;
   - DSP 3.x stereo (mixer 0Eh bit 1);
   - mixer 30h-3Fh pass-through;
   - the DSP version reply.

   The ring, rule 6 and read-after-write rules stay as they are.
2. **PSG (Tandy/CMS):** the cheapest proof that the path is general (port window only), but it needs a mode switch.
3. **MPU-401:** only if a MIDI module is on hand.

Joystick, CD-ROM, mouse and NE2000 come later.

---

## Part B: where each rule lives, and where it should

### Layers today

| Layer | What it is | Who uses it |
|---|---|---|
| Kernel driver it8888vdma | config access, port I/O (allow-list), DDMA arm/start/finish, a shadow 8237, an IRQ event | every Windows client |
| win32 backend | driver calls, a copy of the rule 6 guard, arm/finish gate | the bridge (DOSBox-X) |
| Bridge core `isa8888_bridge.c` | SB session ring, card protocol rules, GUS rules, IRQ synthesis, position clock | DOSBox-X only, today |
| DOSBox-X glue `isa8888.cpp` | config, window checks, guest IRQ/8237 hookup, exit hook | DOSBox-X |
| it8888ctl | test stages with their own copies of rule 6, the arm/finish gate, mixer handling, SLOW, the marker | tests |
| PowerShell scripts | ASPM off, one setup per boot, Fast Startup refusal, the card-dirty marker after a run, pass checks | the person's runs |
| DOS tool it8dos | one-shot commands: info, init, cfg dump, in/out, DDMA probe/arm | real DOS |

### The rules

Scope is **Chip** (any client of the IT8888 needs it), **Card** (SB/PicoGUS protocol) or **Emu** (only because DOSBox-X emulates a PC).

| # | Rule | Implemented in | Scope | Where it should be |
|---|---|---|---|---|
| 1 | Throw-away config read before config access (the lost first config cycle) | driver `It8888CfgSettle` (it8888_pci.c:66-84), plus copies in it8888ctl and the ring arm. **Not in it8dos.** | Chip | **driver (OK)**, plus a shared chip module for DOS (missing) |
| 2 | Config read before any DDMA-window burst | driver `DdmaSettle` (ddma.c:75). **Not in it8dos.** | Chip | **driver (OK)**, plus DOS (missing) |
| 3 | Never read a live DDMA window | driver returns DEVICE_BUSY for R8/PROBE/POLL while armed. **it8dos `ddmastart` reads +8 of a live channel**: the documented freeze | Chip | driver (OK); **fix in DOS** |
| 4 | Finish after terminal count: mask, then master clear, posted writes only | driver `It8888DdmaFinishRaw`. MASK_FIX defaults to 0, so the "mask" write is 04h, which per the datasheet unmasks until the clear | Chip | driver; **turn MASK_FIX on** (driver rebuild) once tested |
| 5 | Never write all-ones back to cfg04; FINISH reading FFFFFFFF means dead | driver (it8888_pci.c:93) + bridge (BR :600) | Chip | driver (OK) |
| 6 | Only channels 1 and 3 have a DREQ source; never unmask 0, 2 or 6 | bridge :3256 + backend :322/:357 + it8888ctl. **The driver accepts any channel 0-7** | Chip/board | **driver**: a channel allow-list, set by INIT or the INF |
| 7 | Rule 6: after a card write, read base+Ch, then 10 ms off the bus, before any config/DDMA call | three user-mode copies: bridge `r6_guard`, backend `dev_ioctl`, it8888ctl `rule6_dioc`. PLAN §7 proposes a driver version (not built) | Card-triggered, but it protects the **chip** (a config cycle after an SB write wedged the bus) | **driver**: the driver sees every port write and every config/DDMA call, so it is the only place that covers every client |
| 8 | Arm/finish gate: a timed config read before ARM/FINISH; 20 ms or more means refuse every later call | backend + it8888ctl | Chip | **driver**: a slow config read latches a "wedged" state that refuses DDMA calls until reset |
| 9 | No guard read between terminal count and FINISH | bridge, backend, it8888ctl | Chip | driver (with 7) |
| 10 | A read after every card write while DDMA is live (no back-to-back writes) | bridge `raw_write` + it8888ctl patterns; the mechanism is unproven | Card or chip: unclear | **bridge now**; consider a driver option (PORT_BATCH could insert the read) once the cause is known |
| 11 | SLOW access (20 ms or more): go dead, touch nothing more | bridge `io_time` (SB only) + it8888ctl | Chip (a wedge sign) | **driver** should measure and latch it (item 8). The bridge keeps its reaction (silence, stop) |
| 12 | Card-dirty marker file and refusal to run | it8888ctl + dev_sb.ps1 (from the log); the bridge never writes it | Card (DREQ survives a PC reset) | user mode is right for the file, but the **driver** should keep a "channel was armed and not finished" state that survives handle close (item 13) and report it |
| 13 | Cleanup when the client goes away (finish the channel, card stop) | **nowhere** in kernel; the DOSBox-X atexit hook only; a crash or kill relies on the script marker | Chip | **driver**: an EvtFileCleanup that finishes an armed channel (the README already lists this) |
| 14 | One opener at a time | **nowhere**. Any number of processes share one buffer and one DDMA state | Chip | **driver**: exclusive open, or a per-handle owner of the DDMA channel |
| 15 | Session ring: arm once after the first 40h; one arm, one finish; no config/DDMA during play | bridge (`ses_*`) | Card (when it's safe to arm) + Emu (the ring stands in for the 8237) | bridge (OK). Needed in any client that plays SB DMA, so the bridge core must stay portable (DOS TSR, below) |
| 16 | Mixer index written once; polls read-only; guest index restored | bridge + it8888ctl | Card | bridge (OK) |
| 17 | Last card access before FINISH is a read; stop the card on its live channel | bridge `ses_exit` + it8888ctl | Card | bridge (OK); the driver cleanup (13) can't know the card protocol, so it should only finish |
| 18 | OPL pattern (deferred select, skip repeats, reads between) and local OPL status | bridge | Card + Emu | bridge (OK) |
| 19 | IRQ from mixer 82h and block-end estimate (no IRQ line) | bridge | Card + board | bridge (OK) |
| 20 | Position clock at DSP reset / D0h, stall handling | bridge | Emu | bridge (OK) |
| 21 | OPL key-off and GUS silence at exit | bridge destroy | Emu/Card | bridge (OK) |
| 22 | Window layout (cfg58/5C/60) and no guest port on 8380-83FF | glue + bridge, set by scripts through CFG_WRITE | Chip | the **driver** should own the window layout (programmed at init from the INF or registry) and refuse port I/O on 8380-83FF. The driver never touches cfg58/5C/60 today |
| 23 | ASPM off on the root port | it8888ctl `aspm`, run by the scripts | Platform (speed) | the driver at start, or keep it in a setup tool (it's the root port, not our device) |
| 24 | One bridge setup per boot; Fast Startup refused; alive gate | scripts + it8888ctl `alive` | Chip/platform | the driver's own init should be once-only; the alive gate stays in the setup tool |
| 25 | GUS rules: TC-poll limit, register write gap, PIO fallback | bridge | Card | bridge (OK) |

### Safety rules for the bridge chip that only user mode enforces

Any other client could break these today: a second program, a future companion/tray app, another emulator, or it8dos. Each one has wedged or frozen the PC before.

- **Rule 6** (7) and the **arm/finish gate** (8, 9).
- **SLOW latch** (11).
- **Channel allow-list** (6).
- **No cleanup on close** (13).
- **No single opener** (14).
- **Raw any-device config access:** PCI_CFGRW / BRIDGE_IOWIN work on any bus/device/function with raw CF8/CFC and no lock against the OS. That's a diagnostic tool; it should be restricted to a debug build or an admin-only path.

### Driver bugs found on the way (labelled; none fixed)

- **Shadow 8237, 16-bit controller:** registers are decoded with `rel % 8` (vdma8237.c:157, 169), so address/count writes for channel 5 (C4h/C6h) and channel 7 (CCh/CEh) are dropped. It should be `% 4`. Checked by hand.
- **The interrupt DPC finishes any armed channel on any interrupt** (device.c:154-164). Today no ISA IRQ reaches the driver (the board's IRQ pins are unconnected), so it never fires. If IRQs are ever wired, it would tear down an auto-init ring on the first block IRQ. It needs to be conditional: single-cycle only, or a per-arm flag.
- **WAIT_IRQ blocks inside the sequential queue,** so every other IOCTL waits behind it (TimeoutMs = 0 means forever).
- **Unimplemented flags:** SOFT_REQUEST / POLL_AFTER / NO_READBACK_ARM are accepted but do nothing.
- **DMA_WRITE** demands the full 65544-byte struct.
- **16-bit DDMA:** the count is in bytes with no word conversion for channels 5-7. Untested.
- ~~INF match for IT8893~~: **withdrawn (2026-12-14).** The IT8893 is the PCIe-to-PCI bridge in front of the IT8888 (see restore8893.ps1), not an ISA bridge. Binding this driver to it would be wrong.

---

## Part C: real DOS parity

**Today, a DOS game cannot use the card through this board at all.** The reasons, from reading the code:

- **Ports:** a game writes 220h. That reaches the card only if the platform routes legacy ISA ports down to the IT8888 and its positive-decode windows cover them.
  - it8dos programs the 8000h-8FFFh window only.
  - Whether 2xxh is forwarded upstream on this PC is unverified.
- **DMA:** a game programs the chipset's own 8237 (00h-0Fh, 8xh, C0h-DFh). Nothing redirects that to the IT8888's DDMA windows; the board has PC/PCI DMA off (cfg48).
- **IRQs:** the board's IRQ pins are unconnected, so no IRQ ever reaches the PIC.

So what the bridge does in DOSBox-X is exactly what real DOS would need. **Parity therefore means a DOS resident driver with the same logic:**

1. **A shared chip layer** (rules 1-6, 8, 9, 11, 22): one portable C module used by both the Windows driver and the DOS side. it8dos today has none of the safety rules: no settle reads, a live-window read, no finish, no allow-list. **That makes it the most dangerous tool in the repo.** Fix it first, even before a TSR.
2. **The bridge core as a portable library.** `isa8888_bridge.c` is already plain C with a backend interface (win32 and sim). A DOS backend would do direct port I/O plus DDMA through the windows. The core needs no Windows calls; the glue does (guess, not checked line by line).
3. **A DOS TSR "front end" in place of the DOSBox-X glue.** It would:
   - trap 220h-22Fh, 388h-38Bh and the 8237 ports (V86 I/O trapping through JEMM/QEMM-style port traps, the method the DOS SB emulators SBEMU and VSBHDA use);
   - feed the bridge core;
   - raise the game's IRQ from the core's synthesized IRQ.

   This is a large piece of work, but it's the only route to DOS parity on this board revision. Labelled as a guess: a later board with SERIRQ wired and the IT8888's PC/PCI DMA could let DOS reach the card natively for ports and IRQs. DMA would still need the DDMA translation.

**What our Windows path can't do that a DOS program on a real ISA PC can** (all from source):

| Missing | Why | Fix |
|---|---|---|
| 16-bit DMA (channels 5-7) | the bridge refuses it; the driver has the decode bug and byte counts | not needed for PicoGUS (16-bit audio goes over DMA 1); needed for other cards. Driver fixes first |
| DMA channels other than 1 and 3 | the board wires DREQ only on those | board (hardware) |
| Recording (ISA to host) | the PicoGUS has no input DMA, and the bridge has none | not needed for PicoGUS |
| A real IRQ line | board rev 00: SERIRQ/INTx unconnected | board; until then, polling (works) |
| More than one card at once (e.g. GUS + SB) | one DDMA state and one buffer per device; the bridge is one card | driver: per-channel state; bridge: one instance per card |
| A guest reprogramming the 8237 mid-play without masking | the ring reads the guest map only at start/unmask | bridge: watch 8237 writes during a session (an Emu fix) |
| A guest masking its channel | the card plays the silence the bridge feeds instead of stalling, so IRQs come early | inherent to the ring (PLAN §8.4) |
| Exact port timing (joystick) | about 6-10 us a round trip, plus guard waits | inherent; a coarse joystick at best (guess) |
| High-speed DSP (90h/91h) | passed through, not card-tested | a tool stage |
| ISA memory windows | none in driver or bridge | not needed by any PicoGUS mode |

---

## Prioritised list

**Move into the driver first** (the person builds and installs; we only edit source):

1. **Cleanup on handle close:** finish an armed channel (EvtFileCleanup).
2. **Single opener,** or a per-handle owner of the DDMA channel.
3. **Channel allow-list:** DREQ-wired channels only (1 and 3 on this board).
4. **Rule 6 guard + 10 ms, and the timed arm/finish gate with a latched "wedged" state** (PLAN §7). This must keep the "no guard read before FINISH" order.
5. **SLOW latch** reported through GET_INFO/STATUS, so every client sees one shared state.
6. **Bug fixes:**
   - the vdma8237 `% 4` decode;
   - the DPC auto-finish made conditional;
   - WAIT_IRQ out of the sequential queue;
   - MASK_FIX on once a tool stage passes;
   - the INF entry for IT8893.
7. **Raw config access (PCI_CFGRW/BRIDGE_IOWIN):** debug or admin only.
8. Later: window layout (cfg58/5C/60) and the 8380-83FF refusal in the driver.

The bridge keeps its copies of 4 and 5 as belt and braces until the driver versions are proven.

**Keep in the bridge core** (card protocol, needed by every SB/GUS client, portable): the session ring, read-after-write, mixer index, exit order, OPL pattern, 82h IRQ, position clock, GUS rules.

**Keep in DOSBox-X glue only:** config parsing, the guest IRQ/8237 hookup, the atexit hook.

**For DOS parity:**

1. Give it8dos the chip safety rules (or replace its hardware code with the shared chip module).
2. Make the bridge core build with Open Watcom and a DOS backend.
3. A DOS TSR front end with I/O trapping, as a roadmap item.

**Next card:** SB Pro / SB16 behaviour on the current SB firmware (DSP type through register 31h). After that: PSG, then MPU-401.

**Not confirmed from source:**

- which PicoGUS image is flashed;
- the mouse IRQ;
- WSS internals;
- whether NE2000 uses DMA;
- whether this PC forwards legacy 2xxh ports to the IT8888 under DOS;
- whether the IT8888 counts words on channels 5-7.

---

## Part D: driver changes made (2026-12-14, source only)

The first three items of the priority list, plus the bugs. Nothing is built, installed or loaded by me.

- Each change is behind its own switch in `driver\it8888.h` (`IT8888_SAFE_*`, all 1 by default). Setting a switch to 0 gives the old code back, and each reports its own GET_FEATURES bit.
- I compile-checked the whole driver into my scratchpad with the WDK (KMDF 1.9 headers, /W4), with every switch on and again with every switch off. Both compile; the only warnings are the old ones in queue.c and it8888_pci.c and the WDK's own C4324. No link, no signing; nothing in `driver\x64` was touched.
- Before-copies of every driver file: `C:\Users\Neptune\AppData\Local\Temp\claude\s\789617826309\scratchpad\driver_before\`.

### How port I/O reaches the card, and what that means for rule 6

Every port access by the bridge and by it8888ctl is an IOCTL (PORT_READ, PORT_WRITE, PORT_BATCH). User mode on Windows can't do direct port I/O. So the driver sees every card write and every config or DDMA call, in order. Rule 6 (guard read + 10 ms after a card write, before any config/DDMA call) can therefore be enforced completely in the driver. That is item 4 of the priority list, **not in this change**.

### The changes

| Switch / feature bit | Files | What it does | Effect on today's sequences |
|---|---|---|---|
| `IT8888_SAFE_SINGLE_OWNER` / 0x10 | device.c, queue.c, it8888.h | The first handle that makes a hardware IOCTL owns them until it closes. Other handles get `STATUS_SHARING_VIOLATION` (error 32) for hardware IOCTLs; the check runs before any hardware access. Hardware-free IOCTLs (GET_FEATURES, the new GET_STATE, IRQ_STATUS, TRACE_GET, DMA_INFO, 8237_SNAPSHOT, WAIT_IRQ) work on any handle, so a status-only tray app can watch during play | none. The bridge opens one handle. it8888ctl opens one handle a process. Every script runs the tool and DOSBox-X one after another (dev_sb.ps1 and dev_gus_doom.ps1 wait for DOSBox-X to exit; dev_sb_setup.ps1 runs alive / aspm / init in sequence) |
| `IT8888_SAFE_CLOSE` / 0x20 | device.c (EvtFileCleanup), queue.c | When the handle that armed a live channel closes (exit without finish, kill, crash), the driver **does no hardware access**. It records the event (GET_STATE: ABANDONED, channel, flags, process id), keeps the DMA buffer, and refuses new arms until DDMA_FINISH / DDMA_CLEAR / PANIC_RESET or a driver restart | none on the proven paths: they all finish before exit. After a crash, the next ARM is refused instead of re-arming under a card that may still hold DREQ |
| `IT8888_SAFE_CHANNEL_ALLOW` / 0x40 | ddma.c | ARM with UNMASK, and START, only on channels in `IT8888_DDMA_CHANNEL_ALLOW` (0x0A: channels 1 and 3). Refused before any hardware access with `STATUS_ACCESS_DENIED`. Arming masked (register writes only) and dry runs stay allowed | none: the bridge and the proven tool stages use channel 1 (GUS also 3) |
| `IT8888_SAFE_VDMA16_FIX` / 0x80 | vdma8237.c | Shadow 8237: channel 5/7 address and count writes, and the D0h-DEh control ports, are now decoded. The old code dropped the first, and returned INVALID_PARAMETER for every D0h-DFh write | none: no proven path uses the 16-bit shadow |
| `IT8888_SAFE_DPC_ONESHOT` / 0x100 | device.c | The interrupt DPC's auto-finish skips AUTOINIT arms | none: no ISA IRQ reaches the driver on this board |
| `IT8888_SAFE_WAITIRQ_PARALLEL` / 0x200 | device.c, queue.c | WAIT_IRQ is forwarded to its own parallel queue, so it no longer blocks every other IOCTL | none: no proven path waits on IRQs |
| `IT8888_SAFE_NO_FREE_ARMED` / 0x400 | queue.c | DMA_FREE and DMA_ALLOC refused (`STATUS_DEVICE_BUSY`) while a live arm or an abandoned one exists. Before this, the card could DMA from freed memory | none: the bridge frees and allocates only before its first arm; the tools finish before freeing |
| IOCTL_IT8888_GET_STATE (0x891) | public.h, device.c, queue.c | Cached state with no hardware access: owner and its pid, armed, abandoned, allow mask, refusal counters | new; older drivers fail it |

**Left as they were, on purpose:**

- **`IT8888_DDMA_MASK_FIX` stays 0.** Turning it on changes the proven finish write (04h to 01h). It needs its own tool test first.
- **No finish on close.** The audit's first idea was to finish on close; the reason against it is in it8888.h (`IT8888_SAFE_CLOSE`). The proven exits stop the card on its live channel first; the PicoGUS keeps DREQ after D0h or a reset, and "never mask under a live DREQ" is a wedge rule. Only the card protocol (the bridge) knows how to stop the card. A config cycle (the finish's settle read) right after a card write, with no guard, is also a known wedge.

  The driver therefore records the event and leaves recovery to a power-off, which is what the card-dirty marker already asks for. A later change could add the rule 6 guard in the driver and then a finish for single-cycle arms that reached terminal count. Not now.
- **The fake** reports the new bits (0x7F0) and nothing else changed.

### Build and install (the person)

`install_rebuild_it8888vdma_signed.ps1`, as for every driver build. Afterwards, `it8888ctl` stage logs print "driver features 000007FB" (the old 0000000B plus 0x7F0).

**Reverting:**

- One change: set its `IT8888_SAFE_*` to 0 in it8888.h and rebuild.
- All of it: copy back the before-copies above, or `git checkout -- DFT_VMDA8/it8888vdma_win10_predosbox/driver`.

### Test plan (after installing, on a fresh power-on boot with the usual setup)

**Found after the install (2026-12-14):**

- **A full power-off and boot is required before any card access.** The tools already enforce it: sb-step-test's preflight, dev_sb_setup.ps1 and dev_sb.ps1 all refuse while the driver install date is later than this boot.
  - History: on 2026-12-12 the first DDMA arm after a reinstall without a power cycle hung the PC (WHEA blue screen). A fresh boot also hung later that day, so this is not proven to be the cause, but it is the documented rule.
- **This install also brings the first card use of the driver's auto-init flag (feature 08).** That change was committed on 2026-12-12 (20:28) but never installed: the old driver reported 00000003. With 08 present:
  - The bridge's SB ring (`w_ddma_arm_ring`) and `sb-step-test 7 mode=autoinit|scloop` (via=auto) switch from the proven "arm, settle read, mode write 59h, start" to "arm with mode 59h, start".
  - That is one config read and one window write fewer, but it has never run on the card.
  - Only `mode=autoinit` takes `via=port`, which forces the old path; `mode=scloop` and the bridge have no override.
  - So the order below runs the old path first, then the new path alone, before scloop and a game.

**Regression, the proven paths unchanged:**

0. Full shutdown (`shutdown /s /t 0`), power off at the wall for 30 s, boot, then `dev_sb_setup.ps1` (elevated) and `dma-alloc-low 65536`.
1. `it8888ctl` sb-step-test **2** (DSP reset and version, no DMA). Shows the owner claim doesn't get in the way of a normal tool run.
2. sb-step-test **4** (a DMA transfer and its finish).
3. sb-step-test **7 mode=autoinit via=port** (the proven old auto-init path), then **7 mode=autoinit via=driver** (the first card use of feature 08, alone), then **7 mode=scloop step=1** (now uses the driver path).
4. One game on SB: `run_test.ps1 -Program doom` (bridge: one handle, ring, exit).
5. One GUS run (`dev_gus_doom.ps1`): DMA buffer allocation, repeated arm/finish, and the backend watchdog finishes, all on one handle.

**New rules (low risk):**

6. **`tools\it8888ctl\driver_safety_check.ps1 state`:** GET_FEATURES and GET_STATE only, no hardware access. It should show every new bit ON, "owned=False", "abandoned=False" and mask 0A.
7. **Second opener refused, card idle:** run `driver_safety_check.ps1 hold -Seconds 60` (one GET_INFO, config reads only, the same as `it8888ctl info`), then in a second window `it8888ctl info`. Expected: error 32 and no access.
   - Then `driver_safety_check.ps1 state` in the second window should work and show the owner's pid, because GET_STATE is hardware-free.
   - After the hold ends, `it8888ctl info` works again.
   - Risk: none if the refusal works. If the build were wrong, `info` would just do config reads with the card idle, which is today's normal `info`.
   - **Don't** do this test while DOSBox-X plays: then a failed refusal would be a config access during play, the documented wedge.
8. **Close record (optional; I'd skip it until 1-7 pass):** `dma-alloc-low 65536`, then `ddma-arm 1 2 0 16 0x200` (channel 1, masked, NO_CFG_INIT so no second init this boot, no card command), then the tool exits without finish.
   - `driver_safety_check.ps1 state` should show abandoned=True on channel 1, and `it8888ctl dma-free` should be refused (busy).
   - Then `it8888ctl ddma-clear` (settle read + master clear) clears it.
   - **Risk:** small but real, because masked arm + exit + clear isn't a sequence any stage has run. The channel stays masked and the card is never asked for DMA, so there is no DREQ.
   - Don't run it with a card session on the channel.

**Not tested by this plan:** the 8237 16-bit decode (no client uses it), the DPC one-shot and WAIT_IRQ queue (no IRQs on this board), and finish-on-close (not built).

### Results on the card (2026-12-13 evening, boot 22:18:48, after a full power-off)

The driver was built, signed and installed at 22:12:56; features 000007FB.

| Step | Result |
|---|---|
| `driver_safety_check.ps1 state` | every new feature ON, owned=False, mask 0A |
| `dev_sb_setup.ps1` (22:22) | alive 0.024 ms, init, bridge-iowin x2, cfg5C/60, marker, ASPM off: clean |
| sb-step-test 2 | AAh, DSP 2.01, health OK |
| sb-step-test 4 (after dma-alloc-low 65536 at 0xFF0000) | one 2048-byte transfer, finish retries=0, block-end IRQ, health OK |
| sb-step-test 7 mode=autoinit via=port | proven path: 10 005 ms, 163 refills, DAh stop, finish retries=0, health OK |
| sb-step-test 7 mode=autoinit via=driver | **first card run of the driver's auto-init arm (feature 08)**: mode 59h in DDMA_ARM, no extra config read or 839Bh write; 10 003 ms, 161 refills, finish retries=0, health OK; sounded the same |
| Doom, `run_test.ps1 -Program doom` (22:30, 159 s) | "arm path: proven"; every pass check PASS; 0 back-to-back writes; slowest access 5.4 ms; 13 202 card IRQs; clean exit (card idle, read 022C, finish); the bridge's single handle worked with the owner rule (no error 32) |
| One owner: `hold` in window A, then `state` and `alive` in window B | A became owner (pid 4284); B's GET_STATE showed it; B's alive was refused with error 32 in 0.017 ms, before any bus cycle |

**False alarm, fixed (2026-12-14):**
- On error 32, `alive` printed "STILL WEDGED … power off". It predates the owner rule and treated every refusal as a wedge. That run wrote no marker: there is no sb-card-dirty.txt, and alive writes none. Fixes, user mode only:
  - **it8888ctl:**
    - a new hardware-free `state` command (exit 0 free, 4 another owner, 5 abandoned arm);
    - every other command first checks GET_STATE and stops with "BUSY … pid N … not a wedge" (exit 4) before sending anything, so a stage test can never start and leave a marker over a refusal;
    - alive maps error 32 to BUSY (exit 4);
    - every failed IOCTL prints plain words for 32 (in use), 170 (armed or abandoned) and 5 (channel mask).
  - **Bridge backend:** at open, GET_STATE reports "in use by another program (pid N)" or "a program exited with channel N armed: power off", and does not start.
  - **dev_sb_setup.ps1 and dev_sb.ps1:** `state` before anything else; BUSY says "close it, not a wedge"; an abandoned arm says "power off".
  - **The fake:** GET_STATE, plus test hooks ISA8888_FAKE_OTHER_OWNER / ISA8888_FAKE_ABANDONED.
  - The tool's public.h is synced to the driver's.
- The bridge and tool both default to the proven auto-init path. The driver path is opt-in: `sb arm via driver=true`, `-ArmViaDriver`, or `via=driver`.

**Still to do:**
1. Regressions:
   - **sb-step-test 7 mode=scloop step=1: done, clean (22:47, same boot).** 10 000 ms played, 781 card IRQs, 0 timed block ends, period 12.8038 ms (12.8000 expected), 0 back-to-back card writes, 1 write while the card was asking (DAh), finish retries=0, health OK; the alternating tone was heard.
   - Still to do: one GUS run (dev_gus_doom.ps1). It needs the mode switch boots (Part E, GUS notes).
2. Optional: the close-record test (test plan step 8).
3. More game runs with `-ArmViaDriver` before making the driver path the default.
4. Next driver items:
   - rule 6 and the arm/finish gate enforced in the driver (it sees every port write);
   - a shared slow/wedged state in the driver (one slow access blocks every handle, as the tools' stop rule does now);
   - IT8888_DDMA_MASK_FIX (finish mask 01h instead of 04h), after its own tool test.

## Part E: rule 6, the arm/finish gate and a shared slow state in the driver (design, 2026-12-14)

Source only, not built into the installed driver. Same conditions as Part D:
- each change has its own switch and feature bit;
- old tools work on the new driver, and new tools work on the old driver;
- nothing here is proven on the card until the test plan below has run.

### E.1 The rules as proven (SB_STEP_TEST_REVIEW.md §13, §15, §16)

**Rule 6**
- After a write to the card, the next config cycle or DDMA-window access must come after a read of the card.
  - Write to 22Ch, then config with no read: 3 of 3 wedged (17:30, 18:18, 18:40). 100 ms of waiting did not clear it.
  - Write, then one card read, then config: 12 of 12 clean. It does not matter whether the read takes the reply.
- The read must also come about 10 ms before the config cycle.
  - One read 4.5 ms before the config cycle still wedged.
  - Every clean case had 12-20 ms.
  - The 10 ms is labelled unproven in the review. It is a margin that fits every row, not a measured threshold.
- The mechanism is unknown. The rule is what the evidence supports.

**What counts as what** (identical in all three user-mode copies today: it8888ctl `rule6_dioc`, the bridge `r6_guard`, the backend `dev_ioctl`):
- Card write: a port write anywhere except the IT8888's own DDMA registers 8380-83FF. The ring arm's 839Bh mode write is not a card write: stage 7 at 21:16 wrote 839Bh and sent DDMA_START 4.5 ms later, clean.
- Card read: any card port read. The tools use base+Ch (PicoGUS answers 2xCh from its write-buffer status without changing state); the proof used 2xEh.
- Guarded call: every IOCTL that is not a plain card port access and not host-memory-only. That covers config, GET_INFO, PCI config of any device (ASPM too), DDMA ARM/START/POLL/R8/W8/PROBE/CLEAR, INIT, PANIC_RESET and CLEAR_ERRORS.

**Rule 2 takes precedence:** nothing on the bus between a block end and its FINISH.
- So FINISH is exempt from rule 6: no guard read before it.
- A FINISH that answered (cfg04 not FFFFFFFF) clears the pending write.
- The interrupt DPC's auto-finish is exempt for the same reason.

**Where it applies today:** only in SB mode.
- DOSBox-X sets the backend's guard port only for the SB card (isa8888.cpp:738). The backend's gate and the bridge's 20 ms slow stop are SB-only too.
- GUS runs have none of these. A GUS run has never been checked against rule 6, so its pattern of write, then DDMA_ARM for an upload, is unknown.

### E.2 Rule 6 in the driver (switch IT8888_SAFE_RULE6, feature 0800h)

- **Tracking:** the driver sees every access in order (one sequential queue).
  - It8888PortWrite to a card port sets "write pending".
  - It8888PortRead of a card port, with a write pending, clears it and starts the gap clock.
  - Batches are tracked op by op.
- **Check:** at every guarded IOCTL:
  - write pending: violation "no read";
  - else, less than the gap since that read: violation "short gap";
  - FINISH: no check, counted as "finish with a write pending" when it applies; it clears the state if it answered.
  - A config read while a channel is armed: no check either. That is the finish gate (the backend's and the tool's timed throw-away read just before FINISH) or the proven ring arm's read between ARM and START. Both user-mode copies treat them as part of the arm/finish sequence, and the backend's gate clears the pending write when it answers; the driver does the same when the read is not FFFFFFFF.
  - Found while checking against the backend code. Without this exemption, every SB finish would have counted as a violation, and refuse mode would have refused the gate and stopped every SB run.
- **Modes**, global, set with the new hardware-free SET_SAFETY IOCTL:
  - 0 off;
  - **1 count (the default):** count and record the last violation, refuse nothing;
  - 2 refuse: the guarded IOCTL fails with STATUS_RETRY (Win32 1237) before any bus cycle, and is counted.
  - The gap defaults to 10 ms (0-100 ms).
- **Why count first, not refuse** (the coordinator leaned to refuse-and-count):
  - Refusing in SB mode costs nothing: the bridge and the tool already guard, so a refusal would only show a client bug.
  - GUS mode has no guard in user mode (above), so a refusing driver would very likely stop every GUS upload. That breaks a proven program and "old tools on the new driver".
  - Count mode gives the evidence first: run SB and GUS in count mode and read the counters.
  - The plan: SB 0 violations, then refuse for SB runs. GUS: if it violates, give the GUS bridge the guard first, then refuse there too. Make refuse the default only after both.
- **Why the driver does not guard by itself (auto-guard), at least not yet:**
  - It would issue bus cycles nobody asked for, at a moment the client did not choose. During a transfer or before a FINISH that is exactly what rule 2 forbids.
  - A guard read of the wrong port can change card state (2xEh acknowledges the 8-bit IRQ).
  - The driver does not know the card. The last card write's port gives the window, but not a read that is safe on every card.
  - A later version could take a guard port from the client, set once per open (as the backend's `set_guard` does), and guard only then. Not built.
- **Which port counts as the guard read:** any card port read, as in all three user-mode copies.
  - A tighter rule (a read in the same 16-byte block as the last write) would refuse GUS patterns that are fine (the GUS card spans 2x0-2xF and 3x0-3x7).
- **Keeping 10 ms without blocking:** the driver never waits for the gap. It only compares times: KeQueryPerformanceCounter at the guard read, and again at the guarded IOCTL.
  - The client keeps the gap (it already does, by spinning 10 ms in user mode).
  - The driver's interval is never shorter than the client's: its read ends before the client's read IOCTL returns, and it checks after the next IOCTL has arrived. So a client that keeps 10 ms can never trip it.
  - Nothing waits at raised IRQL.

### E.3 Timing, the arm/finish gate and the shared slow state (switch IT8888_SAFE_SLOW_LATCH, feature 1000h)

- **Measurement:** every port read/write (single and per batch op) and every config read/write of the IT8888 (GetBusData/SetBusData) is timed in the driver.
  - The timer is KeQueryPerformanceCounter, read just before and just after the one access.
  - **IRQL is raised to DISPATCH_LEVEL for that one access**, so the thread cannot be rescheduled mid-measurement. That is the false positive user mode cannot avoid: its 20 ms includes the IOCTL round trip and any preemption.
  - Only ISRs on that CPU can still add time, normally microseconds. This is a guess, not measured here; the GET_SAFETY maximum will show it.
  - A wedged access stalls the CPU on the read either way. Raising IRQL adds no stall, it only stops other threads running on that CPU for those milliseconds.
  - Root-port and other-device config (PCI_CFGRW, BRIDGE_IOWIN, DUMPCFG) are not timed: they are setup steps and not behind the IT8888.
  - Normal times for comparison: 8-bit port 3.5-7 µs, config about 10-20 µs. A wedge took 20-42 ms (completion timeout).
- **Threshold:** 20 ms by default (1-100 ms), the same limit the tools use today:
  - it8888ctl `SBST_SLOW_MS 20.0`;
  - the bridge `slow_stop_us = 20000` (SB mode);
  - the backend guard and gate 20.0 ms.
- **Modes:**
  - **0 record (the default):** count, keep the worst access and the last slow one, refuse nothing. The gate counts "would have stopped".
  - 1 latch: one access at or over the threshold latches "slow" for every handle.
    - From then on every hardware IOCTL fails with STATUS_IO_TIMEOUT (Win32 121) before any bus cycle, and so does every access inside the driver (the rest of a batch, the rest of an arm, the finish retry loop, the DPC auto-finish).
    - GET_STATE shows SLOW_LATCHED (flag 10h), so the old tools' state command already sees it.
    - It clears only with SET_SAFETY's clear flag (owner only, a deliberate step) or a driver restart (power-off).
- **The gate:**
  - Today the driver's DDMA_ARM and its FINISH start with a throw-away config read (the settle, feature 02h), then write the DDMA window.
  - That settle read is now the gate. In latch mode, a slow settle stops before the first window write: the arm returns 121 with nothing armed; the finish returns 121 and leaves the channel as it is.
  - This is the 19:51 freeze: a FINISH chain run on a slow IT8888. The user-mode gates stay as they are (one more config read before the driver's own, unchanged).
- **Why record first:** the same reason as rule 6. Only SB mode has a slow stop in user mode, and GUS mode has never been stopped on one, so it is unknown whether a normal GUS run ever takes 20 ms on one access (a TC on a GUS upload, for example). Record mode costs one timer read per access and changes nothing on the bus.
- **The marker file:** it stays as it is, as the user-mode mirror. Once latch mode is the default, the tools can read SLOW_LATCHED instead of trusting only the marker.

### E.4 New interface (public.h; old drivers fail both new IOCTLs with error 1, which the tools report as "older driver")

- IOCTL_IT8888_GET_SAFETY (0x892), hardware-free: modes, gap, threshold, and these counters:
  - rule 6: checks, no read, short gap, refused, finish with a write pending, last write port, last violating IOCTL;
  - timing: accesses, worst (µs, kind, port/offset), slow count, last slow (µs, kind, where), gate stops, refused while latched, latch count.
- IOCTL_IT8888_SET_SAFETY (0x893), owner only and hardware-free. Its flags choose what to set: rule 6 mode, gap, slow mode, threshold, clear the latch, clear the counters.
  - The settings are global and last until changed or the driver restarts, so `it8888ctl safety ...` can set them before DOSBox-X starts.
- GET_STATE is unchanged in size and version, so tonight's tools still work. Two new flag bits: 10h SLOW_LATCHED, 20h RULE6_PENDING.
- Errors: 1237 = rule 6 refusal (nothing sent); 121 = the driver latched a slow access (power off).

### E.4a What was built (2026-12-14, source only, uncommitted)

| File | Change |
|---|---|
| driver/public.h | features 0800h/1000h, GET_STATE flags 10h/20h, GET_SAFETY 0x892, SET_SAFETY 0x893, IT8888_SAFETY |
| driver/it8888.h | switches IT8888_SAFE_RULE6 / IT8888_SAFE_SLOW_LATCH (both 1), context fields, prototypes |
| driver/it8888_io.c | the timing (IRQL raised for one access), rule 6 bookkeeping and check, GET/SET; port read/write and every batch op timed, refused once latched |
| driver/it8888_pci.c | IT8888 config read/write timed, refused once latched |
| driver/ddma.c | the settle read is the gate (arm, start, finish); FinishRaw returns FALSE and leaves the channel when stopped; the finish retry loop stops when latched |
| driver/device.c | the defaults set at device add; DPC auto-finish counts only a finish that ran; features and GET_STATE flags |
| driver/queue.c | latch refusal (121) and rule 6 check (1237) before the switch; GET/SET_SAFETY; FINISH and armed config reads clear the pending write when they answer |
| it8888ctl.c | `safety` command (show or set, no bus cycle); `state` prints the counters and exits 6 on the slow stop; every command stops first with STOPPED (exit 6); plain words for 1237 and 121 |
| fake | mirrors both features, with hooks ISA8888_FAKE_RULE6_MODE / ISA8888_FAKE_SLOW_MODE |
| backend + isa8888.cpp | open refuses with a power-off message if the slow stop is latched; plain text for 121/1237 on the first call; a "driver checks:" exit line (GET_SAFETY) |
| dev_sb.ps1, dev_sb_setup.ps1 | `state` exit 6: power off, not started |
| driver_safety_check.ps1 | names for 0800h/1000h; latched/pending flags |

**Compile checks (scratch copies only, nothing installed):**
- The project's direct build (build_driver_direct.bat in a scratch tree) passed.
- W4 checks passed with both switches on, both off, and IT8888_DDMA_CFG_SETTLE=0. No new warnings.

**Fake checks** (with ISA8888_FAKE_RULE6_MODE=2 and ISA8888_FAKE_SLOW_MODE=1):
- sb-step-test 2, 4, 6, 7 autoinit via=port, 7 via=driver, 7 scloop step=1 and 7 segments: 0 rule 6 violations, 0 refusals.
- port-cfg-probe with the tool's own guard off (guard=0):
  - refuse mode: refused with 1237 and the plain message;
  - count mode: counted.
- Latch mode with a wedged config read: the preflight's first slow read latched it, and the next call failed with 121 before anything was sent.

### E.5 Proposed test order (after a build and install, full power-off, SB setup)

1. `it8888ctl state` and `it8888ctl safety`: features 1FFB, rule 6 count, slow record, every counter 0.
2. sb-step-test 2, 4, 7 via=port, 7 via=driver: then `safety` must show rule 6 no-read 0 and short-gap 0, slow 0, and a worst access well under 1 ms.
3. Doom (run_test.ps1): the same counters, plus the worst-access figure the driver measured, next to the bridge's own slowest-access figure.
4. Next boot, GUS setup: one GUS Doom run in count/record mode. Read the GUS rule 6 counters, which say whether GUS mode needs a guard.
5. Only then: `safety rule6=refuse slow=latch`, and repeat stage 7 and Doom in SB mode (expect no refusal).
6. A refusal check on the fake only, never on the card: the fake mirrors both modes.

### E.6 The DMA mask fix (IT8888_DDMA_MASK_FIX): test plan only, not changed

- **What:** the finish writes base+0Fh = 04h, then the master clear.
  - IT8888G datasheet p.39 (ddma.c:43): a write to +Fh goes to the 8237 single-channel mask register "shifting data bit 0 to bit 2", so bit 0 is the mask bit.
  - So 04h actually *unmasks* the finished channel for the few microseconds until the master clear (which masks everything).
  - The fix writes 01h, which masks it. The fake already has it; the real driver does not (feature 04h is clear).
- **Risk:**
  - Today's finish is proven as it is: hundreds of finishes, retries=0.
  - The fix turns the first write from "unmask (no change, the channel was live)" into "mask". That is a mask write that takes effect while the card may still hold DREQ. Under rule 5 that is the wedge case: the PicoGUS keeps DREQ after D0h or a reset.
  - The master clear masks it a moment later anyway, so this write may matter less than it looks. But it is not a no-op for the card and needs its own test.
- **Test, in its own boot and after the others:**
  1. Build with IT8888_DDMA_MASK_FIX=1 (feature 04h appears).
  2. Run sb-step-test 4 and look at the finish: retries=0, read 022C, health OK.
  3. Run sb-step-test 6 (8 blocks back to back) and 7 autoinit: each finish masks, then the next arm unmasks. Expect the same block counts and IRQs as today.
  4. Run one GUS upload run (dev_gus_doom.ps1 -MaxUploads 20) in a GUS boot.
  5. Stop at the first slow access or retry>0, and power off.
- Only after all of that, make it the default.

### E.7 First card results with the Part E driver (2026-12-13 night, installed 23:16:15, boot 23:18:12, after a full power-off)

Driver defaults (rule 6 count, timing record), so no change on the bus. Counters are cumulative since the driver started.

| Step | Result | Driver counters after it |
|---|---|---|
| dev_sb_setup.ps1 + dma-alloc-low | clean (alive 0.016 ms, ASPM off) | rule 6 checked 12, 0 violations; 85 accesses, slowest 19 µs |
| sb-step-test 2 | AAh, DSP 2.01, health OK | |
| sb-step-test 4 | finish retries=0, IRQ seen, health OK | (the one "finish with a write pending": stage 4's documented rule 2 case, write 822C then block end then FINISH) |
| sb-step-test 7 autoinit via=port | 10 014 ms, 161 refills, retries=0 | |
| sb-step-test 7 autoinit via=driver | 10 013 ms, 161 refills, retries=0 | checked 53, no read 0, short gap 0, finish with write pending 1; 563 accesses, slowest 19 µs, slow 0 |
| Doom (run_test, 37.9 s, 98% speed) | every pass check PASS, clean ring exit | checked 61, no read 0, short gap 0; 29 685 accesses, slowest 19 µs (a config read), slow 0, gate 0 |

**What this shows:**
- **Rule 6:** the tool and the bridge keep rule 6 exactly as the driver sees it: 61 guarded calls, 0 with a missing read, 0 with a short gap. So refuse mode should be safe for SB.
- **Timing:** the slowest single access the driver measured in the whole session was 19 µs.
  - In the same Doom run, the bridge's own user-mode figure was "10 553 us slowest".
  - So about 10.5 ms of that was outside the access itself: scheduling and the IOCTL round trip.
  - That is the false-positive margin the user-mode 20 ms stop lives with. The driver's measurement has about 1000x headroom under 20 ms.
- **Sound:** the owner reported that everything sounded right (stage 4 tone, stage 7 alternating tone, Doom music and sound effects).
- **Not tested here:** refuse mode, latch mode and GUS mode.

**Refuse + latch on SB, same boot (23:24, `safety rule6=refuse slow=latch`):**
- **Stage 7 autoinit via=port:** 10 002 ms, 164 refills, retries=0, health OK.
- **Doom (28.5 s, 92%):** every pass check passed. The ring exit went the DAh way (the game was mid-transfer at quit), with the block end 1 ms later and the finish after it.
- **Driver after Doom:**
  - rule 6 refuse: checked 80, no read 0, short gap 0, refused 0, finish with a write pending still 1 (the earlier stage 4 case);
  - latch: 51 530 accesses, slowest 20 µs (a port write to 8221), slow 0, gate 0, never stopped.
- **Sound:** the owner reported no change.
- **Result:** both refuse and latch modes ran the SB path with zero refusals and no false stop.

### E.8 GUS session on driver 1FFB: what changes (prepared 2026-12-14, reading only)

- **DMA channel:** GUS uses DMA 1 (`gus-doom.conf`: `dma = 1`, `ULTRASND=240,1,1,5,5`). The allow mask 0A covers channels 1 and 3, so it is not refused.
- **Mode switch:** `pgus_set_sb_mode_safe.ps1` refuses in a boot already set up for SB (lines 110-111: marker not empty and not `pgus-mode`). It needs a fresh full boot (line 104 refuses a Fast Startup boot).
- **Reinstall gate:** `dev_gus_doom.ps1` uses PIO only if the driver was installed after the boot started. Any boot after 23:18 uses DDMA uploads as normal.
- **Rule 6 counts expected in GUS mode:** the driver treats every port outside 8380-83FF as a card port. The GUS bridge has no rule 6 guard, so the GUS Doom run will count "no read" and "short gap" cases. This is a measurement in count mode, not a fault. The same applies to `pgus-write8` (81D0h/81D2h).
- **dev_gus_doom.ps1 change:**
  - It now prints `it8888ctl_dev state` (driver counters, no bus cycle) before and after the run.
  - It stops before setup on state exit 4 (busy), 5 (abandoned arm) or 6 (slow stop latched).
  - Its `Ctl` helper names exit 4 and 6 in plain words.
  - Backup in the scratchpad, `safety2_before\dev_gus_doom.ps1`.
- **Never run on the card:** `-BackToGus`; the GUS Doom run on any driver with GET_STATE; GUS mode on driver 1FFB.

### E.9 Mode switch to GUS stopped between step 4 and step 5 (2026-12-13 23:34:35, boot 23:33:41)

- **What happened:** `pgus_set_sb_mode_safe.ps1 -BackToGus -WriteOnly` passed its check and ran `pgus-write8 0x03 0x01`.
  - At exit the tool printed its rule 6 warning (81D2 has no known safe read port; added in cc31438, 2026-12-12 20:28, after the 08:15 SB switch).
  - PowerShell 5.1 turned that stderr line into an error record under `2>&1`, and `$ErrorActionPreference = "Stop"` ended the script.
  - CMD_SAVE (E1h) and the 2 s wait never ran.
  - From the code, all three writes of step 4 very likely went out (CC, 03, 01).
- **Fix (uncommitted, parse-checked):** an `Invoke-Native` helper in `pgus_set_sb_mode_safe.ps1`, `dev_gus_doom.ps1`, `dev_sb_setup.ps1` and `dev_sb.ps1`.
  - stderr lines become plain text; only the exit code stops a script.
  - The tool prints every failed IOCTL on stderr (it8888ctl.c:200). So before this fix, any refused call (1237, 121, 32, …) in those scripts ended them with a PowerShell exception instead of their own FAILED/BUSY/STOPPED handling.
  - `start_isa8888.ps1` (info only) is left as it was: it stops either way.
  - Backups are in the scratchpad, `stderr_before\`.
- **Re-running -WriteOnly in the same boot does not save:**
  - pgus-check would read the live boot mode 1 with the SB firmware string.
  - Line 154 then stops with "already saved".
- **Options given to the project assistant:**
  - (A) one manual save, `.\dist\Debug_x64\it8888ctl.exe pgus-write8 0xE1 0xFF`: the same bus writes as 12-12 step 5;
  - (C) power off and redo in a fresh boot.
  - Whether the mode is RAM-only without the save could not be checked from firmware source (guess: yes).

### E.10 First GUS run on driver 1FFB (2026-12-13 23:42, count/record, after the manual save and a power-off)

- **Mode switch:** it took. The manual `pgus-write8 0xE1 0xFF` saved the mode, and after a cold boot the GUS status port 8246 read 00 (not FF).
- **Doom (GUS sound effects, no -Music):** 30.4 s at 94%. The owner heard the sound effects.
  - 2345 DDMA uploads: 0 without TC, 0 fallbacks to PIO, every one retries=0.
  - 0 DRAM peek mismatches; 0 slow accesses; slowest 21 µs (a port read of 8240) over 405 812 accesses.
- **Rule 6, as the driver counted it:** checked 4702 (about two per upload: ARM and START), **no read 2345**, short gap 0, refused 0.
  - "no read" is exactly one per upload: the last card access before each DDMA_ARM (function 840) was a write to 8343 (GUS register select).
  - DDMA_ARM begins with the driver's gate config read, so each of those 2345 times a config cycle came straight after a card write with no card read between.
  - None of them wedged, and no access was slow.
  - At the end a card write was still pending: the bridge's GUS exit (stop voices, GF1 reset) ends on a write. The SB exit ends on a read.
- **What this means:**
  - Rule 6 is not a general rule of the IT8888 bus. Thousands of "write, then config read" cases are harmless on this card in GUS mode.
  - Guess: the wedge belongs to the PicoGUS SB firmware (its DSP ports), or needs a narrower condition than "any card write before any config access". Not proven.
  - **Rule 6 refuse mode must not be used in GUS mode:** it would refuse every upload (Win32 1237). Count mode is fine. Latch mode would not trip: the slowest access was 21 µs.
- **dev_gus_doom.ps1:** first run of the edits. The before and after driver state printed as intended, and no stderr stop.

### E.11 GUS read after write (draft 2026-12-14, source only, not compiled)

**What the driver counted in the 23:42 GUS run.** These are `gus_ddma_upload` in core/isa8888_bridge.c and `It8888Rule6Check` in it8888_io.c.

Per upload:
1. The guest writes 3x3 = 41h (select the DMA control register) and then the kick to 3x5. The bridge holds the kick; the last card write is 8343.
2. `ddma_arm` sends DDMA_ARM (function 840). The check counts **no read**, then (count mode) clears the pending state.
3. DDMA_START (841) is the second **checked** call. It passes: nothing is pending and there is no gap time.
4. The bridge writes the kick to 8345, waits about 4 ms, then polls 8345 (a read). The read sets the driver's gap end at read + 10 ms.
5. The finish gate's config read (armed) and DDMA_FINISH are exempt. FINISH answered, so `Rule6FinishDone` clears the pending state *and the gap*.

So checked ≈ 2 × uploads (4702 = 2 × 2345 + 12 setup and bridge-start calls). "No read" is once per upload. "Short gap" stays 0 because the gap only starts at a read that follows a pending write, and the finish wipes it before the next arm.

At exit: `isa8888_quiesce` (nothing pending), then `gus_silence` ends on the GF1 reset write (3x3 = 4Ch, 3x5 = 00). That is the "card write is pending now" at the end.

Other GUS-path spots that end on a card write:
- `dev_gus_doom.ps1 -Silence` (ends on `out 0x8345 1 0x00`);
- standalone `it8888ctl gus-*` / `out` commands (the tool's `r6_exit` reads only SB ports).

The setup's `in 0x8246` is a read, and the last card access of the setup.

**The read: base+6, the GUS IRQ status port (real 8246).**
- On a real GF1, 2x6 is read-only status. Reading it acknowledges nothing: the IRQ sources clear on reads of 41h, 49h and 8Fh through 3x5.
- The bridge already reads 2x6 on every status-poll tick (`gus_poll_status`; 250 246 port reads in the 23:42 run), and the setup reads 8246 too.
- PicoGUS v4.1.1 firmware source is not in this repo, so "no side effect on the PicoGUS" is unverified from source. The evidence is the bridge's own heavy 2x6 polling with sound working.
- Never 3x5: that read would acknowledge the DMA TC or a wave IRQ.

**The gap.**
- With the read alone, the driver's default 10 ms gap would turn each "no read" into a "short gap": the arm comes microseconds after the read.
- Count mode would show `no read 0, short gap ≈ uploads`. Refuse mode would refuse every upload.
- A 10 ms wait per upload is out (77 uploads per second in Doom). The bridge does **no wait** in GUS mode.
- For a clean count, or for refuse mode, set the driver's gap to 0 for the GUS boot: `safety gap=0` (0-100 ms allowed, owner only; back to 10 ms after a power-off).
- Grounds: 2345 config cycles straight after a card write with no wedge in GUS mode.

**Built (uncommitted; backups in the scratchpad, `gusr6_before\`):**
- **`core/isa8888_bridge.h`:**
  - `int gus_rule6_read` (default 0);
  - stat `gus_guard_reads`.
- **`core/isa8888_bridge.c`:**
  - `r6_track()`: rule 6 bookkeeping is always on for SB, and on for GUS only with the setting.
  - It is used by `raw_write`, `bq_flush` and the PIO 16/32-bit writes.
  - `r6_guard`: in GUS mode it reads base+6 with no wait. It keeps the same timed failure path (20 ms → dead, no more DDMA).
  - `isa8888_destroy`: a guard read after `gus_silence` when the setting is on.
  - The SB path is unchanged.
- **`dosbox-x/isa8888.cpp`:**
  - setting `gus read after write` (default false), with help text;
  - a startup note;
  - the stats line "GUS rule 6 (gus read after write): N reads of base+6 before DDMA arms (... failed or slow); one more after the GF1 reset at exit, after this line".
- **Copies:** all three synced to `dosbox-x\src\hardware`.
- **`dev_gus_doom.ps1`:** `-ReadAfterWrite` adds `-set "isa8888 gus read after write=true"`. Parse-checked.
- **`tests/test_bridge.c`:**
  - the sim counts `g_noread`, a GUS DDMA arm right after a card write;
  - new `test_gus_rule6`, which checks:
    - off: 4 arms, 4 "no read", and the exit ends on a write;
    - on: 0 "no read", at least 4 reads of base+6, the exit ends on a read, SB counters untouched.
  - **Not compiled or run yet.**

**Refuse mode with the setting on (reading `It8888Rule6Check`).**
- Checked calls in a GUS session:
  - the bridge start's config and info calls;
  - DDMA_ARM and DDMA_START per upload.
- Exempt or never checked:
  - FINISH, and the armed config read (the finish gate);
  - port reads and writes, and batches;
  - host-only calls: DMA_WRITE, IRQ_*, GET_STATE, GET_SAFETY.
- With `rule6=refuse gap=0`:
  - each ARM follows the base+6 read: passes;
  - START has nothing pending: passes;
  - bridge start: passes if the previous process ended on a read.
- **Would be refused in refuse mode:**
  - the first DOSBox-X start in a boot where the last card access was a write (e.g. the 23:42 run's GF1 reset, or `-Silence`);
  - any GUS run without the setting (every upload);
  - any run with the gap left at 10 ms (every upload).
- dev_gus_doom's own setup (init, bridge-iowin, cfgwrite, then `in 8246`) has no card write before a config call. It passes on a fresh boot.

**Build and test commands (for the project assistant to arrange; nothing may be running):**
- **Unit tests (no hardware):** `cmd /c C:\Users\Neptune\AppData\Local\Temp\claude\s\789617826309\scratchpad\ut.cmd`, then run `C:\Users\Neptune\AppData\Local\Temp\claude\s\789617826309\scratchpad\test_bridge.exe`. Expect "all passed".
- **DOSBox-X Release SDL2:** `cmd /c C:\Users\Neptune\AppData\Local\Temp\claude\s\789617826309\scratchpad\dbx11.cmd`. The log is `dbx_build11.log`, ending in `exit 0`.
- **Card test order (GUS boot, count mode):**
  1. `it8888ctl_dev.exe safety gap=0`
  2. `dev_gus_doom.bat -ReadAfterWrite`. Expect no read ≤ 1 (one may come from the 23:42 run's leftover pending write at bridge start), short gap 0, and no "card write is pending now" at the end.
  3. `it8888ctl_dev.exe safety rule6=refuse gap=0`
  4. `dev_gus_doom.bat -ReadAfterWrite` again. Expect refused 0 and the same sound.
- A power-off returns the driver to count / 10 ms. The two boots back to SB are unchanged.

**E.11 result, run 1** (2026-12-13 23:53, same GUS boot, `safety gap=0`, count mode, `dev_gus_doom.bat -ReadAfterWrite`, new DOSBox-X build of 23:51):
- **Doom:** 38.9 s at 96%, 81 uploads per second. The owner says it sounded the same.
- **Uploads:** 3134 DDMA uploads, 0 without TC, 0 fallbacks, retries 0. 0 peek mismatches.
- **Bridge:** 3134 reads of base+6 before the arms, 0 failed or slow.
- **Driver deltas over the run:** checked +6270 (2 × 3134 + 2), **no read +1**, short gap 0, refused 0.
  - The +1 is the predicted one: the aspm step's PCI_DUMPCFG (function 8F0) came after the 23:42 run's pending GF1 write (last port 8345).
  - **0 "no read" from uploads.** No "card write is pending now" at the end, so the exit read after the GF1 reset worked.
- **Timing:** 920 789 accesses, slowest 23 µs (a read of 8246), slow 0.

**E.11 result, run 2** (23:55, same boot, `safety rule6=refuse slow=latch gap=0`, `-ReadAfterWrite`):
- **Doom:** 34.6 s at 96%.
- **Uploads:** 2687 DDMA uploads, 0 without TC, retries 0. 2687 reads of base+6, 0 failed or slow.
- **Driver deltas:** checked +5376 (2 × 2687 + 2), **no read +0, short gap 0, refused 0**. No write pending at the end.
- **Timing (latch mode):** 1 376 521 accesses, slowest 23 µs, slow 0, not stopped.
- **Result:** with the setting on and the gap at 0, the GUS path runs under the driver's strictest modes (rule 6 refuse + slow latch) with no refusal and no stop. SB passed the same strict modes earlier tonight (E.7).

---

## Part F: SB Pro and SB16 on this PicoGUS (plan, 2026-12-14)

Sources:
- the PicoGUS v4.1.1 firmware source downloaded earlier (scratchpad `dl\picogus-v4.1.1\picogus.cpp`, `dl\picogus-v4.1.1-sb\sbdsp.cpp`);
- tonight's pgus-check output;
- the bridge and tool source.

The firmware source is read as data. Anything not read from it is marked as a guess.

### F.1 How the SB type is set (from the source)

- **Command:** `CMD_SBTYPE` is 31h (picogus.h:71). It is written through 1D0h/1D2h like the boot mode, and read back by pgus-check as `sbtype=`.
- **Values (sbdsp.cpp:57-62, 549-561):**

| 31h | Type | DSP version reply |
|---|---|---|
| 1 | SB 1.x | 1.05 |
| 2 | SB Pro | 3.00 |
| 3 | SB 2.0 | 2.01 |
| 4 | SB Pro 2 | 3.01 |
| 5 | SB Pro 2 MCA | 3.01 |
| 6 | SB16 | 4.05 |

  - 0 and anything above 6 fall into `default`, which is SB 1.x. The range check at line 550 can never be true.
- **Tonight's "sbtype=3 and DSP 2.01" is consistent:** 3 is SB 2.0.
- **What the type changes:**
  - It is live: `picogus.cpp:373` stores it and calls `sbdsp_set_type` at once. E1h saves it for later boots.
  - It only changes the E1h version reply and the speaker default (always on for type 6; D1h/D3h ignored there, sbdsp.cpp:874-878).
  - Every DSP command (14h/1Ch/48h+90h/91h, 41h/42h, Bxh/Cxh, ADPCM) and the SB16-style mixer (`sbmixer_*`, 82h) are present in every type.
  - So on the wire, "SB Pro" and "SB16" differ from tonight only in what the *game* chooses to send after it reads the version (and the BLASTER T value).
- **Setting it:** `pgus_set_sb_mode_safe.ps1 -SbType N` (new, uncommitted, parse-checked).
  - Dry runs against tonight's 23:34 check log: `-SbType 4` gets to the 31h write and the save; `-SbType 3` stops with "already 3"; `-SbType` with `-BackToGus` is refused.
  - It needs the card in SB mode (boot mode 5) and a fresh boot (the marker rule). Then -CheckOnly, -WriteOnly, power off.
  - The power-off is not needed by the firmware (the write is live). It is needed by our one-setup-per-boot rule: cfg60 then has to change from 81D0h to 8220h.
- **Unverified:**
  - Whether the GUS firmware also stores 31h, which would allow one session writing 03h=5 and 31h=N. From the source it should (the store is outside `#ifdef SOUND_SB`), but it is not tried, and it is two new things at once. Not proposed.
  - Whether the multi-firmware image on the card is exactly this source. The firmware string matches v4.1.1.

### F.2 What each type means for the bridge and the tool

- **IRQ detection (mixer 82h):** the same in every type: bit 0 for 8-bit, bit 1 for 16-bit, plus 70h (sbdsp.cpp:1288-1290).
  - The bridge tests bit 0 only (isa8888_bridge.c ~2664). That is right for every 8-bit transfer, Pro and SB16 Cxh included.
  - A 16-bit (Bxh) transfer sets bit 1 and is acknowledged by a read of 2xFh (sbdsp.cpp `DSP_IRQ_16_STATUS`). The bridge does not handle either yet.
- **SB Pro (types 2, 4, 5):**
  - Stereo is mixer 0Eh bit 1, with the time constant set for twice the frame rate. The firmware reads 0Eh at the DMA start (sbdsp.cpp:649).
  - The bridge's clock works in bytes per second from the time constant, so the ring timing is unchanged by stereo.
  - Mixer writes already go to the card, under read-after-write and rule 6. 48h+91h/90h are handled.
  - **Expected to work as it is** (guess, needs card proof).
  - Missing: tool stages for stereo (0Eh), and the high rates (above 22 kHz).
- **SB16 (type 6):**
  - 41h/42h set the rate (handled).
  - 8-bit Cxh is handled, rate ×2 for stereo, but untested.
  - **16-bit Bxh is refused** (warns and returns, ~2795): a game choosing 16-bit plays nothing.
  - The session ring arms "after the first 40h". A 41h-only game arms late at its first transfer (an existing path, counted as a late arm, not proven on the card).
- **Bxh support would need:**
  - bytes = 2 × (count+1) (×2 frames for stereo) over the 8-bit DMA 1;
  - the guest's 8237 channel 1 (BLASTER H1);
  - the 82h bit 1 test;
  - the guest's 2xFh read passed to the card and treated as the 16-bit ack.
- **OPL:**
  - The SB build is `dbopl3`. The OPL2 path at 388h-38Bh is proven.
  - OPL3 mode (bank 2 at 38Ah/38Bh, 105h) was never written in our runs. Pro 2/SB16 games may use it: unproven on this path.
- **Rule 6 guard port** (base+0Ch) and **read-after-write:** unchanged for every type.
- **Tool:** sb-step-test has no Cxh, Bxh or stereo stage.
  - Stage 2 prints the version; its label (it8888ctl.c:10627) says "unexpected for SB type 3" for anything not 2.x. That is cosmetic: other stages already name Pro/SB16 (:11484).

### F.3 Smallest safe card steps (each one new thing on a proven one)

1. A fresh boot, switch the card back to SB (as planned), power off.
2. A fresh boot: `pgus_set_sb_mode_safe.ps1 -SbType 4 -CheckOnly`, then `-WriteOnly`, then power off.
3. Boot: `dev_sb_setup.ps1`, then `sb-step-test 2`.
   - Expect "DSP version 3.01" (the label may say "unexpected for SB type 3").
   - Then `sb-step-test 2 mixdump=1` (no DMA).
4. `sb-step-test 4`, then `7 mode=autoinit via=port`: the same traffic as SB 2.0 (a guess; the type changes nothing on these commands).
5. Doom through `dev_sb.ps1 -Card sbpro-picogus`. BLASTER T4; DMX plays 8-bit mono, so the expected traffic is the same.
6. Duke3D or ROTT with SB Pro chosen in setup (first stereo: 0Eh). This needs a sb_games config change, a stereo tool stage first, or both.
7. Type 6 (SB16) the same way. First Doom (8-bit), then a game in 8-bit SB16 mode (Cxh). 16-bit only after the Bxh work and a tool stage.

**Profiles (drafts, empty Tested lists, `Draft = $true`, `SbType` key):**
- `testkit\cards\sbpro-picogus.psd1` (A220 I5 D1 T4);
- `testkit\cards\sb16-picogus.psd1` (A220 I5 D1 H1 T6).
- Both load with Import-PowerShellDataFile. No runner checks `SbType` yet.

### F.4 Driver

- Nothing in driver 1FFB blocks SB Pro or SB16 8-bit work: channel 1 is allowed (mask 0A), and rule 6 is the same as for SB 2.0.
- 16-bit DMA (channels 5-7) is out of scope on this hardware: the PicoGUS has one 8-bit DRQ/DACK pair (Part A, "Limits") and sends 16-bit samples over it. The IT8888 path never needs channel 5, and the mask need not change.

### F.5 Code changes, smallest first

1. **Done (source):** `pgus_set_sb_mode_safe.ps1 -SbType`, and the two profile drafts.
2. Tool label: stage 2's version text. Cosmetic.
3. Tool stages: 0Eh stereo with 1Ch; 41h + C6h (8-bit SB16 auto-init); later B6h (16-bit) with the 82h bit 1 / 2xFh ack.
4. Runner: dev_sb_setup or dev_sb checks the E1h version against the profile's `SbType` (no 81D0h access needed).
5. Bridge: Bxh (byte count, rate, 82h bit 1, 2xFh ack), with unit tests in the simulator.
6. OPL3 bank 2 pass-through check (388h-38Bh → base+0..3 already covers 38Ah/38Bh as base+2/3).

### F.6 Back in SB (2026-12-14, boot 00:05:35)

- **Setup:** the owner switched the card back to SB and ran dev_sb_setup (a marker for this boot).
- **Checks:** dma-alloc-low OK; sb-step-test 2 gave AAh and DSP 2.01, so the type is still 3.
- **Doom** (`run_test.ps1 -Program doom`, DOSBox-X build of 23:51 with the GUS change, default off):
  - every pass check passed; 97%; clean ring exit;
  - driver: rule 6 checked 28, no read 0; slowest 18 µs.
- So the rebuilt exe runs SB unchanged. The SB Pro steps (F.3 step 2 on) still need a fresh boot for `-SbType 4`.
- **ST3** (`run_test.ps1 -Program st3`, 00:08:35) and **Second Reality** (00:08:56) on the same boot: the owner heard sound in both.
  - All pass checks passed. Speed was 97% and 98%. Both had a clean ring exit.
  - Driver: rule 6 checked 36 and 44 calls, no read 0 in both; slowest access 18 µs.
  - Same DSP traffic as on 12-13: 14h single-cycle transfers of 65001 bytes at 20 kHz, D1h/D3h, resets while armed.

### F.7 SB Pro 2 (type 4) on the card (2026-12-14, boot 00:13:02)

- **Type change:** the owner ran `-SbType 4` in a separate boot (output not pasted), then powered off.
- **Setup:** dev_sb_setup ran clean.
- **Stage 2:** AAh and **DSP 3.01 (SB Pro)**, so the 31h write and the save worked, and the type survived the power-off. Stage 2's version label printed "(SB Pro)", not the feared "unexpected" text.
- **mixdump:**
  - The values are the reset values except 2Eh=FF, 38h/39h=F8 (line in; harmless).
  - 0Eh=00, 80h=F2 (IRQ 5), 81h=02 (DMA 1), 82h=70.
  - The tool's text for 0Eh ("stored only in v4.1.1") is out of date: sbdsp.cpp:649 reads 0Eh bit 1 for stereo at the DMA start. To fix in the label.

### F.8 SB Pro Doom (00:15:37): effects yes, music no (analysis, no card access)

**Run facts:**
- 40h D3 (22222 Hz), 48h (256-byte blocks), 90h (high-speed auto-init), FAh x1 (the "unknown" FAIL).
- All the bus checks are clean.
- OPL: 6792 writes reached the card, 602 key-ons, average carrier level 24.4 (not silent), no bank 2, 105h never written.
- No earlier run ever had OPL music together with 22 kHz / 90h: every Doom, Duke3D and ROTT music run was 10989 or 11111 Hz, with 1Ch.

**What the v4.1.1 source rules out (known):**
- The SB type is used only by `sbdsp_set_type` (DSP version reply and speaker). Nothing in picogus.cpp or sbplay.cpp ties the OPL ports or the OPL output to the type.
- 90h/91h only call `sbdsp_start_pcm_dma` like 1Ch/14h. Nothing there touches the OPL.
- A DSP reset does not reset the mixer: `sbmixer_reset` runs only at init and on a mixer 00h write.
- In the audio ISR, OPL output = OPL × `volume.opl` (mixer 26h/34h/35h) × `volume.sb_master` (22h/30h/31h).
- The bridge passes the game's mixer writes to the card (index re-sent if the bridge's 82h polling moved it). It logs them only with `sb dsp log` > 0, and every run tonight had 0, so the log cannot show them.
- Nothing in the bridge is keyed on the DSP version.

**Candidates, ranked (guesses):**
1. DMX, seeing DSP 3.x, uses the SB Pro mixer, and the FM volume (26h) or master ends up low or 0.
   - DMX treats SB Pro as a mixer card. Music device 2 (AdLib) is separate from the SB effects driver. One way would be the SB driver setting FM to 0, or to a value from a volume it does not own.
   - Fits "effects fine, music none, OPL notes sent at normal levels".
2. Firmware load: 22 kHz high-speed DMA starving the OPL render on core 1. The source loop runs `sbdsp_process` then fills up to 256 OPL samples per pass. That makes it unlikely but untested.
3. FAh: an 8051 RAM write in the firmware (stores a byte; no effect on the audio path in the source). Unlikely.

**Smallest confirming step:** read-only, the card as Doom left it, the same boot. `sb-step-test 2 mixdump=1` does only a DSP reset and reads, and the mixer is not reset by a DSP reset. 26h/34h/35h, 22h/30h/31h and 0Eh then show what Doom wrote.
- Low FM or master → candidate 1. The fix is card-setting or game-config side (e.g. Doom music device 3 = SB, or restore 26h after start), not the bridge.
- If the mixer is normal: a Doom rerun with `-DspLog 60` logs the game's mixer writes and the place of FAh.
- **Music settled (owner run):** with `-NoSfx -MusicVol 15` the music plays on SB Pro. It was Doom's stock balance (music 8 against loud effects), not the card or the bridge. Guesses 1 and 2 above are dropped.
- **After Doom, mixdump:** 0Eh=20 (filter off, mono; Doom writes it at exit), 04h/26h=EE, 22h=FF.
- **Doom with -DspLog 60 (00:20:30, 88 s, clean).** The order was:
  1. reset, E1h, reset, F2h F2h, reset, E1h, **FAh** (no byte followed before the next reset), reset, D1h;
  2. mixer 0Eh=22, 04h=EE, 26h=EE, 40h D3, arm, 14h 0B 00;
  3. mixer **0Eh=02 (stereo on, written during the 12-byte transfer, read after write)**;
  4. 48h FF 00, 90h ... reset, mixer 0Eh=20.
  - So stereo was on during play: 11111 Hz a side.

### F.9 FAh fix, build (2026-12-14 00:23)

- **The fix:** `dsp_arg_count` FAh = 2 (firmware DSP_8051_WRITE: address, value). `dsp_replies` adds F9h (8051 read, 1 argument, 1 reply byte), E2h (1 byte) and D8h (1 byte), each checked against sbdsp.cpp. isa8888.cpp's known list gains F9h/FAh.
  - A DSP reset already clears the pending argument state (`sb_dsp_reset`: dsp_in_cmd = 0), so DMX's bare FAh followed by a reset is fine.
- **Unit test** `test_sb_fa_args`: FAh 14h 34h starts no transfer and counts as one FAh; the next F2h is a command again.
  - Run 00:2x: all passed, the FAh test has no FAIL; only the 8 known stall limit-case FAIL lines.
- **Tool labels fixed in source:** stage 2's version name, and mixer 0Eh "bit 1 stereo ... bit 5 filter". They wait for the next tool build; the tool is not rebuilt.
- **DOSBox-X Release SDL2 rebuilt:** exe 2026-12-14 00:23:59, 25,556,992 bytes, exit 0. Both bridge files were compiled.
- **Profile:** sbpro-picogus.psd1 now lists:
  - TestedDsp 14 1C 40 48 90 D1 D3 DA E1 F2 FA;
  - TestedRates 11111 22222;
  - TestedModes hs-autoinit-stereo;
  - TestedExits 'card idle', 'DAh, block-end IRQ'.
  - Draft stays $true.

### F.10 SB Pro: Doom, Duke3D, ROTT on the rebuilt exe (2026-12-14 00:25-00:27)

- **Doom (00:25:37):** FAh is now known; every pass check passed, 98%, clean exit. Driver: no read 0, slowest 20 µs.
- **Duke3D (00:26:10, -DspLog 60):** clean on the bus (0 back-to-back, 0 bridge writes in a transfer, no read 0, slowest 20 µs). The setup file is still SB 2.0 mono (BlasterType 3), BLASTER T4. The sequence was:
  1. Apogee init cycles: reset, E1h, 40h A5, D0h, D3h;
  2. a mixer 04h=FF write before play, then 48h FF 00 + 1Ch at 10989 Hz;
  3. **at 12.9 s, during the transfer, mixer 04h=DD** (index 04h then data: the game's own writes, with read after write).
  - **New:** from then on the card's mixer index stayed at 04h, so the bridge's 82h poll could not run without a card write of its own during the transfer.
    - 39358 polls were skipped; 86 guest IRQs came from the card's block end and 1735 from the bridge's clock.
    - Safe (0 bridge writes during the transfer), but the IRQs then come from the clock, not the card.
    - Duke3D on SB 2.0 (12-13) wrote no mixer register: 0 skipped, every IRQ from the card. So the SB Pro DSP version makes the Apogee Sound System use the SB Pro mixer for its voice volume.
- **ROTT (00:27:14):** clean. No mixer writes; every IRQ from the card (1810); 10989 Hz, 1Ch.
- **Profile:** D0h and 10989 Hz added to sbpro-picogus TestedDsp / TestedRates.
- **Open decision:** after a game leaves its own mixer index on the card mid-transfer, the bridge either
  - keeps the clock fallback (today, safe), or
  - restores index 82h once right after the game's mixer data write and its read. That is one bridge card write during a transfer, which rule "0 by the bridge" forbids today; it would need a tool stage first.

### F.11 Keeping card IRQs when a game leaves its mixer index (design, 2026-12-14)

**Today's timed fallback:**
- After the game's 2x4 write mid-transfer, `ses_mixer82` skips polls and every block end is timed by the host clock (`sb_irq_timed`). It does no re-anchor: `t_anchor` moves only at a card IRQ.
- The card runs -200 to -390 ppm slow, so the clock gains 12-23 ms a minute on it. At 10989 Hz that is 130-260 bytes a minute, about 0.5-1 of Apogee's 256-byte blocks a minute (at 22222 Hz: 270-520 bytes, 1-2 blocks).
- The guest then refills the block the card may still be playing. Expect glitches after roughly a minute of mixer-index loss.
- It resyncs only when a poll can run again: when the card is idle or paused (`ses_mix_prime` puts 82h back) and the next card IRQ re-anchors. Duke3D's 40 s timed stretch drifted about 12 ms, inside one block.

**Options:**
- **(a) Restore after each game mixer data access (implemented, default off).** `isa8888 sb mixer restore=true`:
  - Right after the game's 2x5 write or read (and raw_write's read of base+0), one bridge write 2x4 = 82h, then the usual read of base+0.
  - The game's next 2x5 access without its own 2x4 write is already re-pointed to its index first (existing code), so its reads get its own register.
  - The PicoGUS keeps the index until the next 2x4 write; reading 82h does not acknowledge (22E does).
  - Cost: 1 write + 1 read per game mixer access (Duke3D: about 2 in 40 s).
  - **New on the card:** a bridge-originated card write while the card asks for data. It is counted on its own (`sb_mix_restores`), not in "by the bridge on its own (must be 0)".
- **(b) Restore at the next idle or pause:** already done by `ses_mix_prime`, but Duke3D stays in one transfer for the whole level.
- **(c) Re-anchor from the clock with a learned ppm:** keeps timing only. It needs ppm estimation, it is not card IRQs, and it is more code.

**Recommendation:** (a), default off, after a tool stage proves a 2x4 write (+ read of base+0) during an auto-init transfer. The sb-step-test 7 session ring already does game-like writes during DMA. A `mixwrite=N` there (N times 2x4=04h, 2x5=xx, 2x4=82h during the ring, each followed by a read) is the smallest step.

**Done (source):**
- `sb_mixer_restore` cfg and `sb_mix_restores` stat (isa8888_bridge.h).
- `sb_mix_restore()`, called after the game's 2x5 write and read (isa8888_bridge.c).
- The isa8888.cpp setting "sb mixer restore" (default false) and the stats text.
- Unit test `test_sb_mixer_restore`:
  - 04h=DD during a 10989 Hz ring: index back at 82h, 1 restore, no stray bridge write, no write-write.
  - 2 s later: 0 timed and 0 skipped, polls on.
  - The game's later 2x5 read is re-pointed and restored.
- **Unit tests:** all passed, with no FAIL in the new test (only the 8 known stall lines). Mirrored to dosbox-x\src\hardware at the next build only: not copied yet.

### F.12 Stereo setups and the ST3 rate (scripts, 2026-12-14)

- **`run_test.ps1 -Stereo`** (→ dev_sb.ps1 -Stereo → sb_games.ps1 Set-SbGameConfig -Stereo), Duke3D and ROTT only:
  - NumChannels 2; Duke BlasterType 4, ROTT SBType 4 (Apogee numbering assumed to follow BLASTER T: a guess); MixRate 11000.
  - Expected (guess): mixer 0Eh bit 1, 40h for twice the rate (about 22 kHz bytes), 48h + 1Ch (or 90h); the mixer 04h writes as in F.10.
  - New versus proven: stereo in an Apogee game, and possibly 1Ch at a 22 kHz byte rate. 90h at 22222 is proven by Doom.
- **`run_test.ps1 -Rate N`:** the program profile's `Rate` variable (st3.psd1 `Vars = @{ Rate = '20000' }`, Start `-m{Rate}`).
  - Dry run: `ST3 -s1 -a220 -i5 -c1 -m20000` by default, and `-m11000` with -Rate 11000. Doom refuses -Rate.
- **ST3 on a Pro (from what we have):** the doc lists `-s1` and `-s5` as Sound Blaster and has a stereo toggle (Alt-S / "Enable Stereo"). Guess:
  - with DSP 3.01 and a stereo song it plays stereo: -m11000 → 22000 bytes/s, 14h single-cycle loops (sc-loop), possibly 48h+91h;
  - mono stays at 11000 with 14h.
- **Second Reality "Sound Blaster Pro":** its setup screen, the lowest mixing rate. Guess: stereo and a doubled byte rate, single-cycle loops; above about 11 kHz per side it exceeds 22222 bytes/s and may use 91h.
- Parse checks: sb_games, run_test, dev_sb, testkit, simrun all 0 errors. The dry runs wrote no game files.
- **Owner (05:30Z): Duke3D on SB Pro sounded normal.** The 40 s timed IRQ stretch was not audible. The music/effects level difference is known and left as it is for now.

### F.13 Duke3D and ROTT in stereo on SB Pro (2026-12-14 00:33-00:34)

- **Both clean on the bus:** 0 back-to-back, 0 bridge writes during a transfer, 0 no-read, slowest 20/21 µs, card-idle exits.
- **SB Pro 2 numbering:** BlasterType / SBType 4 is right; the games used SB Pro stereo.
- **Sequence:** mixer 0Eh=20 then 22 (stereo on) during init, 40h D2 (21739 bytes/s = 10870 Hz a side), 48h FF 01 (512-byte blocks), **1Ch** (normal-speed auto-init, not 90h).
- **New and proven now:** 1Ch at 21739 Hz with stereo. Doom used 90h at 22222.
- **Mixer 04h=DD mid-transfer** (Duke at 12.9 s, ROTT at 3.7 s; ROTT did not do this in mono with SBType 3). After it, IRQs were timed: Duke 1123/1208, ROTT 753/836. Estimate -43..+41 bytes at card IRQs. This is the F.11 case again.
- **Profile:** 21739 added to TestedRates, and 'autoinit-stereo' to TestedModes.

### F.14 Tool stage for the mixer-index restore (source only, not built, 2026-12-14)

**it8888ctl `sb-step-test 7 mode=autoinit session=1 mixwrite=N [mixrestore=1|0]`:** the proven session ring (11111 Hz default, 10 s, mixer 82h polls, 2xEh acks, refills). Every N ms (100..10000):
- **Game-like write** (both settings): 8224=04, read 8220, 8225=DD (FF on alternate passes), read 8220. These are the same bytes and order as Duke3D / ROTT's mid-transfer 224/225 writes through the bridge, which reads base+0 after each card write.
- **mixrestore=1** (default, the planned bridge restore): then 8224=82 and a read of 8220. The 82h polls go on, and every block end should still be a card IRQ.
- **mixrestore=0** (the baseline: today's bridge fallback): no restore and no poll after the first write. At each clock block end, a read of 822E only (the game's ack) and a refill.
  - At DAh it stays off the bus for one block + 50 ms, then 8224=82 with the card idle.
  - That card-idle index write is what `ses_mix_prime` does today.
- Each access goes through sbst_in/sbst_out. A slow access (≥ 20 ms) or a refused one stops the stage. Back-to-back writes are counted (`sbst_ww`). Game-like and restore writes are not counted as "card writes while asking", so the expected count stays 1 (DAh).
- **Summary line:** the number of patterns and card writes, the slowest pattern in ms, the card IRQs seen and the clock block ends.
- **Refused** with apogee=, mode=scloop, mixer=0, pollwrite=1, opl= and oplreadonly=.

**What is new on the card versus what is proven:**
- **Proven:** game mixer writes 2x4/2x5 during an auto-init transfer, each followed by a read of base+0 (Doom, Duke3D, ROTT tonight), and index 82h written by the bridge with the card idle.
- **New only in origin and timing:** 2x4=82h while the card is asking. These are the same bytes on the bus as the game's 224 write, within microseconds of the game's 225 write, followed by a read of base+0.
- **New in the tool stage itself:** a repeated game-like pattern every N ms (Duke did it once per level).

**Also done:**
- The bridge restore was mirrored to dosbox-x\src\hardware (.c, .h, .cpp; cmp identical).
- `-MixerRestore` in run_test.ps1 → dev_sb.ps1 (`isa8888 sb mixer restore=true`), default off.
- The "Wrote …" text in sb_games now says type 4 / stereo when -Stereo is given.
- Profile: 21739 Hz and 'autoinit-stereo' (1Ch).

### F.15 ST3 -m11000 on SB Pro (2026-12-14 00:35)

- **Clean:** 0 back-to-back, 0 bridge writes during a transfer, 0 no-read, slowest 21 µs, all 30 IRQs from the card (estimate -4..0 bytes), card-idle exit.
- **Played mono, not stereo:** no mixer 0Eh write. Detection used 40h 83 and three 5-byte 14h at 8000 Hz. Play used 40h A5 = 10989 Hz and 14h E8 FD (65001 bytes) over a 1024-byte looping 8237 buffer (sc-loop), the same pattern as SB 2.0. My stereo guess (F.12) was wrong for -s1 with this song and default settings.
- **HOLD lines:** 8000 Hz and sc-loop, both proven on this card in type 3 and now in type 4. Added to sbpro-picogus TestedRates / TestedModes.

### F.16 Tool and DOSBox-X builds for the mixer restore (2026-12-14 00:40-00:42, card idle, no DOSBox-X or it8888ctl running)

- **Tool only:**
  - `msbuild tools\it8888ctl\it8888ctl.vcxproj` Debug x64 (exit 0, only C4996 warnings), plus the dev cl line (exit 0). Then it8888ctl.exe / .pdb copied to dist\Debug_x64.
  - **Changed:**
    - tools\it8888ctl\x64\Debug\it8888ctl.exe 00:40:08 (530,432 bytes)
    - it8888ctl_dev.exe 00:40:09 (1,359,360)
    - dist\Debug_x64\it8888ctl.exe and .pdb 00:40:26
  - **Driver files untouched** (md5 checked): dist it8888vdma.sys/.cat/.pdb (23:16), .inf (12-01), public.h (22:55). Nothing was installed or signed.
  - Backups are in scratchpad `tool_before_mixw\`.
- **Reinstall gates:** the tool's `ddst_reinstalled` and the gates in dev_sb_setup.ps1:148 and dev_sb.ps1:219 all read DEVPKEY_Device_InstallDate of the device (PnP install time), against boot and power-on. dist file times are not used: dev_sb's `Stamp` only names old logs. A tool build cannot trip them.
- **Unit tests:** build exit 0, test exit 0, "all passed"; 8 FAIL lines (the known stall cases). The mixer-restore test is clean.
- **DOSBox-X Release SDL2:** exit 0, recompiled isa8888.cpp and isa8888_bridge.c; bin\x64\Release SDL2\dosbox-x.exe 00:42:13 (25,557,504 bytes). The setting "sb mixer restore" is default false.
- **The session ring in the tool:** last plain `sb-step-test 7 mode=autoinit session=1` on the card was 2026-12-13 07:07 (sb-step-7-20261213-070709.log). It used bytes=128 and via=auto (the port path then): 10 s, 867 card IRQs, 0 timed, health OK. Variants since: apogee= 09:45-10:08, scloop 12:40 and 22:47, all clean.
  - Since then the driver was rebuilt (23:16), and tonight's proven stage 7 is `via=port`. So the card lines add `via=port bytes=256` (Apogee's block size).
- **ST3 (ST3.DOC 2.x "switches"):** `-s1` and `-s5` are both listed as "Sound Blaster"; the docs name SB, SB Pro and GUS only. There is no SB16 switch.
  - Stereo needs the song's stereo flag (ARMANI.S3M master volume B0h: bit 7 set, channels L1 R1 L2 R2 L3), "Enable Stereo" (or Alt-S), and a stereo card. -s1 played mono at 00:35.
  - Guess: -s5 is the SB Pro. It would write mixer 0Eh bit 1, then 40h with about D2 (21739 bytes/s at -m11000), still 14h single-cycle loops. Above about 22 kHz bytes it would need 48h + 91h (high-speed single cycle, new).

### F.17 SB Pro stereo tone stage and per-channel capture (source only, not built, 2026-12-14)

**it8888ctl `sb-step-test 7 mode=autoinit session=1 stereo=1|2`** (refused with apogee=, scloop, mixwrite=, opl=, oplreadonly=, oplnote=, irqtime=, mixer=0, pollwrite=1):
- **Before any DMA** (card idle, no channel armed, before D1h and 40h): read mixer 0Eh (2x4=0E, read 2x5), write 0Eh | 02h, then read it back. It stops before DMA if there is no mixer answer or bit 1 doesn't stick.
- **Then the proven session-ring path:**
  - D1h, then 40h tc (stereo=1: D2 = 21739 bytes/s, as Duke3D/ROTT; stereo=2: D3 = 22222, as Doom).
  - Arm once right after the time constant, then 48h FF 01 (512-byte blocks, even only).
  - Index 82h last, then 1Ch (stereo=1) or 90h (stereo=2).
  - 82h polls, 2xEh acks, refills.
- **Read after write:** with stereo=, every card write from the start command on is followed by a read of base+0 (sbst_raw), and back-to-back writes are counted.
- **Ring:** interleaved L,R bytes (first byte left: Creative's SB Pro order and PicoGUS's "L at [23:16]", to be confirmed by the recording). A 9 s cycle: 3 s LEFT only, square wave at hz (440); right 80h. Then 3 s RIGHT only at 1.5·hz (660). Then 3 s both. Each channel keeps its own continuous phase. Use seconds=18 for two cycles.
- **Stop:**
  - stereo=1: DAh, wait for the block-end IRQ, read, FINISH, 2xEh read (as proven).
  - stereo=2: high-speed takes no command, so a DSP reset with the channel live (01, read, 1 ms, 00, read, 2 ms), read 2xC, FINISH, 2xEh read. The expected "writes while asking" is 2.
- **After FINISH, card idle:** 2x4=0E, read; 2x5=old, read (logged); 2x4=82, read.
  - If the stage stops early, 0Eh stays stereo (a DSP reset doesn't clear it). The log says so and gives `sb-step-test 2 mixset=0E:xx`.
- **New versus proven:**
  - stereo=1: nothing new on the bus. 0Eh writes with the card idle were done by Doom, Duke3D and ROTT. 1Ch at D2 with 512-byte blocks in stereo was done by Duke3D and ROTT, with DAh exits and read-after-write. New only: the tool itself writes 0Eh, and the session ring at D2 and 512 bytes in the tool.
  - stereo=2 (for later): 90h in the tool, and a DSP-reset exit from high-speed with the channel live. Doom did 90h stereo through the bridge; its exit came by a reset after the card had gone idle (F.10).

**audiocap `lr=1`** (record or analyze), with the default output unchanged:
- Per second and per channel: strongest frequency, each tones= level, the L-R difference RMS, and a verdict:
  - silent (both under -50 dBFS RMS);
  - "L only, N Hz" / "R only, N Hz";
  - "both: L … Hz, R … Hz";
  - "L = R (mono)" (L-R more than 30 dB under the louder channel).
- The selftest adds 4 seconds: L 440 only, R 660 only, both, L = R.
- Record was already 2-channel 48 kHz. The old analysis took frequency and tones from L+R only.
- **Needs building:** it8888ctl (dev + dist exe) and audiocap. Backups: scratchpad tool_before_mixw\it8888ctl.c.before_stereo and audiocap.c.before_lr.

### F.18 Mixer-restore tool stage on the card (2026-12-14 00:44-00:45, boot 00:13:02, SB Pro)

All with `it8888ctl_dev.exe sb-step-test 7 mode=autoinit via=port`, built at 00:40:

| run | result |
|---|---|
| baseline (2048-byte blocks) | 10 014 ms, 163 refills, DAh, IRQ 132.8 ms after, retries=0, health OK |
| session=1 bytes=256 | 433 card IRQs, 0 timed, period 23.0838 ms (expected 23.0402: -1890 ppm?), 1 write while asking, health OK |
| mixwrite=2000 mixrestore=0 | 4 patterns (8 writes), 86 card IRQs then 347 clock ends (as expected after the first write at 2 s), clean stop, health OK |
| mixwrite=2000 (restore) | 4 patterns (12 writes), **433 card IRQs, 0 timed**, slowest pattern 0.044 ms, health OK |
| mixwrite=200 (restore) | 49 patterns (147 writes), **433 card IRQs, 0 timed**, slowest pattern 0.053 ms, health OK |
| safety | checked 182, no read 0, short gap 0, refused 0; 338 500 accesses, slowest 21 µs, slow 0 |

- **Result:** the restore pattern (game 2x4/2x5 + bridge 2x4=82h, each followed by a read of base+0) during an auto-init transfer is proven on the card at up to 5 a second. The card's IRQ detection is unaffected.
- **Cosmetic:** the mixrestore=0 "card block period 4.5431 ms" line divided a 2 s span by all 432 periods. The source now skips that line when IRQs stopped at the first write (not built).
- **Period note:** 23.0838 / 23.0402 is +1890 ppm in block time; the bridge saw -200 to -390 ppm. The tool's first-to-last measure includes poll latency on the first IRQ. This is not a fault, and the same figure appeared in all three runs.
- **Next:** `run_test.ps1 -Program duke3d -Card sbpro-picogus -Stereo -MixerRestore -DspLog 60` (DOSBox-X built 00:42:13 with the option).

### F.19 Duke3D stereo with sb mixer restore=true (2026-12-14 00:45:57)

- **92 s of play, all PASS.**
  - IRQs: **3393 from the card, 0 from time** (before the fix: 85 / 1123), 0 polls skipped.
  - **1 mixer index restore** (after the game's 04h=DD at 12.9 s); 0 bridge writes on its own.
  - 0 back-to-back; 60 956 game writes during the transfer, each followed by a read.
  - Driver: checked 190, no read 0, slowest 21 µs, slow 0. Card-idle exit.
- **Owner:** "yes i hear stereo". The earlier speakers were mono.
- **Watch:** card IRQ against the clock estimate is -39..+110 bytes, with 1300 of 3393 seen after a stall or held poll. The short runs showed ±43 and 18. The 512-byte block leaves +110 inside it (21%), but it's worth a look in a longer run: the estimate only re-anchors at card IRQs, and the host poll waits up to 3 blocks.
- **Result:** the mixer restore is proven in the game. Candidate to make it the default for SB Pro runs (owner/coordinator decision).

### F.20 Mixer restore made default; builds; the clock-error question (2026-12-14 00:50-00:55)

**Default:**
- dev_sb.ps1 now always passes `isa8888 sb mixer restore=true`, or `false` with the new `-NoMixerRestore` (also on run_test.ps1). `-MixerRestore` is kept as a no-op.
- The DOSBox-X setting "sb mixer restore" defaults to true in source, mirrored to dosbox-x\src\hardware (cmp identical). DOSBox-X is not rebuilt; the scripts pass it explicitly anyway.
- The sbpro-picogus profile header notes it.

**Builds (card idle; no dosbox-x, it8888ctl or audiocap running):**
- Tool only, as at 00:40:
  - tools\it8888ctl\x64\Debug\it8888ctl.exe and it8888ctl_dev.exe 00:52:29
  - dist\Debug_x64\it8888ctl.exe and .pdb 00:52:30
  - Driver files md5 unchanged. Backups in scratchpad tool_before_stereo\.
- msbuild exit 0 and dev exit 0. One C4013 (sbst_mixer used before its definition by the new stereo helpers) was fixed with a prototype and rebuilt clean.
- Contains stereo=1|2 and the mixrestore=0 label fix.
- audiocap.exe 00:52:41 (exit 0). `selftest` (no device opened) all passed, including the four lr=1 verdicts. `list`: dev=0 "Line In (Realtek High Definition)", 2 channels.

**Clock error versus run length:** ±43 bytes at 41 s, -39..+110 at 92 s, -63..+235 at 120 s.
- **Re-anchor:** the bridge's position clock is c_base + (now - t_anchor) × rate, with rate the *nominal* 1e6/(256-tc). ses_card_end re-anchors at **every** card IRQ:
  - **fresh** (polled every tick since the last anchor): snapped to the nearest block end, never before it. This fully corrects the clock.
  - **unsure** (a poll was held because the guest had not acknowledged, or the emulator stalled for more than 2 ms): anchored at the clock's own estimate (never before the block end). The error is kept, not corrected.
  - "1584 of 4950 seen after a stall or held poll" are the unsure ones. The +235 is one of those: detection latency (polls wait for ROTT's ack), plus clock gain accumulated over a run of consecutive unsure IRQs.
- **Firmware rate (PicoGUS v4.1.1 sbdsp.cpp):** interval = (256-tc) µs, doubled per frame for SB Pro stereo. The card's intake is paced by the 44.1 kHz output resampler, rateratio = ((1000000/interval) << 12) / 44100, integer. So the card's rate is rateratio × 44100 / 4096:

| tc | nominal bytes/s | firmware bytes/s | ppm |
|---|---|---|---|
| A5 | 10989.0 | 10981.9 | -644 |
| A6 | 11111.1 | 11100.4 | -967 (bridge measured -932 on 12-12 21:16) |
| CE | 20000.0 | 19993.6 | -321 |
| D2 stereo | 21739.1 | 21727.0 | -558 |
| D3 mono | 22222.2 | 22211.5 | -483 |
| D3 stereo | 22222.2 | 22200.7 | -967 |

  The tool's A6 figure tonight (-1890 ppm, 23.0838 ms) suggests the card's 44.1 kHz clock adds about -900 ppm of its own (a guess). Last-IRQ latency explains at most about 100 ppm over 10 s.
- **Real but bounded risk:** the clock always runs ahead of the card (0.03-0.2%), and only fresh IRQs pull it back.
  - In a long stretch where every IRQ is unsure (a game that always acknowledges after the next poll window opens), the gain adds up: 30-60 ms a minute, while a block is 23.5 ms at D2.
  - When the estimate is a whole block ahead, ses_card_end counts a "merged" block end. The guest gets an extra IRQ and card_n runs ahead of the real card (a glitch, and wrong refills). Tonight: 0 merged.
  - Feed overrun is not the risk: the ring is fed ahead of the estimate, so the real card is further from the write point, not closer.
- **Proposed fix (source, after review):**
  1. **Rate model:** z->rate = the firmware formula (resampler-quantized, ×2 frames for SB Pro stereo when mixer 0Eh bit 1 was set at the start command). This removes most of the gap with no measurement.
  2. **Steering:** from fresh card IRQs, the measured bytes over time between fresh anchors at least 1 s apart, EWMA, clamped to ±0.5% of the model; used by ses_card_bytes.
  3. **Unsure anchoring:** cap pos at b + (time since the last fresh anchor × measured rate) error budget. Or keep e, but count a merged block only if e - b > n + the late window. That avoids a phantom extra IRQ from accumulated gain.
  4. **Unit test:** the sim card at -967 ppm plus -900, a guest that acknowledges late so every IRQ is unsure, 120 s. Expect 0 merged and |fresh error| < 32 bytes; today's code would reach a merged block in about 40-50 s.
- **Also done (not built):** a separate fresh-IRQ error range in the stats (`sb_irq_fresh_min/max`, new log line "SB card IRQs seen fresh"). The next run then shows the clock's real error apart from detection latency. Mirrored to dosbox-x\src\hardware; unit tests not rebuilt (no compile asked).

### F.21 SB clock: firmware rate model, steering from fresh IRQs, merge rule (2026-12-14, source + unit tests only, NOT built, NOT run on the card)

- **Why:** the bridge's position clock ran at the nominal 1e6/(256-tc).
  - The PicoGUS v4.1.1 firmware (sbdsp.cpp, read) takes its frames at its 44.1 kHz resampler's ratio: rateratio = ((1000000/interval) << 12) / 44100, interval (256-tc) us, doubled per SB Pro stereo frame. The real rate is rateratio x 44100 / 4096 frames/s, e.g. A6 -967 ppm, D2 stereo -558, D3 stereo -967.
  - Tonight's tool measured about -1890 ppm at A6. GUESS: the extra -900 ppm is the card's own clock; it is not hard-coded anywhere.
  - On an unsure IRQ (poll held for the guest's ack), the old code anchors at its own estimate, so the error builds up. After about 9 s of such IRQs at -1900 ppm it counts a phantom "merged" block end, and the guest's IRQs run one block ahead of the card.
- **Change** (isa8888_bridge.c/.h, isa8888.cpp setting `sb clock steer`, default true in DOSBox-X; 0 in a zeroed cfg, so the existing unit tests run the old code):
  - **Rate model** (`ses_set_rate`): used only when the rate comes from the 40h time constant (start rate == sb_tc_rate, sb_tc_prev set), with div 1 (not ADPCM) and a pre-SB16 command (< B0h). Stereo comes from the game's last mixer 0Eh write (bit 1; a write to 00h resets it), at the start command, except the 1-byte transfer. Everything else keeps the nominal rate. The clock now counts in bytes per 1000 s (`rate_m`), so ppm-level rates are not lost to integer bytes/s.
  - **Steering** (`ses_steer`): only fresh card IRQs during auto-init (not after DAh). It measures the card's bytes/time against a reference anchor at least 1 s back, moves the reference after 20 s, and applies an EWMA of 1/4 clamped to +-0.5 % (SES_STEER_MAX_PPM). The steering is kept across transfers within the session; the reference is invalidated at a freeze (stop, 40h change).
  - **Merge rule:** a block end past the expected one is counted as merged only if the estimate is more than one block plus the 5 ms late window past it, or if the clock could not have gained that much since its last sure anchor (the start command or a fresh IRQ) at 0.5 %. Otherwise it is held (new stat `sb_irq_merge_held`), and the anchor goes to the expected block end.
  - **Exit log:** DOSBox-X prints "SB clock steer: firmware rate … ppm, steering … ppm from N fresh card IRQ pairs; N block ends not counted as merged". The fresh-IRQ line from F.20 stays.
- **Unit tests** (test_bridge.c `test_sb_clock_steer`: card -1900 ppm, 40h D2, 512-byte blocks, 120 s, acks 22 ms after the IRQ):

| case | result |
|---|---|
| steer on, 4 of 5 acks late | model -57 ppm, steering -1867 (968 updates), fresh error -6..+16 bytes, 0 merged, 5085 guest IRQs for 5085 blocks, stream exact |
| steer on, every ack late (no fresh IRQ ever, so no steering) | 0 merged, 1 held, 5084 IRQs / 5085 blocks, stream exact |
| steer OFF (old code), every ack late | 10 phantom merges, 5075 IRQs / 5085 blocks, 705752 bytes off |

- **Full suite:** `test_bridge.exe` exits 0, "all passed" (the 8 printed limit-case lines of the stall test as before). `test_bridge.exe steer` (every test with steering on) also exits 0, "all passed", with 7 printed limit-case lines of the same kind.
  - A first version held without the "could have gained" bound. It broke the stall tests (a real stall's lost block end was held), so the bound was added.
- **Mirrored** to dosbox-x\src\hardware (cmp identical), **not built**. DOSBox-X at 00:42:13 has neither this nor F.20's default/fresh-line changes.
- **Card data at D2 stereo (01:13 and 01:13:42, boot 01:07:51, stage 7 stereo=1, logs sb-step-7-20261214-011324.log / -011342.log):** measured block period 23.5656 and 23.5643 ms against 23.5521 nominal, i.e. -573 and -518 ppm. The firmware model predicts -558. So at D2 stereo the extra -900 ppm guessed from A6 did NOT show; the card's own clock looks within about +-40 ppm here. The A6 gap (-1890 measured vs -967 model) stays unexplained (GUESS: tc-dependent, or that run's measurement). The steering covers either case, so nothing is hard-coded.
- **Card check when built:** Duke3D / ROTT -Stereo exit logs. Expect "merged" 0, firmware rate -558 ppm, steering near 0 (within a few hundred ppm), fresh error tighter than tonight's -39..+110 / -63..+235, timed 0. A/B with `sb clock steer=false`.

- **First card run (01:27:38, DOSBox-X 01:17:37, Duke3D -Stereo on sbpro-picogus, 79 s, all PASS):**
  - Firmware rate -552 ppm; steering +110 ppm from 1739 fresh IRQ pairs, net -442 ppm.
  - Fresh error -36..+39 bytes, against -39..+110 at 00:45 without steering. All IRQs -60..+104.
  - 0 merged, 0 held, 0 timed; 2826 guest IRQs, all from the card; 971 late (held polls).
  - 0 back-to-back writes, 0 bridge writes during a transfer, 1 mixer restore. Ring exit clean, driver checks clean (slowest 20 us).
  - The net -442 ppm is a little faster than stage 7's -518/-573 (GUESS: host clock vs the tool's QPC span, or the steering's EWMA settling). Within the clamp; no action.

- **stereo=2 high-speed tone test (01:31:21, tool built 01:29, log sb-step-7-20261214-013121.log): PASS, new on the card.**
  - Setup: 40h D3, 90h stereo, 18 s, 780 card IRQs, 0 timed. The stop was a DSP reset with the channel live, then finish retries=0.
  - 10 writes while armed, 0 back-to-back (the read-after-write fix works). Health OK. Safety: 102586 accesses, slowest 20 us.
  - audiocap stereo2.wav: L only 440, R only 660, both, in the right order, about 70-80 dB separation, then silence after the stop.
  - Block 23.0617 ms against 23.0402 ms, i.e. -932 ppm; the firmware model for D3 stereo is -967. That's a second match within about 35 ppm.
  - The earlier "-1890 ppm" figure (23.0838 ms against the same 23.0402 ms expected, so a 22222 Hz run, not A6 as first written) is still unexplained. GUESS: a different mode or measurement; the steering covers it.
  - **Note:** mixer 0Eh was already 02 at the start: Duke3D -Stereo left the card in stereo (a DSP reset does not clear it, and the bridge does not restore it at exit). The tool put back 02, as designed. GUESS / open: a later mono program that never writes 0Eh would play on a card still in stereo. Candidate fix (not made): the bridge restores 0Eh to its value at the session start when it exits.

### F.22 Incident: Ctrl-C during the stereo tone stage left the card playing (2026-12-14 about 05:57Z, boot 00:13:02)

- **What happened:** the owner pressed Ctrl-C during `it8888ctl_dev.exe sb-step-test 7 mode=autoinit via=port session=1 stereo=1 seconds=18` (built 00:52). The card kept playing tones; the PC did not freeze. The project assistant had them run only `state` / `safety` (cached driver data, no bus access).
- **Why:** it8888ctl had no console control handler, so the process died in the play loop. Undone:
  - no DAh, so the card stayed in 1Ch auto-init and kept asking;
  - no wait for its last block-end IRQ, and no FINISH: the IT8888 channel stayed armed in auto-init and live, serving DREQ;
  - no restore of mixer 0Eh: it stays stereo until the card's power-off. The index is 82h.
  - The last card access was almost certainly a read: the loop only reads 8225/822E; refills are host memory.
- **Driver build 2 at the handle close** (EvtFileCleanup, IT8888_SAFE_CLOSE):
  - No hardware access. It records ABANDONED (channel, flags, pid) and releases owner / ArmedBy.
  - It keeps the DMA buffer. It refuses DDMA_ARM, DMA_FREE and DMA_ALLOC until DDMA_FINISH / CLEAR / PANIC_RESET or a driver restart.
  - So the card looped the ring's last 32 KB (about 1.5 s) with the channel serving it. That's the same steady state as a bridge session mid-transfer.
- **Recovery chosen (proven policy, nothing sent to the card):** full shutdown (`shutdown /s /t 0`), wall power-off 30 s, power on.
  - Not chosen: rerunning stage 2/7. Their preflight config reads would be config cycles during a live transfer (unproven; the bridge never does that between arm and exit). The arm would be refused as ABANDONED anyway.
  - The DSP reset onto a live auto-init is proven (apogee=stop, stage 7 no-IRQ stop, game resets on the ring), but no tool command does only that plus a finish.
- **Stereo tone test after the recovery (01:13, twice):** stage 2 cardoff=1 gave 3.01. Then stage 7 stereo=1 ran 18 s twice, each with 763 card IRQs, 0 timed and health OK. audiocap lr=1 showed L only 440, R only 660, then both, in the right order, with about 70-80 dB separation. Safety: 7362 accesses, slowest 19 us, rule 6 clean.
  - **"6 card writes while the ring was armed, 1 of them right after another card write":** the pair is the 48h's last byte (01h to 822C) followed directly by sbst_mix_prime's 8224 = 82. Stereo turned on read-after-write only after the 48h bytes, and mix_prime writes without a read before it.
  - So it was a real back-to-back card write on the armed, live ring, but before 1Ch, while the card was not asking yet. The same pair has always existed in stage 7 mono, uncounted. The bridge does a read after every write.
  - Fixed in source: in stereo the read-after-write now starts before 48h.
- **Fix (source, not built):** it8888ctl `sbst_ctrl`, a console control handler for sb-step-test stages 4-7.
  - Ctrl-C and Ctrl-Break only set a flag (no I/O on the handler's thread) and print "stopping"; a second press prints "still stopping, wait".
  - The stage 7 session and ring loops end at their next pass and run the normal stop: DAh, or the stereo=2 reset; block-end IRQ, read, FINISH, 0Eh restore, health.
  - The segment loops make the current segment the last one (DAh, finish). Stages 4-6 end on their own within a block.
  - For a window close, logoff or shutdown, the handler waits up to 4.5 s for the stage to end.
- **Same exposure in DOSBox-X / the bridge (reported, not changed):**
  - Closing the DOSBox-X window: SDL_QUIT, then the normal exit functions run ISA8888_ShutDown, i.e. the ring exit and finish. Proven every run tonight.
  - CTRL_CLOSE / CTRL_BREAK on its console: sdlmain raise(SIGTERM). Probably the same path via exit/atexit (`isa8888_atexit` stops the bridge), but not verified.
  - Ctrl-C on DOSBox-X's own console is passed to the default handler: an immediate kill, the same exposure as tonight.
  - A kill (Task Manager, taskkill /f): the same exposure; nothing can run.
  - Ctrl-C in the PowerShell window running dev_sb / dev_gus_doom stops the script, not DOSBox-X: Start-Process plus WaitForExit, so the game keeps running and is closed normally. But the script's restore of the game config file is then skipped.

### F.23 Second Reality "SB Pro stereo": black screen (2026-12-14 01:36:02); bridge fixes, source + unit tests only, NOT built

- **Card run:** Second Reality's menu offers only SB Pro stereo, GUS or SB mono, with no rate choice. SB Pro stereo was picked.
  - Detection as on SB 2.0: seven 14h 04 00 at 40h 83.
  - Then mixer reset, 0Eh = 22, DSP reset, D1h, 40h E7 (40000 bytes/s, 20000 Hz a side), 48h E8 FD, 91h (high-speed single cycle, 65001 bytes), with the guest's channel masked.
  - No guest IRQ came after the 91h (7 in all, the probes), 0 timed, about 3 mixer 82h polls for it. The game was still waiting at the Esc 36 s later. Exit clean, all safety checks pass.
- **Cause 1 (proven in the simulator):** ses_card_bytes stops the clock at a single cycle's end, so the timed fallback (`k >= bc + late`) could never fire for a single cycle.
  - Any single-cycle end whose card IRQ was not seen waited forever. With the simulated card not running 91h, the bridge gave 0 IRQs in 5 s, the same signature as the card log.
  - Fix: the timed check uses the clock without that stop.
  - Test: card never raises → 3 timed IRQs, about 1634 ms after each 91h.
- **Cause 2 (proven from source):** 90h/91h set `dsp_highspeed`, which stopped DSP parsing until a DSP reset. Second Reality sends 91h again at each IRQ, so the second 91h would have started nothing on the bridge's side.
  - Real DSP: a high-speed single cycle ends at its block end. The PicoGUS (v4.1.1 sbdsp.cpp) never locks commands out.
  - Fix: the latch clears when a single-cycle transfer ends; 90h keeps it until a reset.
- **Not explained:** why the card's own IRQ for the 91h was not seen. Only about 3 polls were logged for it, which suggests the bridge's clock did not reach the end window.
  - GUESS candidates: the clock not started for that transfer, or the card not running the 91h stereo transfer.
  - Firmware v4.1.1: 91h = start_pcm_dma(0, block); stereo 65001 → 32500 frames, so the card IRQ comes at 65000 bytes.
  - With fix 1 the game gets timed IRQs even then. The next card run's log will tell (timed vs card counts).
- **Simulator:** the sim card now runs 90h/91h like 1Ch/14h with the 48h length. Before, it ignored them, so no unit test covered Doom's 90h or this path.
  - New test `sc_hs_run`: the card-log sequence (7 probes with the mid-transfer reset, 0Eh = 22, 40h E7, 48h E8 FD, 91h; masked, unmasked 40 ms later; the game's 0Eh = 22 at +86 ms; 91h again at each IRQ). Results: IRQs at 1627 ms, 3 in 5 s, 0 timed. The no-card-IRQ variant gives 3 timed.
- **Ring at 40000 bytes/s:** a 32768-byte ring is 0.82 s. The feed runs every tick with a 40 ms lead (about 1600 bytes), and the guest's 4096-byte buffer is a 102 ms lap. No other limit found in source. The card firmware takes any time constant.
- **sb mixer 0e restore** (new setting, DOSBox-X default true): at exit, after the finish (channel finished, `armed` 0), with the card idle, if the game set 0Eh bit 1.
  - Writes 2x4 = 0E, read base+0; 2x5 = (the game's last 0Eh with bit 1 cleared), read; 2x4 = 82, read. The existing acknowledge read stays last.
  - This is the tool's stereo restore pattern (3 clean runs 2026-12-14).
  - Deviation from "the session-start value": the bridge never reads 0Eh, and a read at arm time would add card accesses next to the arm. Mono (bit 1 clear) is the power-on value.
  - Test: stereo game → 0E/20/82, each followed by a read; mono game → nothing; exit clean, no violations.
- **Unit tests:** `test_bridge.exe` and `test_bridge.exe steer` both exit 0, "all passed". The stall limit-case lines are printed only, as before.
- **Mirrored** to dosbox-x\src\hardware (cmp identical). Not built.
- **Late card IRQ after a timed end (added before the build):** the timed end sets `stale`, so the card's own IRQ for that block, seen later, is acknowledged and not raised to the guest (no double IRQ).
  - `ses_start` used to clear `stale`. A late card IRQ arriving after the next 91h would then have been taken as that transfer's end.
  - Now `stale` carries over to the next transfer: the first card IRQ seen there is consumed, and that transfer ends by time (about 8 ms after the clock's end) if the card's own IRQ is consumed that way.
  - Test `sc_hs_run(40, 2)`, card IRQ 30 ms late: 3 guest IRQs in 5 s, each about 1634 ms after its 91h, 3 timed, no double.
- **Per-transfer line (first 20 transfers), printed when a transfer ends** (raised end, DSP reset, replaced by a new start, DOSBox-X exit):
  - clock started or NEVER started; card bytes reached of n; mixer 82h polls in that transfer; card IRQs and timed count;
  - guest channel masked at the start and whether it was unmasked later;
  - whether the guest's 8237 count moved. This is DOSBox-X's emulated 8237 through the host callback: no card or driver read.
- Unit tests after these: both modes exit 0, "all passed".
- **Card run 01:55:58 on the 01:55:07 exe: stereo music works.** Owner: "stereo is working now".
  - Transfers 8-20 are 91h at 40000 Hz, 65001 bytes, each ending by the card's IRQ (1 card, 0 timed). The ends are about 1633 ms apart.
  - 2-5 mixer 82h polls per transfer, the clock started for each, and the guest's 8237 count moved. The game re-sent 48h E8 FD + 91h at each IRQ, and all were parsed.
  - Exit clean: "mixer 0Eh back to 20". Rule 6: checked 77, all 0. Slowest access 20 us. Speed 99%.
- **The 01:36 "mystery" resolved from the counts (inference, not a proof):** the 01:36 run's 7 guest IRQs are 6 detection probes (transfer 4 ended by its reset) plus transfer 8's 91h end.
  - That matches 01:55, where the 91h IRQ came at about 1.63 s with 3 polls.
  - So the card's IRQ WAS seen at 01:36. The black screen was cause 2 alone: the next 91h was swallowed by the high-speed latch.
  - The sparse poll count is normal: the bridge polls only near the expected end.
- testkit NOTE text updated: 90h latches until a reset; 91h takes commands again at its end.
- **The assistant's guess, "the clock stopping at the end kept the poll window from opening": REFUTED from source.**
  - The stop (ses_card_bytes caps the clock at s0b + n) happens AT the end. The poll window opens at n - win, before it, so the capped clock still reaches it.
  - Fix 1 changed only the timed check (`kt`), not the poll condition.
  - The 01:55 run shows the same 2-5 polls per transfer, and every 91h end is seen from the card. The 01:36 transfer 8 had 3 polls.
  - The guest IRQ count (6 probes + 1) says its end was seen too (inference).
  - So the only change that made the game run is fix 2, the high-speed latch.
- testkit: sbpro-picogus TestedDsp + 91, TestedRates + 40000, TestedModes + 'hs-single-stereo'.
  - secondreality.psd1 gets `StepsByCard` ('sbpro-picogus': choose SB Pro stereo; the menu has only SB Pro stereo / GUS / SB mono, no rate). testkit.ps1 uses `StepsByCard[$Card.Name]` when present.
  - The NOTE text is fixed. Parse checks 0 errors; the profiles load.

### F.24 SB16 plan (2026-12-14, source reading only, nothing changed)

**Firmware, PicoGUS v4.1.1 sbdsp.cpp (proven from source):**
- **Commands in every SB type.** All commands exist in every type; SB type 6 changes only E1h (4.05) and the speaker default.
  - Bxh/Cxh (cmd, mode, len lo, len hi): 16-bit = high nibble B; auto-init = bit 2; mode bit 4 = signed, bit 5 = stereo; bit 3 = ADC.
  - ADC is a fake IRQ with no DMA, so recording never touches the bus.
  - len = transfers - 1 (16-bit: words). Stereo frames = (len+1)/2. A 1-sample stereo transfer is forced to mono.
  - 41h/42h set the rate, high byte first.
- **ONE DMA channel for both widths.** `sbdsp_set_dma(dma)`; mixer 81h = `1 << dma` for dma < 4 ("8-bit DMA channel only").
  - 16-bit data goes over the same 8-bit channel, 2 bytes per mono frame and 4 per stereo frame (`dma_bytes_per_frame`, DMA_Multi_Start_Write).
  - So on the card a 16-bit transfer is DREQ1/DACK1 byte cycles. This matches the sb16 profile's BLASTER H1.
- **IRQ.** 16-bit end → `irq_16_pending`: 82h bit 1, acknowledged by reading 2xFh. 8-bit end → bit 0, 2xEh. Mixer 80h writes are ignored.
- **Pause and continue.** D5h/D6h/D9h exist (16-bit pause, continue, exit auto-init) next to D0h/D4h/DAh.

**IT8888 and driver:**
- A 16-bit ISA channel (5-7) cannot be used: the driver allows unmasking only channels 1 and 3 (IT8888_SAFE_CHANNEL_ALLOW, rule 3). The PicoGUS has no DREQ5-7 anyway.
- No 16-bit DDMA is needed: the card moves 16-bit data as byte cycles on channel 1, and the ring is bytes. The bridge only has to copy the guest's buffer byte for byte.

**Bridge today (isa8888_bridge.c):**
- Bxh: warn "16-bit SB16 DMA (DSP Bxh) is not supported yet" and return, so a game using it gets no transfer and no IRQ.
- Cxh: sb_start with n = len + 1 bytes and rate = 41h value × 2 for stereo. That's right for 8-bit (bytes/s), but untested in the ring. `z->cmd8` is 0 for Cxh, so the pre-SB16 stereo model is off, which is correct.
- 41h/42h: sb16_rate is recorded.
- The guest's DOSBox-X channel must be 8-bit: dma_state_ok refuses `is16`. With BLASTER H1 the guest programs channel 1 for 16-bit too. That's what a real SB16 with HDMA = DMA does, and DOSBox-X's 8237 handles it.
- Missing for 16-bit:
  - (a) Bxh: n = (len+1) × 2 bytes; byte rate = rate × 2 × (stereo ? 2 : 1).
  - (b) The IRQ end: poll 82h bit 1, not bit 0.
  - (c) Acknowledge by reading 2xFh: the bridge's self-ack, the guest's 2xFh read, the exit ack and the stale handling all use 2xEh today.
  - (d) The exit: D9h in place of DAh for 16-bit auto-init. D5h/D6h pause and continue map to ses_pause.
  - (e) A firmware rate model for 41h (rateratio from sample_rate, not a time constant). ses_set_rate needs a 41h path.
  - (f) testkit HOLD names (Bxh/Cxh modes).

**Programs (GUESS where marked):**
- Duke3D and ROTT, Apogee Sound System BlasterType 6 = SB16: 16-bit, likely B6h auto-init, plus 41h. NumBits 16 in their cfg; sb_games.ps1 would need a -Sb16 profile.
- Doom (DMX): with T6 in BLASTER, DMX uses SB16 commands. GUESS: 8-bit C6h or 16-bit B6h; the DSP log will say.
- ST3 3.21: no SB16 driver (SB / SB Pro / GUS). It would run as SB Pro on an SB16 card. GUESS.
- Second Reality: no SB16 entry.

**Test order (tool stage first, as for stereo):**
1. Card set to SB type 6 by pgus_set_sb_mode_safe.ps1 -SbType 6 (an owner step, after setup). Check E1h = 4.05 with the tool.
2. Tool stage: 41h rate, C6h 8-bit auto-init mono over the ring. Check 82h bit 0, 2xEh, IRQ cadence, recording.
3. Tool stage: B6h 16-bit mono (mode 10h signed). Check 82h bit 1, the 2xFh ack, D9h exit, a 2-byte frame cadence and recording.
4. Tool stage: B6h stereo (mode 30h), then C6h stereo.
5. Bridge (a)-(e) with sim support (the sim card gets Bxh/Cxh/41h/2xFh) and unit tests, then a DOSBox-X build.
6. Card runs: Doom (T6), then Duke3D BlasterType 6 16-bit, then ROTT.

**Open questions:**
- Does the owner want SB type 6 on the card? It changes E1h for every later program until it's set back.
- Does any program here use 16-bit single cycle (B0h-B3h) or 2xFh-only acknowledges?
- Does DOSBox-X keep its own SB16 HDMA when BLASTER says H1? The bridge reads the guest's 8237 channel the game programs, so H1 must be what the game believes.
- 16-bit at 44100 stereo = 176400 bytes/s, 4.4× tonight's 40000. The ring's 40 ms lead is 7 KB, inside 32768, but the card's per-byte DMA cycles on the IT8888 at that rate are untested: start at 22050 mono.

### F.22 addendum: Ctrl-C handler proven on the card (2026-12-14 01:58:30, tool built 01:29)
- Owner run: `it8888ctl_dev.exe sb-step-test 7 mode=autoinit via=port session=1 seconds=18`, with Ctrl-C at about 6.3 s.
- The tool printed "Ctrl-C: stopping the card the normal way…" and stopped the card the normal way, with no runaway tone (the 05:58 incident was a kill mid-play):
  - DAh exit, then the block-end IRQ 120.9 ms later (82h = 71);
  - throw-away config read, then DDMA_FINISH (retries 0);
  - 822E acknowledge, then D3h.
- Then "the play loop was cut short; the stop above ran as usual".
- Before the stop: 34 card IRQs, 0 timed; card writes during the transfer 1 (DAh, expected); health OK (3 config reads); "stage 7 done, no freeze".
- After: `state`: owned no, armed no, abandoned no (total 0), refused 0. `safety`: rule 6 checked 88, all 0; slowest access 20 us; never stopped.
- Block period 184.4884 ms vs 184.3218 expected at A6 mono (+904 ppm over 33 periods).

### F.25 SB16 implementation (2026-12-14, source + unit tests, NOT YET RUN ON THE CARD)

**Tool (it8888ctl.c, backup scratchpad tool_before_stereo\it8888ctl.c.before_sb16): `sb-step-test 7 mode=autoinit session=1 sb16=1|2|3|4`.**
- The options:
  - 1: C6h mode 00h, 8-bit unsigned mono.
  - 2: B6h mode 10h, 16-bit signed mono.
  - 3: C6h mode 20h, 8-bit unsigned stereo.
  - 4: B6h mode 30h, 16-bit signed stereo.
- 41h rate, default 22050 Hz (4000..22050). bytes= is the block in bytes, default 2048, whole frames. The clock runs at rate × bytes a frame.
- **Refuses after E1h unless it answers 4.xx:** "Set SB type 6 first", before anything is armed.
- Startup: D1h, 41h hi lo (in place of 40h tc). Arm the ring as in stereo=1. Read-after-write from the start command on. Mixer prime, then cmd, mode, len lo, len hi (len = bytes/(2 for 16-bit) - 1).
- IRQ: 82h bit 0 (8-bit) or bit 1 (16-bit). Acknowledge by reading 2xEh or 2xFh, in the session loop and the stop.
- Exit: DAh, or D9h for 16-bit. The same stop path and Ctrl-C handling as stage 7.
- Generator: half-scale square wave. 16-bit little-endian, left first; stereo uses the 9 s L/R/both cycle.
- Syntax-checked (cl /Zs, 0 warnings).

**Bridge (isa8888_bridge.c/.h; backups steer_before\*.before_sb16), everything behind the command path.**
- `ses.w16` is set only by a Bxh start. SB 2.0/Pro transfers keep w16 = 0, so bit 0, 2xEh and DAh are unchanged.
- **Bxh:** n = (len+1) × 2 bytes; rate = 41h × 2 × (stereo ? 2 : 1). Session ring only (otherwise a warning). Recording (bit 3) is refused.
- **Cxh:** as before. z->div is now 1 for SB16 commands (an earlier 40h no longer divides the 41h rate).
- **Ack and exit for 16-bit:** `ses_ibit` and `ses_ackport` give 82h bit 1 and 2xFh. These are used in the poll, the stale/self-ack reads, the exit wait, D9h at exit and the final acknowledge. The guest's 2xFh read is the acknowledge for a 16-bit transfer, self-acked locally as FFh.
- D5h/D6h map to pause/continue. D9h is treated like DAh.
- 40h clears the 41h rate (firmware: 40h sets sample_rate = 0).
- 41h/42h arm the ring as a first 40h does, when the ring is not yet armed.
- **Clock model for 41h:** rateratio = (sr << 12) / 44100 (sbdsp.cpp). At 22050 and 11025 that's exact (0 ppm). Not measured.
- New stat `sb16_w16_starts`.

**Simulator:** the sim card runs 41h/42h, Bxh/Cxh (3 arguments, 16-bit, stereo), D9h, D5h/D6h. A 16-bit IRQ shows in 82h bit 1 and is cleared only by 2xFh.

**Unit tests `test_sb16`** (41h 22050, 2048-byte blocks, 8192-byte looping guest buffer, 3 s):
- C6 mono: 33 IRQs. B6 mono: 65 IRQs, 65 reads of 2xFh. C6 stereo: 65 IRQs. B6 stereo: 130 IRQs.
- For each: every IRQ from the card, 0 timed, 0 back-to-back writes, 2000 of 2000 bytes of the card's stream equal to the guest's data, clean exit.
- `test_bridge.exe` and `test_bridge.exe steer`: exit 0, "all passed". The stall limit-case lines are printed only (8 and 7), as before.

**Scripts:**
- sb_games.ps1 `-Sb16`: Duke BlasterType 6, NumBits 16, BlasterDma16 1; ROTT SBType 6, NumBits 16, SBDma16 1; with -Stereo also NumChannels 2. GUESS: type 6 = SB16 in the Apogee numbering.
- dev_sb.ps1 sets it by itself when the card profile has SbType 6.
- testkit:
  - On a Draft card an empty TestedExits or TestedRates list now gives HOLD, not PASS.
  - New HOLDs for 'sb16-8bit' and 'sb16-16bit' transfers.
  - sb16-picogus keeps every Tested list empty.
- Checked on the 01:55 log: sbpro is unchanged; sb16 shows only HOLDs.
- Parse checks: 0 errors.

### F.26 DOSBox-X Ctrl-C / console close: proposal only (not implemented)

**Today (gui/sdlmain.cpp:488-501):**
- `ConsoleEventHandler` turns CLOSE, LOGOFF, SHUTDOWN and BREAK into `raise(SIGTERM)`. No SIGTERM handler is installed, so the CRT default ends the process at once.
- CTRL_C returns FALSE, so the default handler ends the process too.
- Neither runs the section destroy or (GUESS: _exit/ExitProcess paths) the bridge's atexit. The ring stays armed, the driver marks it ABANDONED at handle close, and the card keeps asking.

**Smallest fix, in isa8888.cpp only (our file):**
- At bridge init, install a second `SetConsoleCtrlHandler`. It is installed after DOSBox-X's, so it runs first.
- The handler sets a flag and pushes an `SDL_QUIT` event (SDL_PushEvent is thread-safe). That is the same as closing the window, the normal shutdown that stops the bridge (ring exit, finish).
- For C and BREAK, return TRUE: no kill, the quit runs.
- For CLOSE, LOGOFF and SHUTDOWN, wait up to 4.5 s on an event that the bridge's stop sets, then return TRUE. Windows ends the process after about 5 s.
- A second Ctrl-C only prints "still stopping". This is the same shape as the tool's handler, which was proven at 01:58.
- **Builds** (no dosbox-x, it8888ctl or audiocap running):
  - Tool it8888ctl.exe and it8888ctl_dev.exe at 02:10:18; exe and pdb copied to dist\Debug_x64 (identical).
  - DOSBox-X at 02:10:54 (25,563,136 bytes, exit 0).
  - Strings checked: the new code is in all three.
  - Driver dist md5 unchanged (sys 6FE9F4C0, cat 211542D9, public.h C37FD891).

### F.27 SB type 6 and sb16=1 on the card (2026-12-14)

**Type switch** (boot 02:12:18): `pgus_set_sb_mode_safe.ps1 -SbType 6` -WhatIf, -CheckOnly (type was 4), -WriteOnly (31h = 6, E1h save, 2 s quiet). Then a wall power-off.

**Boot 02:14:08:**
- dev_sb_setup: clean (alive 0.015 ms; ASPM was 3, set to 0).
- dma-alloc-low 65536 at 0xFF0000; state clean.
- **Stage 2: DSP 4.05 (SB16)**, health OK.

**sb16=1 (02:15:03, log sb-step-7-20261214-021503.log):**
- Sequence: D1h; 41h 56 22; the ring armed; mixer prime; C6h 00 FF 07.
- 10 s played: 107 card IRQs, 0 timed, 380 polls, longest gap 107.2 ms.
- Block 92.8849 ms measured vs 92.8798 expected: the card about 55 ppm slow. The 41h model (sr<<12)/44100 is exact at 22050, so the residual is the card's crystal (GUESS).
- DAh: block-end IRQ 88.8 ms later; FINISH retries 0; health OK. Card writes while asking: 1 (DAh).
- Safety: rule 6 checked 31, all 0; slowest 13 us.

**"1 of them right after another card write" was a counter artefact of the tool, not a bus pair:**
- From the log: 822C = 22 (the 41h rate's low byte), then `rule 6: guard read 822C = 7F` (a real card read through IOCTL_IT8888_PORT_READ), then config and DDMA, then 8224 = 82 (the mixer prime).
- The card was not asking: before C6h, ring live but the card idle.
- r6_guard did not clear `sbst_lastw` (only sbst_in did), so the prime counted as a back-to-back pair.
- It is not the pre-fix stereo pair. That one was 01h then 8224 = 82 with no read at all in between, on the same armed ring.
- stereo=1/2 never showed it: their first write after read-after-write is on is 48h, sent by sbst_dsp_write, which reads 822C first.
- **Fix:** r6_guard clears `sbst_lastw` after a good guard read. Tool rebuilt 02:16:17/18 (dev and dist exe).
- **sb16=2 path, read through:** the start (prime, B6h 10 FF 03) has a 822C read before every DSP write. Polls are reads of 8225. Acks are reads of 822F. Fills are host memory. Stop: D9h (read first), 82h reads, the 822F ack, FINISH, the 822F ack, D3h with read-after-write off. No other spot of this kind.

**sb16-picogus Tested lists:**
- DSP 41, C6, D1, DA, E1; rate 22050; mode 'sb16-8bit'.
- Exits left empty: no bridge run yet.

**sb16=2 (02:17:28 and 02:19:20): bus clean, sound glitchy. Two tool bugs, fixed, tool rebuilt 02:21:26/27:**
- **Refill bug (proven from source and from sb16_2.wav):**
  - In session mode the ring was refilled only at each card block IRQ, 40 ms (lead) ahead.
  - With lead < block, the card read the rest of each block before it was written and played the ring's previous lap there.
  - The wav (zero-crossing periods) shows, from 3.49 s, a 46.4 ms cycle: about 38 ms of the right tone, then about 6-8 ms of the other tone. That is 283 of 2048 bytes stale at 44100 bytes/s (lead 1765).
- **It affects every session=1 stage-7 run whose lead was under the block:** 2048-byte blocks at 11111 (01:58), 22050 (sb16=1) and 44100 (sb16=2).
  - It did not affect stereo=1/2: 512-byte blocks, lead about 870.
  - IRQ counts, timed ends, block periods, stop paths and safety results are unaffected, because the card reads at its own pace; only the sound content was wrong.
  - Any "it sounded fine" or tone-mixing judgement from those mono runs is void.
- **Fix:** the session loop also refills whenever position + lead passes the written end by 256 bytes. The position is clamped to the next block end, and writes only go from the written end, which is at least lead − 256 ahead of the card. Host memory only, no bus access.
- **Counter bug:** the "1 back-to-back" pair was the ring arm's 8237 mode write 839Bh = 59 (the IT8888, not the card), then 8224 = 82, with the guard read of 822C in between. The earlier explanation at 02:16 was wrong. Fix: only 8220-822F count.
- **Bridge:** it refills every tick from the clock position, so it doesn't have this bug. test_sb16 checks the bytes the sim card reads against the ideal stream (2000 of 2000 match at 2 and 4 bytes per frame), so a byte-vs-frame position error would show there.

**sb16=2 with the 02:21 tool (02:22:21, log sb-step-7-20261214-022221.log): PASS, sound clean.**
- 215 card IRQs (82h bit 1, acked at 822F), 0 timed, 1075 refills.
- Block 46.4364 ms vs 46.4399 expected; longest gap 48.5 ms.
- D9h: block-end IRQ 45.8 ms later. FINISH retries 0. Health OK.
- Counter "0 of them right after another card write"; card writes while asking 1 (D9h).
- Safety: 64 checked, all 0; 4213 accesses, slowest 16 us.
- **sb16_2b.wav:** about -12.4 dBFS RMS, steady. Clean alternation of 660 and 440 each second, the other tone about 23.5 dB under.
  - The residual is the other tone inside each audiocap 1-second window, since the recording started out of step with the tone switches (GUESS). It is the same in every second, with no block-rate pattern.
  - Then a fade to silence after the stop.
- sb16-picogus: TestedDsp + B6, D9; TestedModes + 'sb16-16bit'.

**sb16=3 (02:23:27, C6h mode 20h, 8-bit stereo) and sb16=4 (02:24:07, B6h mode 30h, 16-bit stereo), 10 s each: PASS, sound right.**
- **sb16=3:** 215 card IRQs, 0 timed. Block 46.4384 vs 46.4399 ms. DAh: block-end IRQ 13.5 ms later. 0 back-to-back; 1 write while asking.
- **sb16=4:** 430 card IRQs, 0 timed, 3345 refills. Block 23.2191 vs 23.2200 ms (88200 bytes/s). D9h: the pending IRQ was the last. 0 back-to-back; 1 write while asking.
- Both: FINISH retries 0, health OK. Safety after sb16=4: 86 checked, all 0; 7493 accesses, slowest 20 us (port read 822E; under the 20 ms limit by three orders of magnitude).
- **audiocap lr=1, both runs:** 3 s L only 440, 3 s R only 660, 3 s both, then L only 440 again until the stop.
  - The silent side sits about 69 dB under, with no swap.
  - Mid-second rows mix two segments, as expected.
- **sb16=3, seconds 1-3:** R decays from -25.8 to -55 dBFS at about 20-23 Hz while L plays alone.
  - GUESS: a DC step at the start, settling through the line-in coupling, like the 18-20 Hz fade after every stop.
  - It is not in sb16=4. Not a sample or channel error.
- All four SB16 formats now work on the card through the tool. Still to do: sb16=1 rerun with a recording (the 02:15 sound had the refill bug), and the bridge in a game (exits stay empty).

**Doom through the bridge on the SB16 card (owner run 02:26:13, dev_sb, the sb16 profile): PASS on the bus side.**
- DMX on DSP 4.05: E1h, F2h x2, then 41h 2B 11 (11025 Hz), then C6h mode 20h (8-bit unsigned stereo), 256-sample blocks. The bridge took it as 22050 bytes/s.
- This is the first SB16 command path through the bridge on the card. 4843 card IRQs over 56 s, 2 timed; clock steer +41 ppm.
- 0 back-to-back, 0 bridge writes during a transfer, 0 refused DDMA calls.
- Exit: the game's DSP reset, then "card idle … finish". Driver checks 94, all 0; slowest 20 us. Speed 99%.
- The game wrote mixer 0Eh = 20 at quit, bit 1 clear, so there was nothing to restore.
- Testkit HOLDs were F2h and the 'card idle' exit. Both are now in the sb16 profile from this run.
- Owner (07:27): "i heard sfx and music" (SB16 8-bit stereo effects plus the card's OPL music).
- Not yet run through the bridge: 16-bit (Bxh). Duke3D/ROTT -Sb16 would be next.
- **The 2 timed ends (from the log and source):**
  - Doom's transfer had 1239905 bytes / 256 = 4843 block ends, and the guest got 4843 IRQs in that transfer (4841 card + 2 timed). The total of 4845 adds the 2 F2h IRQs.
  - So there was exactly one guest IRQ per block: no double and no lost IRQ.
  - A timed end is raised when no card IRQ is seen by 5 ms (110 bytes at 22050 bytes/s) past the block end. It sets `stale`, and the card's late IRQ is then consumed by an ack read.
  - Likely cause (GUESS): the bridge doesn't poll mixer 82h while the guest hasn't yet acked the previous IRQ. A late DMX ack at 11.6 ms blocks can hold the poll past 5 ms. The 1059 "seen after a held poll" and the late range up to +252 bytes fit this.
  - Proposal: keep 5 ms. A larger window for small blocks would only delay the guest's IRQ when the card's really is lost, and 2 in 4843 (0.04%) is harmless. No change made.
- **Arm log text:** after an SB16 41h/42h rate it now reads "after the guest's SB16 rate (41h 11025 Hz)". The 40h text is unchanged. This needs the next DOSBox-X build.
  - Change: new field `ses_arm_by`, set where ses_arm_due is set.
  - Backup: scratchpad steer_before\isa8888_bridge.c.before_armtext.
  - Unit tests (host only, scratchpad exe): default and steer both "all passed", exit 0.

**Duke3D as SB16 16-bit mono through the bridge (owner run 02:28:02, log isa8888-20261214-022916.log): PASS, "heard music and sfx".**
- This is the first Bxh through the bridge on the card. Sequence: E1h; 41h/42h 2A F8 (11000 Hz); D1h; B6h 10 FF 00 (16-bit signed mono, 512-byte blocks, 22000 bytes/s).
- 2485 card IRQs, 0 timed. At quit: D5h pause, then D3h, then the game's reset; exit card idle.
- 0 back-to-back, 0 bridge writes during a transfer, 0 refused DDMA calls. Driver checks 102, all 0; slowest 20 us. Speed 99%.
- Clock: the SB16 rate model gave "firmware -664 ppm against the nominal": (11000<<12)/44100 = 1021, which is 10992.7 Hz. Residual steering -13 ppm, so the 41h model is right on the card.
- Duke writes SB16 mixer 32h/33h (master volume, E8/D8). The bridge passes these through.
- **Pass check:**
  - The FAILs (1Ch/40h/48h expected) were the SB 2.0 expectations.
  - New `ExpectDspByCard` (testkit.ps1): duke3d on sb16-picogus expects 41, B6, D1. rott gets the same (a GUESS, not run yet).
  - sb16-picogus TestedDsp + 42, D0, D3, D5; TestedRates + 22000.
  - The pass check rerun on the saved log gives all PASS.
- **Owner note:** the music vs sound-effects level imbalance seen earlier on SB 2.0/SB Pro is still there on SB16. "mostly all soundblasters"; not known whether GUS had it. Open item, not investigated.

**ROTT as SB16 16-bit mono (owner run 02:33:10): PASS, all pass checks.** B6h 10 FF 00 at 22000 bytes/s; 1469 card IRQs, 0 timed; steering -9 ppm; exit card idle. The ExpectDspByCard GUESS for ROTT (41, B6, D1) held.

**Duke3D -Stereo as SB16 16-bit stereo (owner run 02:30:38, log isa8888-20261214-023145.log): bus clean, but 854 of 2268 guest IRQs came from time.**
- Sequence: B6h 30 FF 01, so 512 samples = 256 frames = 1024 bytes, at 44000 bytes/s (actually 43971): 23.29 ms, the same period as mono. The block size and rate are right:
  - The tool's sb16=4 used FF 03 and got 2048 bytes at 23.22 ms (88200 bytes/s), the same rule.
  - Fresh card IRQs agree with the clock (-75..+80 bytes). A 2x error would show as a 100% offset, not this.
- Counts: 1410 seen + 854 timed + 4 merged = 2268 guest IRQs. The clock gives 2327712 / 1024 = 2273 block ends.
- The guest's ack port is right: Duke reads 2xFh in 16-bit, same as mono, which had 0 timed.
- Mixer 82h polls per guest IRQ: 1.9 here, 3.0 in mono. The bridge does not poll while the guest has not yet acked its last IRQ, so the guest's acks were much later here.
- **Cause (GUESS, consistent with all counts):** Duke mixes the next buffer inside its IRQ handler. In stereo 16-bit at fixed 30000 cycles that work outlasts the 23.3 ms block. Then:
  - The card's next IRQ falls into the same 82h bit-1 flag while the poll is held.
  - The bridge raises it from time at block end + 5 ms (a timed end, with stale).
  - The guest's late 2xFh read clears the flag.
  - The guest then re-enters the handler at once, and the next block is late again.
  - Real SB16 hardware would merge the two IRQs into one and the game would lose one. The bridge's timed raise gives the game every block on time, so the bridge behaves as designed.
- The alt-tab (Line In level) may have added host stalls, but cannot explain 38% (GUESS).
- **Test:** rerun with more CPU and no alt-tab: `run_test.ps1 -Program duke3d -Card sb16-picogus -Stereo -DspLog 60 -Cycles 60000`. If the cause is right, timed drops to about 0.
- **Possible bridge change, not made:** clear `stale` when the guest's own 2xFh read reaches the card more than 2 ms after the timed block's end (that read cleared any late card IRQ for it). That only matters when the late IRQ is pending; the current code already resets `stale` at the next poll.
- 44000 is NOT added to TestedRates until the rerun.
- **Owner (07:34):** the music vs effects level mismatch is still there in SB16 mode. The Windows Line In level was at 55, now 100; this only changes recordings and monitoring.

**Duke3D -Stereo reruns, no alt-tab, speakers direct (owner, "sounded fine (except levels mismatch)"):**
- 02:36:03, 30000 cycles: 2531 card IRQs, 0 timed; 7572 polls (3.0 per IRQ); steering +12 ppm; all PASS but the 44000 HOLD. The game's volume menu wrote mixer 32h/33h A8..F8; passed through.
- 02:38:01, 60000 cycles: 1356 card IRQs, 0 timed; 3.1 polls per IRQ; steering -20 ppm.
- **My guess of a CPU-bound handler at 30000 cycles is REFUTED:** the same cycles without the alt-tab gave 0 timed.
  - The 854 timed ends at 02:30 came with the alt-tab, while the person changed the Windows Line In level. The guest's acks were late then (1.9 polls per IRQ).
  - GUESS: DOSBox-X ran unfocused at lower priority or was stalled by the dialog. No bridge or card fault; the timed fallback kept the game going.
- sb16-picogus TestedRates + 44000. All SB16 transfer kinds the games use (8-bit stereo Doom, 16-bit mono and stereo Duke, 16-bit mono ROTT) now pass on the card through the bridge.

**Correction (02:40):** the coordinator's view that "the alt-tab can't explain 854" and my CPU-load guess were both wrong. The 02:36 rerun at the same 30000 cycles without alt-tab had 0 timed. sb16-picogus TestedRates now has 44000 (16-bit stereo through the bridge). Draft is set to $false on sb16-picogus and sbpro-picogus: every Tested list is non-empty, so anything outside the lists still HOLDs.

**DOSBox-X when its window loses focus (this build, src/gui/sdlmain.cpp, read only):**
- SDL_WINDOWEVENT_FOCUS_LOST calls SetPriority(sdl.priority.nofocus). The [sdl] `priority` default is "higher,normal", so the process class drops from HIGH to NORMAL while unfocused. sb-doom.conf does not set priority.
- `background throttle` (default true) halves cycles only with auto-adjusted cycles. The card runs use fixed cycles, so they are unaffected. Pause happens only with nofocus = pause, which is not set.
- **Why timed ends then (GUESS):** at NORMAL priority, while the person used the Windows Sound dialogs, the emulation thread was preempted in short bursts.
  - The guest's ISR (and so its 2xFh ack) ran late. The bridge holds the 82h poll until the ack, so the next block's card IRQ landed in the same flag and was raised from time.
  - The guest's late ack read then cleared the flag. The overall speed still shows 99% because the stalls are short.
- Game-side glitches are possible while unfocused: the game mixes late if it is starved. The timed fallback keeps the IRQ cadence.
- **Smallest fix (proposal, not done):** add `-set "sdl priority=higher,higher"` to dev_sb.ps1's DOSBox-X arguments (or `priority=higher,higher` in sb-doom.conf), or simply don't alt-tab during card runs.

## END OF NIGHT 2026-12-14 (about 02:40 local): summary

**Proven on the card (PicoGUS v4.1.1 SB build, ISA8888 bridge in DOSBox-X):**
- **SB 2.0 (type 3), earlier nights:** Doom, Duke3D, ROTT music + SFX; ST3; the session ring with card IRQs.
- **SB Pro 2 (type 4), 00:11-01:55:**
  - Doom (high-speed 48h+90h, stereo via 0Eh). Duke3D/ROTT mono and stereo. ST3 -m11000.
  - Second Reality SB Pro stereo (91h at 40000) after F.23. The mixer 0Eh restore at exit.
  - Tool stages 2/4/7, stereo=1/2 with recordings, the Ctrl-C handler (F.22 addendum).
- **SB16 (type 6), 02:12-02:38:**
  - Tool sb16=1..4: 8 and 16-bit, mono and stereo, at 22050, with recordings for 2 to 4.
  - Through the bridge: Doom (C6h 8-bit stereo), Duke3D 16-bit mono and stereo (B6h, 22000 and 44000 bytes/s), ROTT 16-bit mono. All 0 timed (without alt-tab), all pass checks PASS, the 41h rate model exact.
- **GUS:** as in the earlier sections (12-11/12-12). Not rerun tonight.

**Fixed tonight:**
- F.23: the high-speed latch, the single-cycle timed fallback, `stale` across starts, the per-transfer report, the 0Eh restore.
- F.25: SB16 in the bridge (Bxh, 41h/42h, D5/D6/D9, 82h bit 1 / 2xFh), the tool's sb16= stages, the scripts and profiles.
- F.27, the tool:
  - The session refill ran only at block IRQs (mono stages with lead < block played stale data). Fixed 02:21.
  - The back-to-back counter counted the IT8888's own 839Bh write.
- Testkit: ExpectDspByCard. The bridge arm log text for 41h (in source, not yet built).

**Open items:**
1. Music vs SFX level mismatch on every SB type so far (owner); the levels/tray tool.
2. The DOSBox-X console Ctrl-C / close handler (F.26, proposal).
3. Refuse/latch defaults; the GUS read-after-write default; the mask fix (earlier sections).
4. The 41h rate model at rates other than 11000/11025/22050 (only the exact-divisor branch is used).
5. SB16 single-cycle Bxh/Cxh untested on the card. Higher SB16 rates untested (44100 16-bit stereo = 176400 bytes/s).
6. DOSBox-X priority while unfocused (above).
7. The DOSBox-X build does not have the arm-text change yet (src/hardware not resynced since 02:10).
8. **The card is currently saved as SB type 6 (SB16).** Every program sees DSP 4.05 until `pgus_set_sb_mode_safe.ps1 -SbType 4` (or 3) and a power cycle.

**Uncommitted (git status, nothing committed by Claude):**
- PCIe-PCI-ISA:
  - The audit.
  - Bridge core (backend_win32.c/.h, bridge.c/.h), dosbox-x/isa8888.cpp.
  - Scripts: dev_gus_doom, dev_sb, dev_sb_setup, run_test, sb_games.
  - Testkit: testkit.ps1, programs duke3d/rott/secondreality/st3, new cards sb16-picogus and sbpro-picogus (untracked).
  - tests/test_bridge.c; audiocap .c/.exe/.obj.
  - Predosbox: dist (it8888ctl exe/pdb; driver sys/cat/pdb/public.h from before tonight), driver/*.c/.h (from before tonight), pgus_set_sb_mode_safe.ps1, tools/it8888ctl (it8888ctl.c, public.h, driver_safety_check.ps1, fake/it8888_fake.c).
- dosbox-x:
  - Modified: src/dosbox.cpp, src/gui/sdlmain.cpp, src/hardware/Makefile.am, vs/dosbox-x.vcxproj.
  - Untracked: isa8888-test/, src/hardware/isa8888*.c/.h/.cpp, it8888_public.h.

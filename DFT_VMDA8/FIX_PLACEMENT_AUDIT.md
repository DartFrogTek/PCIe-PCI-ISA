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
1. Regressions: sb-step-test 7 mode=scloop step=1, and one GUS run (dev_gus_doom.ps1).
2. Optional: the close-record test (test plan step 8).
3. More game runs with `-ArmViaDriver` before making the driver path the default.
4. Next driver items:
   - rule 6 and the arm/finish gate enforced in the driver (it sees every port write);
   - a shared slow/wedged state in the driver (one slow access blocks every handle, as the tools' stop rule does now);
   - IT8888_DDMA_MASK_FIX (finish mask 01h instead of 04h), after its own tool test.

# GUS DDMA lock: what differs from the proven path, and a step test

Status 2026-12-11: plan and tool only, nothing run. Doom uses PIO uploads
(`gus upload = pio`) and is not affected.

## What locked (facts, from the saved traces)

`isa8888-test\trace-lock1.txt` (bridge polling 41h every 10 ms) and
`trace-lock2.txt` (every 1 ms), Doom sound effects, `gus upload = ddma`:

- lock1: uploads 1-16 completed (512 bytes each, about 7 ms apart); the last
  line is `GUS DMA: arming ch1 for 512 bytes` for upload 17.
- lock2: upload 1 completed: TC 6035 us after the kick (4 polls, the first at
  3 ms), finished 25 us after TC, driver `cfg04=02800007 retries=0
  cfg54=8C003F3F` (no retry/discard overflow bits). The last line is
  `GUS DMA #2: arming ... 9995 us since the last finish`.
- In both, `armed, kicking` never reached the trace (lines are committed one
  by one), so the PC froze inside the bridge's arm: DMA_WRITE (host memory
  only), DDMA_ARM (master clear, address, count, command, mode, unmask) or
  DDMA_START (unmask again). Which of the three is not known.

## Proven runs (facts, DDMA_PROVEN_2026-12-01.md)

- `ddma_diag.ps1` / `gus-ddma-tone-test`: one transfer of 4096-32768 bytes,
  kick 01h, TC by GF1 reg 41h bit 6, finish, verify: worked.
- `gus-ddma-wav-stream`: 12 consecutive 32 KB transfers (about 300 ms each)
  worked; the 12th finish read FF once (transient, device answered later).
  A 30 ms grace between TC and finish froze at chunk 1 (since removed).
- Channel 0 armed by mistake froze the PC at once (no DREQ0 source).

## Side by side

| | proven (tone test / wav-stream) | bridge (locked) |
|---|---|---|
| driver calls | DMA_WRITE, ARM (MC, UNMASK, NO_CFG_INIT), START, finish | the same |
| transfer size | 4096-32768 bytes | 512 bytes |
| GF1 kick | 42h written, 42h and 41h read back, then 41h = 01h | 41h = 81h (guest's A9h minus rate/IRQ bits); 42h written earlier by the guest; no read of 41h before the kick |
| first poll of 41h | 50 ms after the kick (tone) / expected end minus 50 ms (stream) | 3 ms after the kick, then every 1 ms (lock2) or 10 ms (lock1) |
| polls during the live transfer | a few, 10 ms apart, near the end | most of them (TC at 6 ms) |
| time from finish to next arm | a few ms (stream) | 7-10 ms |
| between transfers | nothing | Doom's own GUS I/O (voice registers, 2x6, bridge status poll every 2 ms) |
| GF1 state | idle, no voices, no GF1 IRQs | Doom playing, GF1 IRQs enabled by the guest |
| transfers before the freeze | none froze (1 or 12) | 16 (10 ms polls) / 1 (1 ms polls) |

Driver detail (fact, `driver\device.c`): the interrupt DPC finishes an armed
channel by itself (mask + master clear, posted writes, `AutoFinishCount++`)
and takes no driver lock while doing so; the ISR claims every interrupt.
Whether any ISA IRQ reaches this interrupt on the ISA8888 board is not known.

PicoGUS detail (fact, firmware `sw/gus/gus-x.cpp`, `GUS_DMA_isr`): the card
ends a DMA on the bus TC signal from the IT8888, not on its own count, and
clears 41h bit 0 at TC.

## Candidate causes, most likely first (all GUESSES until the step test runs)

1. **CPU ISA cycles during the live transfer.** For: 1 ms polling locked at
   upload 2, 10 ms polling at upload 17; the 2026-12-01 notes saw polling
   from t=0 put the IT8888 into its retry-overflow / FF state. Against: the
   finish after upload 1 read config fine with no overflow bits, and 10 ms of
   guest I/O worked before the next arm. Test: stage 5 vs 6.
2. **Re-arming soon after a finish.** The freeze is at the first DDMA register
   write after the previous transfer, and the IT8888 is known to stop
   answering for a moment after TC. Against: wav-stream re-armed within a few
   ms eleven times. Test: stages 3, 4, 5 (1 s, 100 ms, 10 ms gaps).
3. **Small transfers.** With 512 bytes TC comes 6 ms after the kick, so every
   window (polls, finish, next arm) is short. Test: stage 2 vs 3.
4. **Something only Doom adds.** Guest GUS I/O between transfers, GF1 IRQs.
   If an ISA IRQ reaches the driver, its DPC finishes the channel without the
   driver's lock and can race DDMA_ARM / DDMA_START. Test: if every stage
   passes, this is the prime suspect; the tool logs the driver's IRQ count and
   `auto_finish` on every cycle (non-zero = the DPC ran).
5. **Kick value / no 41h read before the kick.** 81h vs 01h only changes the
   data (bit 7 inverts the MSB); a missing 41h read leaves an old TC flag.
   Least likely. Test: stage 6 vs 7.

## The step test: `it8888ctl ddma-step-test`

Each run does one stage. Every hardware step is written to a log file and
flushed to disk before it runs, so after a freeze the last line names the
step that never finished. Cycle: DMA_WRITE, zero 32 DRAM bytes by PIO, ARM,
START, 42h, [pre-kick reads], 41h kick, wait, poll 41h for TC, finish
(cfg04/retries/cfg54/auto_finish logged), PIO verify of the first and last 16
bytes, gap. It refuses channels other than 1/3, kicks with the DMA IRQ or
card->host bits, and never reads the DDMA window. At the start it takes the
GF1 out of reset (4Ch = 01, DAC and IRQs off) and clears 41h.

| stage | what | a freeze would mean |
|---|---|---|
| 1 | one 8 KB transfer, as the tone test | the proven path is broken now (driver/setup changed): stop |
| 2 | 5 x 8 KB, 1 s apart | repeated arms alone are a problem |
| 3 | 10 x 512 bytes, 1 s apart | small transfers are a problem (cause 3) |
| 4 | 20 x 512 bytes, 100 ms apart | shorter gaps matter (cause 2) |
| 5 | 50 x 512 bytes, 10 ms apart | the bridge's gap alone is enough (cause 2) |
| 6 | stage 5 + polling from 3 ms every 1 ms | polling during the transfer (cause 1) |
| 7 | stage 6 + kick 81h, no pre-kick reads | the kick / stale TC flag (cause 5) |
| 8 | 200 x 512, 7 ms apart, bridge polling and kick | the bridge's cycle without the emulator; a pass points at cause 4 |

Options override any stage value: `count= bytes= gap= first= poll=
prereads= kick= dram= ch= base= log=`.

Run (once per boot after the card setup, DOSBox-X closed, from the bridge
folder; any stage may freeze the PC, so save your work first):

```
..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe dma-free
..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe dma-alloc-low 65536
..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe ddma-step-test 1
```

Then stage 2, 3, ... one run each, only after the previous one passed.
Stop at the first freeze or `NOT RESPONDING`, reboot, and keep the newest
`ddma-step-*.log` from the folder the command ran in.

## Stage 1 result (2026-12-11 10:26)

- Facts: the log's last line is `#1 DDMA_ARM ch1 count 8192`, the first DDMA
  operation of that boot; the PC hung, then blue-screened
  (WHEA_UNCORRECTABLE_ERROR, seen on screen). No dump was written
  (`MEMORY.DMP` is from May although automatic dumps are on), no BugCheck or
  WHEA event; Kernel-Power 41 at the 10:28 boot.
- Facts: the driver had been reinstalled at 09:25:26 (PnP InstallDate) after
  the 06:20 boot, and the setup was not repeated. `EvtPrepareHardware` does
  not run `init`: it re-reads cfg40-4C into the DDMA bases and sets I/O,
  memory and bus master on the IT8888 (`driver\device.c`,
  `It8888EnableCommandBits`). `init` (`It8888ApplyDefaultInit`) runs only on
  `it8888ctl init` or a DDMA arm without NO_CFG_INIT. PIO kept working after
  the reinstall, so the 5Ch/60h windows survived it.
- So each of today's three DDMA sessions ended with a hang inside an arm,
  but arms also succeeded: lock1 completed 16 transfers before the 17th arm
  hung, lock2 completed 1. Stage 1 hung on the first arm after a
  reinstall; lock2 hung on the 2nd arm of a fresh boot, so a reinstall is
  not needed for the hang.

Tool changes after this run: `ddma-step-test` now runs a read-only preflight
(refuses if the driver was installed after this boot started, or if
cfg40-54, 5Ch, 60h, the command register or the DDMA base differ from init +
setup) and by default arms the channel masked and unmasks only in
DDMA_START (`split=1`), so the log tells "programming hung" from "unmask
hung". `dev_gus_doom.ps1` notes a reinstall since boot and refuses
`-Upload ddma` then.

## Afternoon runs on 2026-12-11 (facts unless marked)

All three runs used the proven 1 Dec sequence from
`DDMA_PROVEN_2026-12-01.md` and the dist `it8888ctl.exe`: `init`, both
`bridge-iowin`, 5Ch=e3008340, 60h=e2008240, `dma-free`, `dma-alloc-low 65536`,
then `gus-ddma-tone-test 0x8240 0x000100 8192 square 0x03c0 1500`.

| Run | Boot | Extra | Last output | End |
|---|---|---|---|---|
| A | no reboot after stage 1's boot | - | (not captured) | BSOD CLOCK_WATCHDOG_TIMEOUT |
| B | fresh boot | - | `GF1 ctrl after wait = 0x40 (TC)` | hard lock, no BSOD |
| C | cold boot | `cfgwrite 0x54 4 0x0C003F3F` (DDMA-concurrent off) | nothing from the tone test, not even its banner | BSOD WHEA_UNCORRECTABLE_ERROR |

- Run B: the arm, the kick (`addr 0x0010 -> 0x01b7`) and the transfer
  (GF1 41h bit 6 = TC) all worked. The next call is DDMA_FINISH: write 04h to
  0x839F (mask ch1), write 00h to 0x839D (master clear), config read of
  IT8888 04h (up to 20 x 10 ms retries), read of 54h. No `ddma-finish` line
  printed, so it hung in that call; most likely one of the two I/O writes.
  The driver's comment calls them "posted", but PCI/PCIe I/O writes are
  never posted: the CPU waits for each one to complete.
- Run C: before its banner the tool only parses arguments (`main` only opens
  the device handle). After the banner it does: DMA_WRITE into the host
  buffer (memory only), then 64 x (GUS DRAM address set + write 80h at
  0x8347) PIO, the first ISA cycles of that boot, then DDMA_ARM (master clear
  first) and DDMA_START. stdout to a console is flushed after every `printf`
  in the MSVC CRT, so the banner was written; a hang/WHEA within a few ms
  probably never got painted. So the missing banner does not show that it hung
  before the banner. Guess: it hung at the first PIO or at the arm. It cannot
  be told apart from this run.
- The same hang happened on 1 Dec: the "chunk-1 freeze with a 30 ms grace"
  in `DDMA_PROVEN_2026-12-01.md` froze right after TC, at the finish, which is
  the same place as run B. The System log has 8 unexpected shutdowns on 1 Dec,
  2 of them (01:39, 01:44) after the "ddma proven" commit (01:21). DDMA was
  intermittent on 1 Dec too; today's driver build is not needed for the hang.
- Correction on driver binaries: `dist\Debug_x64\it8888vdma.sys` at
  commit 2c213a8 (1 Dec) is blob 8d11bd2, SHA-256 CC50464F...F9A479.
  At cc2c90c (06:18 today) it is blob 1fea5d4: same size, not
  byte-identical. Which binary was installed during the morning locks is not
  known from the repo. The installed one now (09:25 build, PORT_BATCH) is
  42,376 bytes, SHA-256 53A6AA15...7B74. The source of the DDMA path
  (ddma.c, device.c, it8888_pci.c) is unchanged since 1 Dec. The exact 1 Dec
  package is extracted (not installed) to the ignored folder
  `it8888vdma_win10_predosbox\driver\x64\Debug\dec01_pkg_2c213a8\`.
- Topology (Windows device properties, no hardware access): root port
  0:28.3 is an Intel 8 Series/C220 PCH root port #4 (8086:8C16); the IT8893
  is bus 2 dev 0 (ProgIf 01h, subtractive decode); the IT8888 is bus 3 dev 0.
  So `bridge-iowin 3 0 0` writes the IT8888, not the IT8893.

### Read-only checks that could be done on a later day (proposals only)

All are config reads through CF8/CFC, which reach offsets 00h-FFh only;
AER (extended space, 100h+) is not reachable with the current driver. Error
status bits are cleared by the reset a crash causes, so they only help if
read in the same boot as a recovered error.

- IT8893 (2:0.0): 04h command (I/O, memory, bus master), 06h status (received
  master/target abort, signaled SERR), 1Eh secondary status, 3Eh bridge
  control (master-abort mode, SERR enable), and its PCIe capability's
  device control/status, device control 2.
- Root port (0:28.3): 06h/1Eh status, PCIe capability device status
  (correctable/non-fatal/fatal/UR detected), device capabilities 2 (supported
  completion-timeout ranges, whether "disable" is supported) and device control
  2 (completion-timeout value / disable).
- IT8888 (3:0.0): 06h status (received master abort, signaled target abort,
  SERR), 54h overflow bits 6/14, 40h-4Ch DDMA bases.
- Not the DDMA slave registers (0x839x): reading them after a transfer is
  the post-TC hazard noted on 1 Dec.

### Instrumentation ideas (proposals only, not built)

- A stuck I/O write cannot be timed out in software: the CPU instruction
  does not return until the root port completes it.
- PCIe spec facts: a root port gives up on a non-posted request after its
  Completion Timeout (default range 50 us-50 ms, set in Device Control 2,
  ranges listed in Device Capabilities 2) and returns an error completion;
  Completion Timeout is an uncorrectable error whose default AER severity is
  non-fatal. Whether this PCH root port supports other ranges, and how the
  BIOS/Windows (firmware-first or OS AER) escalate it, must come from the
  Intel 8 Series PCH datasheet and the registers above. Run A
  (CLOCK_WATCHDOG_TIMEOUT, a core stuck for seconds) suggests that at least
  once no timeout fired at all. Guess: the IT8893 may keep retrying the PCI
  side and hold the request.
- A driver-side log written before every DDMA register access (to a
  registry value or a file flushed per step) would show the last access
  across a crash, at the cost of speed.

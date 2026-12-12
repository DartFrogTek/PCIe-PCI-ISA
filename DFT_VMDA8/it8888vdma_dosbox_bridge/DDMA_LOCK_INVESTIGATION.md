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

## 2026-12-12: config snapshot, ASPM, HAL read (facts unless marked)

- `ddma-precheck` (new, config reads only) after the setup: root port 0:28.3
  (8086:8C16), IT8893 2:0.0 and IT8888 3:0.0 are configured as intended:
  bus master and I/O on along the path, IT8888 cfg40-60 = init + setup,
  no overflow/abort/IOCHCK bits, upstream DMA to 00FF0000 allowed, ISA
  Enable and VGA Enable off. The IT8893 runs in legacy (subtractive) mode,
  which hides its PCIe capability (70h-83h read 0).
- The root port had ASPM = 3 (L0s+L1) although Windows' PCIe power setting is
  Off (AC index 0): Windows does not control ASPM on this link. Every DDMA run
  so far, 1 Dec included, ran with ASPM on.
- `aspm off` cleared root-port Link Control bits 1:0 (read back 0000). Then
  `io-timing` (batched) dropped from about 7.0 to about 3.5 us per 8-bit
  access and from 9.47 to 6.09 us per 32-bit upload write. So about half of
  the "fixed 6 us per PCI I/O" was the link waking from L0s. Guess: the
  IT8893 asks for 255 fast-training sets (LLCR 4Ch = FF), about 4 us at
  2.5 GT/s per L0s exit.
- The "nothing at 3:0.0" of 02:32:18 is a HAL artifact, not the IT8888:
  in two `ddma-precheck watch 60` runs the first HalGetBusDataByOffset read of
  3:0.0 returned 2 bytes (vendor FFFF) while a CF8 read of the same register a
  few ms later returned 88881283 and the driver's bus-interface read was fine.
  All other 959 samples were fine on both paths, ASPM on or off.

### 2026-12-12: the first config read after any I/O reads all-ones

`it8888ctl ddma-precheck first-read 5` (02:56): with no I/O between two
config reads, 0 of 5 failed. After one I/O cycle of any kind (read 8246,
write 8343, 16-bit write, 32-bit write, a batch of 100, the bridge's exit
sequence), the next IT8888 config read returned all-ones 5 of 5 times, on
both the HAL path and the driver's own path. The read after that worked. This
explains the HAL "nothing at 3:0.0", the Dec 1 "config read right after the
finish writes returned FF", and why DDMA_FINISH needs its cfg04 retry loop.

Consequences found in the source:
- The driver's `init` (It8888ApplyDefaultInit) starts with a read-modify-write
  of the command register. After any I/O, that read gives FFFF and FFFF is
  written back. Only bits 8 (SERR# enable) and 6 (parity error response) of
  the IT8888's 04h are writable (IT8888G p.24), so it ends as 0147 instead of
  0007. A second `init` in the same boot (which froze the PC on 2026-12-11)
  did exactly that. It is not shown to matter: today the IT8893 does not
  forward SERR# (its 04h bit 8 and bridge control bit 1 are 0).
- `clear-errors` and `panic-reset` (It8888ClearErrors) do the same with
  cfg04 as a whole dword.
- GET_INFO's cfg04 (bridge open, ddma-step-test preflight) reads garbage
  after I/O.

Changed (uncommitted, not installed): the driver now does one throw-away
read of 00h before those reads and refuses to write all-ones back. it8888ctl
does the same before info, dumpcfg, cfgread, cfgwrite, init, clear-errors,
the ddma-step-test preflight and the precheck's own-path read. The follow-up
bisect is `ddma-precheck first-read2`.

`ddma-precheck first-read2 3` (03:05): the failure persists 0 ms to 5 s after
the I/O; reads of the IT8893 or the root port, or a second I/O, do not clear
it; only an IT8888 config cycle (which itself fails) does. Every offset
(00/04/40/54) and width fails alike. A config WRITE as the first access after
I/O is silently lost (64h stayed 0; it lands 3 of 3 without the I/O). I/O
values are normal. No status bit changes across a failing probe (the
master-abort bits were already set). The data value of the I/O write (AD16 in
the data phase) makes no difference. Next: `first-read3` (unclaimed config
cycles on bus 3 with the IT8888's IDSEL line vs others).

`ddma-precheck first-read3 3` (03:15): after the I/O, any type-0 config
cycle on bus 3 clears the state, also reads of empty device numbers 1 and 15
(nobody claims them). On a clean state those empty-slot reads create no
failure. 3:0.1 reads 00000000: the IT8888 answers function 1 although its
datasheet (p.30) says function 0 only. So the IDSEL wiring theory is out (with
the usual device N -> AD16+N mapping). Left: the IT8893 loses its first
downstream config after a downstream I/O, or the IT8888 reacts to any config
command on its bus. `first-read4 clear-rma` (opt-in; clears the
received-master-abort bits of the IT8893 and the root port) would tell those
apart.

### Stage 9 of ddma-step-test: quiet DMA (code only, 2026-12-12)

The tested theory: a CPU I/O to the IT8888 that overlaps DDMA bus mastering
deadlocks in the IT8893. Stage 9 does every card access before the unmask:
42h, a read of 41h (it refuses if bit 0 is already set), and selecting 41h.
Then ARM (masked) and START (unmask). After that comes exactly one I/O write,
8345 = 01 (the kick), and then nothing touches the card, the IT8888 or bus 3
for 3 x the transfer time at 50 KB/s (491 ms for 8 KB, at least 300 ms,
`wait=`). Then one throw-away config read, FINISH, a read of 41h for TC and
the PIO verify. It logs the driver's IRQ count before and after the window.
Against the theory: 3 of the 4 hangs with a known place (lock1, lock2,
stage 1) were inside the arm, before the card's DMA was started.

## Stage 9 result (2026-12-12 03:24): froze inside a masked ARM

Log `ddma-step-9-20261212-032437.log`, boot of 02:05. `aspm show` just before
it showed root-port ASPM off (0000). The preflight passed: cmd/status
02800007, cfg40-54 = init values, 5C=E3008340, 60=E4008240, cached ch1 base
8390. Then: 4Ch=01, 41h=00, read 41h = 00, DMA_WRITE, PIO zeroing, 42h=0010,
read 41h = 00, 8343=41. The last line was `DDMA_ARM ch1 count 8192 (master
clear, address/count/command/mode; channel stays masked)`, and the PC froze.

- The card's DMA was off (41h=00 just before), and the channel was never
  unmasked. There was no transfer, so no CPU access could overlap one: the
  overlap theory is refuted for this hang. ASPM was off, so the ASPM theory is
  refuted too.
- The smallest operation that hung: ARM's register writes to the DDMA window
  with the channel masked.
- Today's 02:51 Doom run used PIO uploads (the default), so this ARM was very
  likely the first DDMA access of this boot. That makes it like stage 1 on
  Dec 11 (also the first ARM of its boot) and probably like Run C.

### Which ports did ARM write? (code read)

- The driver never reads the DDMA base from config while arming. It caches
  `DdmaBase[]` and refreshes it only at driver start, in `init`, and after a
  config write to 40h-4Ch. ARM, START, FINISH and GET_INFO only use the cache.
- The preflight printed the cached base (8390) about 60 ms before ARM. Nothing
  between them can change it: port I/O, DMA_WRITE and IRQ_STATUS don't refresh
  it, and with NO_CFG_INIT ARM doesn't run `init`.
- So ARM wrote 839D=00 (master clear), 8390=00, 8391=00, 8392=FF, 8393=00,
  8394=FF, 8395=1F (count-1 = 1FFF), 8398=00 (command), 839B=49 (mode). It
  made no config access first.
- Even a bad base couldn't send a write elsewhere. All-ones would give FFF0,
  and the port allowlist (8000-8FFF, ISA sound ranges) refuses FFFx with
  ACCESS_DENIED. A base of 0 makes ARM return CONFIGURATION_ERROR.
- The same holds for the tone test, the bridge and Dec 1. The lost first
  config cycle after I/O cannot have mis-aimed any DDMA write.

### What came before ARM: passing vs freezing runs

| run | first ARM of the process / boot? | just before ARM |
| --- | --- | --- |
| Dec 1 tone tests, ddma_diag, stream | yes, passed | DMA_WRITE, 64 DRAM PIO writes, ARM (MC+UNMASK), back to back |
| Dec 11 Run B (tone test) | yes, passed (froze later, in the finish) | same as Dec 1 |
| lock1 #17, lock2 #2 (bridge) | no: the 17th / 2nd | the previous upload's FINISH (mask/MC writes, 04h retry read, 54h read+write), DMA_WRITE, ARM |
| Dec 11 stage 1 | yes, froze | **4Ch=01 (GF1 out of reset)**, 41h=00, read 41h, DMA_WRITE, 32 DRAM PIO writes, about 5 ms log gaps, ARM (MC+UNMASK) |
| Dec 12 stage 9 | yes, froze | **4Ch=01**, 41h=00, read 41h, DMA_WRITE, PIO, 42h, read 41h, 8343=41, about 5 ms gaps, ARM (MC, masked) |
| Dec 11 Run C | unknown (nothing printed) | cfgwrite 54h=0C003F3F, then the tone test |

The only card-side difference between the two frozen first ARMs and the
passing tone tests: the step test takes the GF1 out of reset (4Ch 00 -> 01;
DOSBox-X leaves it in reset on exit) 30-60 ms before ARM. The tone test never
writes 4Ch. Whether that matters to the PicoGUS's DRQ or IOCHRDY lines is a
guess. The config cycles in the preflight cannot matter, because the base is
cached.

### A driver bug found on the way (IT8888G p.39)

`+Fh` write = the 8237 single-channel mask register, "w/ shifting data bit<0>
to bit<2>". So bit 0 is the mask bit. The finish code (`FinishRaw` and the
DPC auto-finish) writes 04h "to mask". Bit 0 of 04h is clear, so that write
UNMASKS the channel. The master clear right after it masks everything again,
but between the two writes a just-finished channel is enabled. Writing 01h
would mask it. This happens only after a transfer, so it cannot explain the
first-ARM freezes. It could matter for Run B (froze inside the finish) and
for lock1/lock2 (froze at the ARM right after a finish).

### Stage 10 (code only)

`ddma-step-test 10` does stage 9's prep. Then, by default, it reads 839F (mask
register, no side effect) and 8398 (status register: on an 8237 this clears
the TC bits, nothing else). Then it does ARM's 9 writes in the driver's order
with single PORT_WRITE calls (the allowlist passes 8380-83FF), flushing the
log before each. The last line names the write that hung. The driver isn't
told anything is armed, so its DPC can't touch the window. It never unmasks
or kicks. It ends with another master clear and two raw config reads.
`reads=0` skips the two reads. The writes are about 5 ms apart instead of
back to back, so a pass also says something about timing.

## Stage 10 result (2026-12-12 03:51): every DDMA-window access takes about 50 ms

Log `ddma-step-10-20261212-035146.log`, boot of 03:26. The preflight passed
with the same values as before, and the GUS PIO prep ran at normal speed.
Then:

- read 839F took 52 ms and gave FF; read 8398 took 45 ms and gave FF;
- writes 1-6 (839D, 8390-8394) took about 50 ms each;
- the last line is write 7/9, `8395 = 1F`: the 9th access to the window
  never returned.

So in this state the IT8888 doesn't complete DDMA-window cycles at all.
Something gives up after about 50 ms. Both candidates are 50 ms: the root
port's completion timeout (DCTL2 default range, up to 50 ms) and the IT8893's
TLCR 5:0 "Max Completion Time Out Value", 32h = 50 ms. After 8 such
accesses the path jams.

- In the flows that worked, the window answered in microseconds. lock2: TC
  to "finished" took 25 us, and that finish includes two window writes plus
  config cycles. ARM + START (10 writes) didn't move the emulator clock off
  1546.893 ms. lock1 ran full cycles 3-7 ms apart.
- No read of the window has ever returned a non-FF value on record. Dec 1
  only recorded the post-TC `ff ff ff ff ff` followed by a freeze: the same
  pattern as today.
- DRQ1 can't be floating high. The ISA8888 board pulls every DRQ line
  (0-3, 5-7) down through RN1, a 4.7k network with its common pin on GND.
  The PicoGUS firmware drives DRQ (GPIO 22, PIO state machine) actively low
  when idle. It raises DRQ only per byte once the GUS DMA has been started
  by 41h bit 0. A 4Ch write with bit 0 = 1 does nothing to DMA or DRQ.
  - This also means the Dec 1 channel-0 freeze wasn't a floating DRQ0.
- IT8888G p.16: while DDMA occupies the ISA bus, the slave retries *all*
  of the IT8888's PCI cycles. The GUS PIO ran normally up to 5 ms before
  the first window read, so "the DDMA engine is busy on ISA" doesn't fit.
- None of the unexpected reboots left a bugcheck code or a WHEA-Logger
  record in the System log, so the event log has nothing to add.

### Stage 11: window probe bisect (code only)

A probe is one read of 839F (ch1 +Fh, the 8237 mask register; no side
effect per IT8888G p.39), timed with QPC at time-critical thread priority.
Alive means under 1 ms. At the first probe that is not alive, the tool stops:
no further window access, the step before it is named, the config reads
00h (throw-away), 04h and 54h are logged, then it exits with code 3. A run
never makes more than one slow probe.

- `ddma-step-test 11 setup`: fresh boot, before any setup script. The tool
  runs the script's setup itself, in the same order and with the same
  values, probing after each step from `init` on. It refuses if cfg40
  already holds init's value (a second init froze the PC) or if the driver
  was reinstalled this boot. Each probe is an I/O cycle, so every later
  bus-3 config step starts with a throw-away config read. If every probe is
  alive, it writes dev_gus_doom.ps1's boot marker
  (`%TEMP%\isa8888-setup-boot.txt`), so the script skips its setup.
- `ddma-step-test 11 prep`: after setup. One probe, then each step-test prep
  step and a few bridge-like steps, with a probe after each.
- `ddma-step-test 11 doom`: the same as prep, run right after a
  dev_gus_doom session.

### Stage 11 setup result (2026-12-12 04:15, boot of 03:52)

Log `tools/it8888ctl/ddma-step-11-setup-20261212-041542.log`:

- The probe of 839F was alive (8-23 us) after init and after every config
  step: bridge-iowin 0 28 3, bridge-iowin 3 0 0, cfg5C, cfg60. It read FF
  right after init, then 0F after the root port's window was set.
- The first GUS port access, `in 0x8246`, read 00 at normal speed. The next
  probe took 42 ms and read FF.
- The three raw config reads that followed (00h, 04h, 54h) each took about
  50 ms and returned FFFFFFFF. The whole IT8888 stopped answering, config
  included. In the first-read tests, by contrast, only one config read after
  I/O was lost, and it was lost quickly.
- Working guess, unproven: a window access, then a GUS (ISA) port read, then
  a window access jams the IT8888. Stage 10 also had GUS reads before its
  first window access. The passing tone test did only GUS writes before
  arming. start_isa8888.ps1 (Dec 1) does no port read in its setup;
  dev_gus_doom.ps1 does (`in 0x8246`) since 2026-12-11.

### Stage 12 and the driver workaround (code only, 2026-12-12)

Hypothesis (coordinator): after an ISA I/O cycle, a DDMA-window access is
retried forever unless a bus-3 config cycle comes first. Every alive probe in
stage 11 followed config cycles; the dead one followed `in 8246`.

- `ddma-step-test 12`: fresh boot. It does the setup like `11 setup`, with
  `aspm off` first. Then:
  - Part A: A1-A10, three rounds. Each trial is a GUS stimulus, a wait, a
    throw-away config read (3:0.0, two reads, or empty slot 3:15.0), then
    a probe.
  - Part B: a gap sweep with no config read: [read 8246, d us, read 839F]
    in one PORT_BATCH for d = 0, 20, 50, 100, 200, 500, then 1 ms and 5 ms
    outside a batch.
  - A11 last: a config read of the IT8893 (2:0.0) instead of bus 3.

  It stops at the first slow window access. It writes the boot marker only
  if everything stayed alive.
- Driver source (not installed): `DdmaSettle()` in ddma.c makes one
  throw-away IT8888 config read before every DDMA-window burst: ARM, START,
  FinishRaw (which the DPC auto-finish uses), poll, clear, panic-reset,
  R8/W8 and probe. Switch: `IT8888_DDMA_CFG_SETTLE`.
- The finish mask write is now 01h instead of 04h (datasheet p.39). Switch:
  `IT8888_DDMA_MASK_FIX`. Both are on by default and neither is proven on
  hardware.

### Stage 12 result (2026-12-12 04:26, boot of 04:25): the config read keeps the window alive

Log `tools/it8888ctl/ddma-step-12-20261212-042656.log`:

- All setup probes were alive (6.6-8.0 us).
- Part A: all 30 probes were alive (8-33 us). Every kind of GUS access was
  tested: reads, writes, 16-bit, 32-bit, a batch of 100, waits from 0 ms to
  1 s. Each was followed by one throw-away config read, either of 3:0.0 or
  of the empty slot 3:15.0. That first config read after the I/O always
  read FFFFFFFF, after writes too (A3, A5, A6, A7). In A9 the second read
  returned 88881283.
- Part B, first trial: read 8246 and read 839F back to back in one batch
  (0 us, in the kernel, no config read between). The batch took 50.08 ms
  and 839F read FF: dead. Then config 00h, 04h and 54h each took 50 ms and
  read FFFFFFFF. So a short gap does not escape.
- The rule so far: after an ISA I/O cycle, the first bus-3 config cycle is
  dropped and clears the state. A DDMA-window access made in that state
  never completes, the request times out at about 50 ms, and the IT8888
  stops answering config as well. Proven after GUS reads; untested after
  GUS writes. A3's config read was lost after a write, so the state is
  there.
- This explains the earlier hangs. Each failing flow had a GUS read with no
  config cycle between it and the next window access:
  - stage 1, 9, 10: the 41h read in setup and prep;
  - Run B: the finish right after the 41h TC read;
  - Dec 1: the window reads after the TC read;
  - lock2 #2: Doom's status reads between the finish and the arm.

  The tone test's ARM came after GUS writes only.
- So the fix is `DdmaSettle()` in ddma.c (`IT8888_DDMA_CFG_SETTLE`): one
  config read before every DDMA-window burst.

### Does history fit the rule? (source check, 2026-12-12)

Not fully. No working flow had a bus-3 config cycle between its last GUS
read and the next window burst:

- Tone test: after TC, `gus_wait_dma_tc` reads 41h and then calls
  DDMA_FINISH. FinishRaw does its window writes before any config access.
  Before ARM it only does DMA_WRITE and GUS writes.
- Bridge backend: calls GET_INFO once at open. After that it calls ARM,
  START and FINISH directly, with nothing between them and the guest's
  GUS I/O or the 41h TC read.

So window WRITES right after a GUS read worked many times: 17 bridge
finishes, about 15 bridge arms, and the Dec 1 finishes. The deterministic
failure in stage 12 is a window READ after a GUS read. Window writes after
reads also died, though: stage 1 and stage 9 ARM, lock arm #17 and #2, and
the Run B finish. Either writes fail only sometimes, or some other factor
matters that I can't see, for example whether a DMA transfer has run since
the read. The driver settle covers both cases.

Driver (source, compile-checked): `IT8888_DDMA_CFG_SETTLE` is on and
`IT8888_DDMA_MASK_FIX` is off by default. The new `IOCTL_IT8888_GET_FEATURES`
reports which are on, and every step-test preflight prints it.

### First run with the settle driver (2026-12-12 04:52, installed 04:49, boot 04:50)

Driver features 00000003: settle on, finish mask still 04h. `ddma-step-test 1`
(log ddma-step-1-20261212-045209.log) passed. Setup, the 41h read, ARM and
START all came straight after GUS reads, and the window answered. TC came at
71.3 ms. The finish read cfg04=02800007 with no retries, and the verify was
OK. On the old driver this exact flow froze 2 of 2 times (stage 1 on Dec 11,
stage 9 today). Next are stage 2 (5 x 8 KB) and stages 3-8.

Stages 2-8 on the same boot (04:52-04:56) all passed: 386 transfers, 386
verifies OK, 0 mismatches, no freeze. Every finish read cfg04=02800007,
retries=0, cfg54=8C003F3F. TC came 15-80 ms after the kick. That covered
5 x 8 KB, Doom-size 512-byte transfers at 1 s, 100 ms and 10 ms gaps,
bridge-style 1 ms polling, and the bridge's 81 kick with no pre-kick reads
(stages 7-8, 250 cycles).

### Bridge DDMA path reviewed against stages 6-8 (code only, 2026-12-12)

- The bridge touches the DDMA window only through ARM, START and FINISH. Each
  is one driver IOCTL, and each now settles first. It has no raw port access
  to 8380-83FF: the port map refuses those ports at startup. PORT_BATCH is
  used only for PIO uploads.
- The sequence matches stages 7-8: ARM+START, 41h select, kick (guest value
  with bits 3-5 cleared; Doom sends 81), off the bus for the expected time,
  41h polls every 1 ms, FINISH at TC. The watchdog thread's FINISH can't
  interleave with an emulator-thread IOCTL, because the driver queue is
  sequential.
- Changed:
  - The backend sets `ddma_arm_start` only when GET_FEATURES reports bit 2.
    Without it the core logs a warning and uses PIO uploads.
  - The TC poll stops after one read slower than 20 ms. Before, it kept
    polling for up to 3 s, which would be about 60 timed-out reads on a
    jammed bridge.
  - After any failed upload (arm failure, no TC, slow poll) the session
    switches to PIO uploads. The PIO DRAM shadow is now allocated in DDMA
    mode too, for this fallback.
  - Fixed a misformatted `if` after the finish: `card41` was cleared even
    after a good TC. It was only the bridge's own copy of 41h.
- Tests: two new cases (slow poll, arm failure then PIO), all passing.

### First Doom run with DDMA uploads (2026-12-12 05:23, rebuilt DOSBox-X of 05:20)

`dev_gus_doom.ps1 -Upload ddma -SkipSetup`, 8-upload limit. All 8 uploads of
512 bytes reached TC on the first poll, 4006-4029 us after the kick. Each was
finished 26-42 us later with cfg04=02800007, retries=0, cfg54=8C003F3F. No
warnings, the trace ends with "bridge stopped", and DOSBox-X exited with code
0. That was 45.2 s emulated at 93% speed. The summary's "3753 timeouts" are
the kicks skipped after the limit (gus_skip counts them as timeouts), not
DMA failures. On the old driver this flow locked on the 17th and on the 2nd
upload.

Counters, fixed in source after this run (the DOSBox-X exe is not rebuilt yet):
- "timeouts" came from `gus_skip`, which counted every GUS DMA request the
  bridge didn't run. Here those were the 3753 kicks after the 8-upload limit.
  The 3806 skip lines in the report are those 3753 log lines plus 53 from the
  report's own trace excerpts. Skips now go to `gus_skips`. `ddma_timeouts`
  counts only armed uploads that ended without TC.
- "IRQs" counts IRQs the bridge raised to the guest, from polled card status
  and its own latches (each skipped A9 kick has IRQ enable set). No card IRQ
  reaches the host.
- The new stats line reads "... DDMA transfers (bytes, N without TC, N
  fallbacks to PIO), N GUS DMA requests skipped, N IRQs raised to the guest,
  ...".
- The skip line is now logged once per reason. Repeats are counted, then
  logged as "... N more times" when the reason changes and at shutdown.

Second Doom run (05:26, same boot, `-MaxUploads 100`): 100 of 100 DDMA
uploads (51,200 bytes). Every upload in the report's list reached TC on its
first poll with retries=0. No "no TC", "uploads stopped" or "slow to answer"
lines. The trace ends with "bridge stopped" and DOSBox-X exited with code 0.
That was 19.2 s emulated at 84% speed. The 1462 "timeouts" are the skips
after the limit.

Third Doom run (05:28, no upload limit): 1362 DDMA uploads (697,344 bytes),
0 timeouts, every listed line retries=0, clean exit. Reliable, but slow: 35%
speed (11.3 s emulated in 32.3 s real).

The cause was the trace, not the DMA. Each upload wrote four DEBUG lines, and
the DOSBox-X glue commits every non-STATS line to disk with `_commit` so it
survives a freeze. That's about 3.3-3.5 ms per line. The timeline fits:
- "arming" commit, then the arm IOCTLs: "armed" comes 3.3 ms later.
- "armed" commit plus the 4 ms transfer: TC comes about 7.3 ms later.
- TC line commit: the "upload" line comes 3.4 ms later.
- The "upload" line commit, then emulation, then the next arm.

That's about 14 ms of blocking per upload, 10 ms of it disk commits. The
2 ms minimum gap never waited (8 ms or more since the last finish every
time), and the settle and DMA_WRITE IOCTLs take microseconds.

Fix (05:30 build): the per-upload lines of the first 32 uploads are still
committed. After that they go to the trace as STATS lines, written and
flushed but not committed. Warnings, errors and any non-clean upload are
still committed. Expected blocking per upload after #32: about 4.1 ms, which
is the transfer itself. PIO took 6.7 ms per upload.

### Doom on DDMA uploads: working (2026-12-12 05:31, exe of 05:30)

`dev_gus_doom.ps1 -Upload ddma -SkipSetup -MaxUploads 0`:
- 5178 DDMA uploads, 2,651,136 bytes. 0 without TC, 0 fallbacks to PIO,
  0 skipped, 0 watchdog finishes.
- Every TC came on the first poll at 4.0 ms, finished 26-49 us later with
  cfg04=02800007, retries=0, cfg54=8C003F3F.
- Speed: 61.5 s emulated in 64.2 s real = 96%, against PIO's 95%. The owner
  said it "sounded great and ran fast".
- Blocking per upload is now 4.1 ms, arm to finish, against 14 ms with the
  per-line commits.

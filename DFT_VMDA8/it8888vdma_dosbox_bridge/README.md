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
| Bridge core (`core/isa8888_bridge.c`) | Written. Passes `tests/run_tests.sh` against a simulated IT8888 + GF1 + SB DSP, clean under ASan/UBSan. |
| Windows backend (`core/isa8888_backend_win32.c`) | Written. Compiles with MinGW-w64. **Not yet run against the driver.** |
| DOSBox-X glue (`dosbox-x/isa8888.cpp`) | Written. Compiles and links in a full DOSBox-X v2024.03.01 build (Linux, where it reports that it needs Windows). **Not yet run on the ISA8888 machine.** |

Nothing here has touched the real hardware yet. Follow [Bring-up order](#bring-up-order).

## What works, by card type

`card = generic` passes ports through and nothing else. Enough for AdLib/OPL
music, MPU-401 output, and card setup tools such as `pgusinit`.

`card = gus` (PicoGUS in GUS mode, or a real GUS):

- All GF1 ports go to the card, so voices, DRAM pokes and timers work as PIO.
- **DMA sample upload** (GF1 reg 41h bit 0): when the game writes the kick, the
  bridge runs the proven sequence to completion before the write returns:
  copy guest RAM to the host buffer, `DDMA_ARM` + `DDMA_START`, forward the kick,
  sleep for the expected transfer time, poll reg 41h bit 6 over ISA I/O,
  `DDMA_FINISH`. The emulator is stalled for the transfer (about 10 ms per KB at
  the measured 110 KB/s), so nothing else reaches the bridge meanwhile.
  The bridge's poll consumes the card's TC flag, so TC (reg 41h bit 6) and the
  DMA IRQ (status bit 7) are handed to the game from latches.
- **IRQ**: the status port (base+6) is polled every `status poll ms` (default 2)
  of emulated time and the guest IRQ follows it. No INTx is needed, so the game's
  IRQ latch write (base+0Bh) reaches the card as 'no IRQ' unless `gus real irq`
  is on: where the IT8888 sends an ISA IRQ is unknown and the driver's ISR
  claims its INTx unconditionally, a storm risk.

`card = sb` (PicoGUS in SB mode, or a real Sound Blaster):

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
- **IRQ**: an SB 2.0 has no status bit that can be read without acknowledging
  the interrupt, so block IRQs are **predicted from the sample rate** on the
  host clock. The game's read of 2xEh still goes to the card and drops its
  line. `F2h` raises the IRQ immediately.
- The emulated 8237's address and count advance in step, for games that read
  the DMA count to find the play position.

Not supported yet: recording and GUS DRAM readback (ISA to RAM), 16-bit DMA
channels (5 to 7, SB16 `Bxh`), more than one card at a time.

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

**GUS uploads default to PIO (`gus upload = pio`).** Real DDMA for GUS uploads (`gus upload = ddma`) hard-locked the PC at Doom's upload rate on 2026-12-11: 512-byte uploads every ~7 ms locked on the 17th cycle with a 10 ms TC poll, and on the 2nd cycle with a 1 ms poll and a clean finish (driver: cfg04=02800007, no retries, no overflow bits); the lock is inside the next arm. Traces: `isa8888-test\trace-lock1.txt`, `trace-lock2.txt`. In PIO mode the bridge writes the guest's buffer into GUS DRAM itself (address per byte, as gus-known-good-selftest-safe does; 1552 port writes per 512-byte upload, so ~30 ms at the measured 20 us per access) and never arms DDMA or sets reg 41h bit 0 on the card. The game's IRQ/DMA latch writes (base+0Bh) stay in the bridge (`gus pass latches`), and in ddma mode the card's kick has the rate bits and DMA IRQ enable cleared (`gus raw kick`).

**Quick GUS Doom test:** double-click `dev_gus_doom.bat`. It elevates, runs the card setup only on the first run after each boot, starts DOSBox-X with `gus-doom.conf`, a crash-safe trace and Doom (PIO uploads by default; `-Upload ddma` stops after 8 uploads unless `-MaxUploads` says otherwise), keeps old traces/logs, and copies a report to the clipboard (also `isa8888-test\last-report.txt`). `-DryRun` prints the commands only.


1. Bind the IT8888 to the `it8888vdma` driver. The floppy driver
   (`dftfdc`) matches the same hardware ID and has a newer date, so pick
   "IT8888 PCI-to-ISA VDMA/DDMA Diagnostic Driver" by hand in Device Manager
   (Update driver > Browse > Let me pick).
2. **Once per boot**, elevated, from `..\it8888vdma_win10_predosbox`:
   `it8888ctl init`, `it8888ctl bridge-iowin 0 28 3 0x8000 0x8fff`,
   `it8888ctl bridge-iowin 3 0 0 0x8000 0x8fff`. **Never twice in one boot**
   (see Open hardware questions).
3. Put the card in the mode you want (`pgusinit`, or the PicoGUS control port
   mapped with `cfgwrite 0x60 4 0xe20081d0`).
4. Elevated PowerShell: `.\start_isa8888.ps1 -Card gus` (or `sb`). It does not
   run init or bridge-iowin; it checks `info` (stops if cmd/status reads
   FFFFFFFF) and writes the decode windows only. Close `it8888ctl` afterwards.
5. Add a block from `dosbox-x/isa8888.conf.example` to `dosbox-x.conf` and turn
   off the emulated device on the same ports.
6. Start DOSBox-X. The log shows the port mapping, for example
   `ISA8888: guest ports 388-38B -> real 8788-878B`, and on exit a line of
   counters (port reads/writes, DDMA transfers, IRQs, watchdog finishes).
7. In the guest set `ULTRASND=240,1,1,5,5` or `BLASTER=A220 I5 D1 T3` to match.

`[isa8888]` settings: `enabled`, `card` (`generic`/`gus`/`sb`), `base`, `irq`,
`dma`, `ports`, `alias` (default `8000`), `ddma rate` (bytes/s, default
130000: a GUS upload is left alone until it would end at this rate, then reg 41h
is polled every 10 ms, so keep it above the real 110-120 KB/s), `status poll ms`
(default 2; 1 starved DOSBox-X with `cycles=max`), `gus real irq` (default off),
`trace file` (every bridge message and DMA step, committed to disk line by line so
it survives a hard freeze). On exit the log also shows port access time; 20 us
average was measured on 2026-12-11.

`ports` is a hex list of guest ranges. Each range goes to guest port + `alias`,
or to an explicit real port after `:`: `388-38b:8788` sends 388h-38Bh to real
8788h-878Bh. Defaults: gus `240-24f,340-347`; sb `220-22f,388-38b:8788`.
**Real ports 8380h-83FFh are the IT8888's own DDMA registers** (the driver's
init puts channel 0 at 8380h), so the bridge refuses to start if any range
lands there; that is why OPL cannot use the plain 8000h alias.

## Bring-up order

Each step only adds one unproven thing. Stop at the first surprise.

1. **OPL only** (`card = generic`, `ports = 388-38b:8788`, PicoGUS in SB/AdLib
   mode). Any game with AdLib music. Proves the backend, the port mapping and
   the IOCTL rate. No DMA, no IRQ.
2. **GUS PIO** (`card = gus`, `dma = -1`). `ULTRINIT`, then a player that pokes
   samples without DMA. Proves GF1 passthrough and the polled IRQ.
3. **GUS DMA upload** (`dma = 1`). This is `gus-ddma-tone-test` driven by a
   game: same IOCTLs, same order, same waits. Expect a short stall per sample
   while loading.
4. **SB single cycle** (`card = sb`): a game with plain `14h` effects. New on
   hardware here: guest I/O (OPL music, 2xEh acknowledge) reaching the card
   *while a DDMA transfer is running*.
5. **SB auto-init**: Doom or a mod player. New here: masking a channel in the
   middle of a transfer once per segment.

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
- **OPL window value** in `start_isa8888.ps1` for SB mode (`cfg5C =
  e2008788`) and the SB window (`cfg58 = e4008220`) are not confirmed on
  hardware.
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
- **Window size code.** The low bits of the top byte of a decode window look
  like a size code: `e2` = 4 ports, `e3` = 8, `e4` = 16, judging by
  `applydefs.ps1` (220h `e4`, 330h `e3`, 388h `e2`). Then the proven GUS
  value `e2008240` covers only 240h-243h, and the GUS profile, which polls
  base+6, probably needs `e4008240`. Unverified.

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

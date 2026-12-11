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
- **IRQ**: the status port (base+6) is polled once per emulated millisecond and
  the guest IRQ follows it. No INTx is needed.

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

1. Install and start the `it8888vdma` driver as before.
2. Put the card in the mode you want (`pgusinit`, or the PicoGUS control port).
3. Elevated PowerShell: `.\start_isa8888.ps1 -Card gus` (or `sb`). Close
   `it8888ctl` afterwards.
4. Add a block from `dosbox-x/isa8888.conf.example` to `dosbox-x.conf` and turn
   off the emulated device on the same ports.
5. Start DOSBox-X. The log shows the port mapping, for example
   `ISA8888: guest ports 240-24F -> real 8240-824F`, and on exit a line of
   counters (port reads/writes, DDMA transfers, IRQs, watchdog finishes).
6. In the guest set `ULTRASND=240,1,1,5,5` or `BLASTER=A220 I5 D1 T3` to match.

`[isa8888]` settings: `enabled`, `card` (`generic`/`gus`/`sb`), `base`, `irq`,
`dma`, `ports` (hex list, default per card), `alias` (default `8000`),
`ddma rate` (bytes/s, default 100000).

## Bring-up order

Each step only adds one unproven thing. Stop at the first surprise.

1. **OPL only** (`card = generic`, `ports = 388-38b`, PicoGUS in SB/AdLib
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
- **OPL window value** in `start_isa8888.ps1` for SB mode is by analogy with
  the proven 240h window.

## Tests

```
tests/run_tests.sh
```

Simulates the clock, the DDMA channel, a GF1 and an SB DSP, plus a guest with
an 8237 and RAM. It checks data integrity end to end (GUS upload including a
wrap inside the 64 KB page; SB single cycle; 8 seconds of SB auto-init with a
game-style refill after every IRQ), IRQ counts and timing, the 8237 shadow,
and the safety rules above.

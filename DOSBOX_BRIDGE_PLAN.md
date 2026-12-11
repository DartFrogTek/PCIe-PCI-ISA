# DOSBox bridge for the ISA8888 — design and build plan

> **Implementation started:** see `DFT_VMDA8/it8888vdma_dosbox_bridge/`. It targets
> DOSBox-X rather than Staging (the logic is in an emulator-independent core, so a
> Staging adapter is one extra file), covers phases A to D for 8-bit playback with
> polled/predicted IRQs (option B2), and needed none of the driver changes in
> section 4. Its README lists what is still unproven on hardware.

Goal: a DOS game running in DOSBox on Windows 10 talks to the **real** PicoGUS (or
any ISA sound card) through the ISA8888, including Sound Blaster / GUS DMA, using the
`it8888vdma` driver and the DDMA protocol proven on 2026-12-01.

Everything below builds on what already exists and was tested:

| Need | Already have |
|---|---|
| Port I/O to the card from user mode | `IOCTL_IT8888_PORT_READ/WRITE` (allowlisted 0x220–0x28F, 0x300–0x31F, 0x330–0x337, 0x388–0x38B, 0x8000–0x8FFF) |
| Host memory the IT8888 can DMA to/from | `dma-alloc-low` common buffer <16 MB, `IOCTL_IT8888_DMA_WRITE` / `DMA_DUMP` |
| Arm/run/teardown a DDMA channel | `DDMA_ARM`, `DDMA_START`, `DDMA_FINISH` (mask+clear, read-retry) |
| Virtual 8237 shadow (what the game programs) | `vdma8237.c`: `8237_OUT/IN/SNAPSHOT/PREPARE` reconstruct channel, address, count, mode from legacy port writes |
| IRQ plumbing | `IRQ_STATUS / WAIT_IRQ / IRQ_ACK`, DPC auto-finishes an armed channel |

What does **not** exist yet: the DOSBox side, and a proof that the card's IRQ reaches
the IT8888's INTx (`irq_count` has never moved, but nothing has asked for one yet).

---

## 1. Architecture

```
 DOSBox (x86 emu)                      bridge (in-process, user mode)              kernel
 ──────────────────                    ──────────────────────────────              ──────
 game OUT 0x2x0..0x2xF ──┐
 game OUT 0x22x / 0x388 ─┼─► passthrough I/O handler ──► PORT_READ/WRITE ─────────► IT8888 ──► ISA card
 game OUT 0x00-0x0F,     │
      0x80-0x8F (8237) ──┼─► vdma8237 shadow (in DOSBox, mirrored to driver)
                         │
 game unmasks channel ───┴─► bridge: copy guest RAM window → common buffer (RAM→ISA)
                             DDMA_ARM(ch, dir, count) + DDMA_START
                             device then pulls data by DREQ/DACK on the real ISA bus

 card raises IRQ ──► (a) IT8888 INTx → driver DPC: auto ddma-finish → WAIT_IRQ returns
                     (b) fallback: bridge polls device status (GF1 41h.6 / DSP 22Eh) ──► PIC_ActivateIRQ(n)
 after TC:           bridge: DDMA_FINISH; if ISA→RAM copy common buffer → guest RAM;
                     update 8237 shadow (current count = 0xFFFF, TC bit); re-arm if autoinit
```

Rules carried over from bring-up (non-negotiable in the bridge):

1. **Never read the DDMA slave window or IT8888 config while a channel is armed.**
   `ddma-r8/probe/poll` already refuse; the bridge must not add any new path.
2. **Completion → mask+clear immediately** (`DDMA_FINISH`), before any other bridge
   access. In IRQ mode the DPC already does this before user mode wakes.
3. **Only unmask channels with a real requester.** The bridge maps DOSBox's
   unmask to a real `DDMA_START` only for channels the card is configured on
   (PicoGUS: SB DMA ch 1, GUS DMA ch 1/3/5/7 per its settings). Any other unmask
   is shadow-only.

## 2. Which DOSBox

**DOSBox Staging** (C++17, clean `IO_RegisterReadHandler/WriteHandler`,
`DmaChannel` with `Register_Callback`, `PIC_ActivateIRQ`). DOSBox-X works too but its
hardware layer is larger. The bridge is one new source file + a config section;
nothing in the emulator core changes.

Build it as a normal Staging fork; the bridge is `#ifdef _WIN32` and opens
`\\.\IT8888VDMA` at startup. If the device isn't there, it logs and the game sees
nothing at those ports (same as no card).

## 3. Phase plan

Each phase is independently demonstrable and leaves a working tree.

### Phase A — PIO passthrough (no DMA, no IRQ)

- Register read/write handlers for the ranges in the allowlist. Every guest `IN`/`OUT`
  becomes one `DeviceIoControl` (~5–15 µs). That is fine for register-level traffic.
- Disable DOSBox's own `sblaster`, `gus`, `mpu401`, `oplmode` for those ranges so the
  emulated devices don't claim them.
- **Demo:** AdLib music in any game (pure OPL writes at 0x388), GUS PIO sample upload
  (games that don't use DMA), MPU-401 UART bytes out of the PicoGUS MIDI port.

Watch for: DOSBox issuing 16-bit `IN/OUT` to byte ports (pass as two bytes), and
port 0x2x1/0x2x3 GUS index/data pairs that must stay ordered — they will, since
each is a synchronous IOCTL.

### Phase B — IRQ

Two options; find out which one you have first.

**B1. Real INTx.** The IT8888 routes ISA IRQ3–15 to its PCI INTA#/INTB# (per
datasheet IRQ routing registers; also check whether the ISA8888 wires INTA# at all).
Test: `irq-status`, then `gus-ddma-tone-test … ` with the stream's `ctrl` argument set
to `0x21` (GF1 DMA IRQ enable) and the PicoGUS IRQ set to 5 or 7; then `irq-status`.
If `irq_count` moves, the driver already does the right thing: DPC auto-finishes the
channel and signals `WAIT_IRQ`. The bridge runs one thread blocked in `WAIT_IRQ` and
calls `PIC_ActivateIRQ(n)` when it returns. The driver needs to learn *which* ISA
IRQ fired (read the card's status: GF1 2x6h, SB 22Eh/mixer 82h) and the ISR must stop
claiming unconditionally on a shared line.

**B2. Polled.** If INTx never moves, synthesize IRQs from device status: the bridge
thread polls the card every ~1 ms (one IOCTL) while a transfer is live — GF1 reg 41h
bit 6 / IRQ status 2x6h for GUS, DSP read-status 22Eh bit 7 and mixer 82h for SB16 —
and raises the DOSBox IRQ. This is what the tone/wav tests do today and it is good
enough for games (SB block sizes are 1–8 ms).

Either way: when the game acknowledges the IRQ (reads 22Eh / 22Fh, or 2x6h), the
bridge passes that read through so the real card drops its line.

### Phase C — single-cycle DMA (SB `0x14`, GUS upload)

Hook `DmaChannel::Register_Callback` for channels the card uses. On **unmask**:

1. Take address/count/mode from the shadow (`8237_PREPARE` gives the same view the
   driver has; keep them in lock-step by mirroring every 8237 port write with
   `8237_OUT`).
2. RAM→ISA (mode "read" 0x08): `DMA_WRITE` the guest window (physical address from
   page+address, length = count+1, capped 64 KB, no 64 KB-boundary crossing — the
   game already obeys that) into the common buffer; `DDMA_ARM(ch, RAM_TO_ISA, 0,
   len, MASTER_CLEAR|UNMASK|NO_CFG_INIT)`; `DDMA_START`.
3. ISA→RAM (mode "write" 0x04, recording): arm with an empty buffer; after TC
   `DMA_DUMP` back into guest RAM.
4. Then the game sends the device command (DSP `0x14 len`, or GF1 41h) through the
   PIO path — that is the kick, exactly like `gus-dma-kick`.
5. On completion (IRQ or poll): `DDMA_FINISH`, set shadow current count to 0xFFFF
   and the TC status bit so a game polling 8237 status sees what it expects, raise
   the IRQ into DOSBox.

**Demo:** any SB 1.0/2.0 game using single-cycle DMA (most pre-1992 titles, Wolf3D
digital effects), GUS games that upload samples by DMA (Doom with GUS, Ultramid).

### Phase D — auto-init streaming (SB `0x1C`/`0x48`+`0x1C`, SB16 `0xC6`)

Games stream with auto-init DMA and a block size half the buffer; the card raises an
IRQ at every block boundary and the game refills the half it just played.

- If the IT8888 DDMA slave honors 8237 autoinit (mode bit 4): arm once with the full
  buffer and autoinit set; on each block IRQ, `DMA_WRITE` only the half the game
  rewrote (bridge tracks which half from the shadow's current address). Never finish
  until the game masks the channel or resets the DSP.
- If it does not (likely — test it: arm 8 KB autoinit, kick, watch GF1 address keep
  going past 8 KB or stop): re-arm on every block IRQ instead. That means the time
  between the device's IRQ and the bridge's `DDMA_ARM`+`START` must stay under one
  block (≥ 1 ms at 11 kHz/16-byte blocks, ~90 ms for typical 1 KB blocks). The
  `~15 µs` IOCTL cost makes that comfortable in B1 and workable in B2 (1 ms poll).

**Demo:** Doom with SB digital sound, any SB16 game, mod players.

### Phase E — polish

- Timing: DDMA runs ~110 KB/s now (single-transfer mode). SB16 at 44.1 kHz 16-bit
  stereo needs 176 KB/s. Switch the DDMA mode byte to demand/block mode (bits 7:6)
  once single mode is solid; PicoGUS supports demand mode. Measure with the stream
  tool before changing the bridge.
- 16-bit DMA channels (5–7) count in words; the common buffer and `count` math must
  halve. The IT8888 fixes width per channel (5–7 are 16-bit).
- Latency: everything above is synchronous per I/O. If a game's PIO traffic is heavy
  (GUS voice updates), batch writes into one IOCTL (`PORT_WRITE` array variant —
  small driver addition).
- IOMMU: the driver uses `MmAllocateContiguousMemorySpecifyCache` for the low buffer.
  With VT-d / Kernel DMA Protection on, IT8888 master writes get faulted. Either keep
  it off for this box or move to `WdfCommonBufferCreate` with a DMA enabler.

## 4. Driver work the bridge needs (small, all in `it8888vdma`)

1. `IOCTL_IT8888_PORT_WRITE_BATCH` — array of (port, width, value) in one call.
2. `IOCTL_IT8888_DMA_WRITE` already takes 64 KB; add `DMA_READ` of an arbitrary window
   (the `DMA_DUMP` path, but binary and up to 64 KB) for ISA→RAM.
3. IRQ: record which ISA IRQ fired (needs the IT8888 IRQ routing registers from the
   datasheet) and make the ISR acknowledge/decline properly on a shared INTx.
4. A `DDMA_ARM` flag to request 8237 autoinit (mode bit 4) and one to select
   demand/block mode (mode bits 7:6), both plumbed through `BuildMode()`.
5. `ddma-finish` from the DPC already covers "card interrupted mid-transfer"; keep it.

## 5. Order of work

1. Phase A in Staging, test with AdLib music — one evening, proves the plumbing.
2. Phase B1 experiment (`ctrl 0x21`, PicoGUS IRQ 5) — 10 minutes; decides B1 vs B2.
3. Driver items 1–2 and Phase C with a single-cycle SB game.
4. Autoinit experiment on the IT8888 (one `ddma-arm` with mode bit 4) — decides D.
5. Phase D, then E as measurements dictate.

## 6. Things to measure early, because they decide the design

- Does the IT8888 DDMA slave honor autoinit? (Phase D fork.)
- Does the card's IRQ reach INTx? (Phase B fork.)
- Demand-mode throughput vs single mode (Phase E; today ~110 KB/s single).
- IOCTL round-trip time on this machine (sets the Phase A/D budget).

# DDMA proven on PicoGUS (2026-12-01) and what changed because of it

## Result

`ddma_diag.ps1` run: ch1, RAM->ISA, 4096 bytes from a low (<16 MB) common buffer at
0x00FF0000, GF1 DMA kicked with reg 41h = 0x01.

- GF1 DMA address advanced 0x0000 -> 0x00FF (x16 = 4096 bytes), reg 41h bit 6 (TC) set.
- GUS DRAM 0x000000.. reads back the `a5` pattern that was in the host buffer.
- Bus Master Enable was already set on the root port (cmd 0x0405) and the IT8893
  (cmd 0x0007); cfg48 low byte 0 (PC/PCI DMA off), cfg54 bit 31 (DDMA-concurrent) set.

**IT8888 DDMA moves data end to end.  No further bridge/config exploration needed.**

## The post-TC hazard

After the transfer completes, the IT8888 stops claiming its DDMA slave window and
its PCI config space:

- reading +0..+5 of the window returned `ff ff ff ff ff` and the next access hard-froze
  the machine (first run);
- a config read of 0x04 returned `0xffffffff` (second run) - this is NOT a
  master-abort status, the whole dword is FF because the device did not respond;
- a posted write of MASTER CLEAR (+0Dh) brought it back; everything after that worked.

Rule: **after TC, the first thing that touches the IT8888 must be a posted write
(mask +0Fh = 0x04, then master clear +0Dh).  Detect completion on the ISA device
(GF1 reg 41h bit 6, SB DSP IRQ), never by reading the slave window.**

## Driver changes

- `IOCTL_IT8888_DDMA_FINISH` / `ddma-finish`: mask + master clear with posted writes,
  then exactly one config read; reports `cfg04=0xffffffff` if the device is still gone.
- `DDMA_R8`, `DDMA_PROBE`, `DDMA_POLL` return `STATUS_DEVICE_BUSY` while a channel is
  armed and not finished.  `ddma-poll` after `ddma-finish` still does the single +08 read.
- Interrupt DPC: if a channel is armed when an IRQ arrives, it is finished (posted
  writes only) before the IRQ event is signalled.  That is the DOSBox-bridge shape:
  game waits on DMA-TC IRQ -> bridge tears the channel down -> IRQ forwarded.
- ISR no longer calls `KeSetEvent`/trace at DIRQL (moved to DPC).  It still claims
  the interrupt unconditionally; revisit before sharing the INTx line.
- `IT8888_DDMA_STATE.AutoFinishCount`, `IT8888_DDMA_FINISH_RESULT` added to public.h.

## Tool changes

- `ddma-finish`
- `gus-ddma-tone-test <gus_base> <dram_addr> <bytes> [wave] [freq] [play_ms] [channel]`
  synthesize -> DMA_WRITE -> zero DRAM -> arm/start -> GF1 kick -> wait TC (ISA I/O) ->
  ddma-finish -> verify first 64 bytes -> play with the known-good voice path.
  `wave` = square | sine | noise | ramp.  `dram_addr` must be 16-byte aligned.

## Sound through the proven path

```powershell
.\dist\Debug_x64\it8888ctl.exe init
.\dist\Debug_x64\it8888ctl.exe bridge-iowin 0 28 3 0x8000 0x8fff
.\dist\Debug_x64\it8888ctl.exe bridge-iowin 3 0 0 0x8000 0x8fff
.\dist\Debug_x64\it8888ctl.exe cfgwrite 0x5C 4 0xe3008340
.\dist\Debug_x64\it8888ctl.exe cfgwrite 0x60 4 0xe2008240
.\dist\Debug_x64\it8888ctl.exe dma-free
.\dist\Debug_x64\it8888ctl.exe dma-alloc-low 65536

.\dist\Debug_x64\it8888ctl.exe gus-ddma-tone-test 0x8240 0x000100 8192 square 0x03c0 1500
.\dist\Debug_x64\it8888ctl.exe gus-ddma-tone-test 0x8240 0x000100 8192 noise  0x03c0 1500
.\dist\Debug_x64\it8888ctl.exe gus-ddma-tone-test 0x8240 0x000100 32768 sine  0x03c0 3000
```

If `ddma-finish` ever prints `DEVICE STILL NOT RESPONDING`, stop and reboot before any
further DDMA; do not read anything from the bridge.

## Addendum: the channel-0 freeze (second run)

A pasted line turned the channel argument into `init` -> 0.  Channel 0 was armed
and unmasked; nothing drives DREQ0 on the ISA8888, the floating pin read as a
request, the IT8888 started a DDMA cycle nobody acknowledged and parked the ISA bus.
Every PCI access to the bridge after that was retried until the machine froze.

- `gus-ddma-tone-test` now parses the channel strictly and refuses 0/2/6 (no DREQ
  source on this card); the "pasted path" case is rejected too.
- `ddma-finish` always returns its result struct; judge `cfg04==0xffffffff` in the tool.
- General rule: **never unmask a DDMA channel whose DREQ is not wired to a device.**

## gus-ddma-wav-stream

```
gus-ddma-wav-stream <gus_base> <wav> [dram_addr] [max_bytes] [chunk_bytes] [decimate] [ctrl]
gus-ddma-wav-stream 0x8240 .\e1m1.wav          # defaults: dram 0x100, 896 KB, 32 KB chunks, decimate 2
```
Any PCM WAV -> signed 8-bit mono, decimated, streamed into GUS DRAM one DDMA chunk at
a time (arm -> kick -> wait TC -> finish per chunk), spot-verified, then played once.
Observed DDMA rate on 2026-12-01 was roughly 120 KB/s, so a full 896 KB load is ~8 s.

## Streaming result and the post-TC window

`gus-ddma-wav-stream 0x8240 .\e1m1.wav`: 12 consecutive 32 KB chunks, 297 ms each
(~110 KB/s), every chunk TC + clean finish, 393 KB of Doom in GUS DRAM.  Chunk 12
reached TC but the config read immediately after the finish writes returned FF.
Same transient as the very first diag run; the device answers again a moment later.
GF1 flags TC on the ISA pulse while the IT8888 is still completing the PCI side.

- tool: 30 ms grace between TC and `ddma-finish`
- driver: `ddma-finish` retries the config read up to 20 x 10 ms and reports
  `retries=`; clears the 0x54 retry/discard overflow status bits (6 / 14) after a
  successful read so a retry storm does not leave sticky state.

## Why this matters

A 1990s ISA bus, an ITE bridge designed for Pentium-era boards, hanging off a PCIe
root port on a modern machine, with Windows 10 doing real bus-master DMA (IT8888 DDMA
slave channel) into a 2020s RP2040 card emulating a 1992 Gravis Ultrasound - and
audio comes out.  None of those four things were designed to meet the other three.

### Correction (chunk-1 freeze with a 30 ms grace)

Adding a 30 ms sleep between TC and the finish made it worse (froze on chunk 1).
Working theory: the IT8888 DDMA slave does not auto-mask on TC the way an 8237
does; while the channel sits unmasked with a wrapped count, any DREQ glitch starts a
new 64 KB transfer, and a CPU access during that is the freeze.  So: **mask the
channel the instant TC is observed**, then master clear, then let the driver's
config-read retry loop absorb the PCI-side settling.  The grace sleep is removed.

Experiment worth running if it recurs: disable DDMA-concurrent so the IT8888 holds
the PCI bus for the whole transfer instead of retrying CPU cycles:
`cfgwrite 0x54 4 0x0C003F3F` after `init` (the stream passes NO_CFG_INIT, so it sticks).

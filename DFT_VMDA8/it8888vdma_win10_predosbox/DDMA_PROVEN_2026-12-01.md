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

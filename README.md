# REAL PCIe to PCI to ISA BUS pathway.
### NO LONGER POTENTIAL IT FREAKING WORKS!!!

IT FREAKING WORKS ~~~ ISA DDMA ON WIN 10 ~~~ PCM AUDIO PLAYING ON A REAL ISA PICOGUS ON WIN10 !!!

A REAL WORLD FIRST!!! See https://www.vogons.org/viewtopic.php?t=111221 for more details.

[![WORLD FIRST - PCIe - PCI - ISA - PicoGus - Windows 10 - Kernel Driver - PCM Audio](https://github.com/DartFrogTek/PCIe-PCI-ISA/blob/main/thumbnail.png)](https://youtu.be/vemvmwXZD8I?si=CBGo3q4go7t-xuxj&t=32)

---

## Milestone: real ISA DMA audio on a modern PC (2026-12-01)

A 1990s ISA bus, an ITE IT8888 bridge designed for Pentium-era boards, hanging off a
PCIe root port on a current machine, with Windows 10 doing **real bus-master DMA**
into a 2020s RP2040 card emulating a 1992 Gravis Ultrasound — and Doom's E1M1 comes
out of the speakers.

What was demonstrated, with logs in `DFT_VMDA8/it8888vdma_win10_predosbox/DDMA_PROVEN_2026-12-01.md`:

- **IT8888 DDMA (Distributed DMA) slave channels work as a streaming engine.**
  Channel 1, RAM→ISA, 32 KB per transfer, ~110 KB/s sustained, 28 consecutive
  transfers (896 KB) with terminal count on every one and zero retries on teardown.
- **The host is the IT8888 itself**: it is programmed through its 16-byte DDMA
  register window (Cfg 40h–4Ch base/enable), requests the PCI bus, and writes/reads
  system memory as a PCI master through the IT8893 and the root port. No legacy
  8237 in the chipset is involved.
- **PicoGUS in GUS mode receives the data via DACK/TC exactly like a real GUS would**,
  flags DMA terminal count in GF1 reg 41h, and plays the DRAM region with the GF1
  voice engine.

Three ways to hang the machine were found and each now has a rule in the driver
and tool:

1. Never read the DDMA slave window (+0..+F) or the bridge's config space while a
   channel is armed; after TC the IT8888 briefly stops claiming both.
2. The instant the device reports completion, **mask (+Fh) and master-clear (+Dh)
   with posted writes** before anything else touches the bridge (`ddma-finish`).
3. Never unmask a channel whose DREQ is not wired to a real device (a floating
   DREQ0 looked like a request and parked the ISA bus).

Working end-to-end commands:

```
it8888ctl gus-ddma-tone-test 0x8240 0x000100 8192 square     # synth tone -> DDMA -> play
it8888ctl gus-ddma-wav-stream 0x8240 .\e1m1.wav               # whole WAV -> DDMA chunks -> play
```

The floppy side (`DFT_FDC_WIN10`, pass 1.17 / build 18) is built and installed and
waits only on the 14.318 MHz oscillator for B30/OSC on the ISA8888 — the DTK PII-101
derives its 300 kbps clock and data-separator reference from it, which is why two
cards and two cables gave "missing address mark" at every data rate while seeks worked.


---

This repository contains information and files on how to potentially provide modern systems with an ISA bus including ISA DMA.

More even more historical dev information that's available on the "dISAppointment - LPC to ISA adapter - ISA on modern motherboard" thread.
https://www.vogons.org/viewtopic.php?t=93291


## IT8888 based ISA8888 PCI to ISA Card
- This card/breakout board should allow a user-provided ISA Card to be translated into a PCI card via IT8888.
- ISA DMA is facilitated by PCI bus mastering through the IT8888 chip.
- Project is in KiCAD format.
- *WIP*

## ACPI SSDT 
- A way to configure motherboard bus bridges to allow I/O forwarding.
- *Boilerplate implementation*, given to me by an absolute legend.
- Added steps on how to find bridge and modify `IT8893_ACPI_SSDT.asl` for compiling.
- `IT8893_ACPI_SSDT.asl` Compiles *UNTESTED - DO NOT USE*

## DXE Driver
- Last resort, given to me by an absolute legend.
- *Boilerplate implementation*

## GRUB
- It's possible to configure PCI bridges using GRUB, avoiding the need for DXE Drivers or ACPI SSDT. 
- Requires GRUB and potentially turning off secure boot. 

## CHIPSEC
- Various LPC DMA tests with CHIPSEC
- Scripts get placed in 'chipsec-1.13.11\chipsec\modules\common'
- Tests are ran with:
  - "python chipsec_main.py -m common.lpc_dma_check"
  - "python chipsec_main.py -m common.lpc_dma_z390_test"
  - "python chipsec_main.py -m common.lpc_dma_h81_z390_test"
- *Tests work, but might crash your system.*

## Extras
- Datasheets, Documents, Pin Mappings.

## Thanks
- Everyone at Vogons, seriously thanks.
- Absolute Legend #1, #2, and #3. [Names redacted to protect their jobs]
- My wife.

Without my wife, everyone at Vogons, and the legends, none of this would likely exist. 

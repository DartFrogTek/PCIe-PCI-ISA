# Note (2026-12-14): 1.16 / 1.17 changes rolled back, kept in git

Commit 3433de4 (2026-12-11) put this tree back to pass 1.15 / build 16.  The
1.16 and 1.17 work is still in git if it is needed:

- **Reset without the DSR write** (1.17, commit 16d88a5): `FdcReset` must not
  write base+4.  On 765/8272/37C65 boards that port is the read-only MSR, and the
  write hung the ISA cycle on the DTK PII-101.  The 1.15 code here still writes
  it: use the manual DOR/CCR reset (`scripts\fdc_bringup.ps1`) instead of
  `dftfdcctl reset`.  Seen again 2026-12-14: a write to base+4 on this card is
  taken as a command byte (MSR goes to D0 with an invalid-command result
  pending), so it is not a hang as such, but the next command is refused until
  the result is read.  To get the fix back:
  `git show 16d88a5 -- DFT_FDC_WIN10/driver/fdc_cmd.c`
- **360k-250 geometry** and the `pci=bus:dev.fn` listing (1.17, 16d88a5).
- **NDM-aware PIO loop, no-TC success rule, DISPATCH-level data phase, IRQL fix,
  head settle, bounce buffer below 16 MB** (1.16, commit 592e34e).
- **Not to restore as written:** the 1.16 DDMA completion check reads the
  channel's status/count (+4/+5/+8) after the result phase without finishing
  first.  That breaks the "never read a live DDMA window" rule found in the
  sound work (DFT_VMDA8\FIX_PLACEMENT_AUDIT.md, rule 3) and can freeze the bus.

Floppy work is moving onto the it8888vdma driver (DFT_VMDA8); this driver is
kept for reference.

# Pass 1.14 / build 15 experimental DDMA channel-2 path

This build keeps the known-good PIO/retry dumper and adds an experimental IT8888 DDMA channel-2 implementation for floppy READ DATA.  The new test path is intentionally separate:

```powershell
.\dftfdcctl.exe --index 0 transfer ddma
.\dftfdcctl.exe --index 0 read-sector 0 dma_lba000.bin
.\dftfdcctl.exe --index 0 dump-image-ddma 360k disk360_dma.img 12
```

Start with one sector before running a full DDMA dump. If DDMA is wrong or unsupported on the current bridge/card setup, switch back with `transfer pio` and use the existing `dump-image` command.

# DFT_FDC_WIN10 — Pass 1 KMDF ISA 5.25" Floppy Bring-up Driver

This is **Pass 1** of the two-pass driver plan.

Pass 1 is a hardware bring-up and diagnostic driver:

- load a clean KMDF driver named `dftfdc.sys`
- expose a control device at `\\.\DftFdc0`
- query the IT8888 PCI config interface when available
- talk to a standard PC-compatible ISA FDC at `0x3F0-0x3F7`
- reset the FDC
- set the data rate for 360K or 1.2M 5.25" media
- recalibrate the drive
- seek
- run `READ ID`
- read sector 0 using a polling/PIO fallback path
- keep the IT8888 DDMA channel-2 hook isolated for the real DDMA path

Pass 2 will wrap the sector engine as a removable block device so Windows Mount Manager can assign any available drive letter.

## Build

From a normal Developer Command Prompt or PowerShell/CMD window:

```bat
build_all_direct.bat Debug x64
```

The script stages files into:

```text
dist\Debug_x64
```

Expected output:

```text
dftfdc.sys
dftfdc.inf
dftfdc.pdb
dftfdcctl.exe
```

## Install / test signing

Enable test signing on the target machine if needed:

```bat
bcdedit /set testsigning on
```

Reboot, then install from an elevated command prompt:

```bat
pnputil /add-driver dist\Debug_x64\dftfdc.inf /install
```

The INF matches the IT8888 PCI ID by default:

```text
PCI\VEN_1283&DEV_8888
```

If your bridge enumerates with a different hardware ID, edit `driver\dftfdc.inf`.

## User-mode diagnostic tool

Open the device:

```bat
dftfdcctl version
```

Suggested pass-1 test sequence:

```bat
dftfdcctl version
dftfdcctl probe-bridge
dftfdcctl probe-fdc
dftfdcctl geometry 360k
dftfdcctl reset
dftfdcctl recal
dftfdcctl seek 0
dftfdcctl read-id
dftfdcctl read-sector 0 boot360.bin
```

For 1.2M media:

```bat
dftfdcctl geometry 1200k
dftfdcctl reset
dftfdcctl recal
dftfdcctl read-id
dftfdcctl read-sector 0 boot1200.bin
```

## Notes

The first sector-read path uses the FDC non-DMA/polling mode so that FDC port access, motor control, seek, result phase handling, and CHS translation can be proven before the DDMA path is finalized.

The real ISA DDMA channel-2 hook is present in `driver\it8888_ddma.c` and is intentionally isolated. Fill in the IT8888-specific DDMA register sequence there once you want to flip sector I/O from polling/PIO fallback to IT8888-backed DDMA.

The project intentionally does **not** copy the old IT8888/GUS diagnostic driver files. It reuses the build/layout/IOCTL pattern with new names and a new floppy-centered implementation.

## Build note: no WindowsKernelModeDriver10.0 MSBuild toolset required

`build_all_direct.bat` intentionally uses the same practical pattern as the working
IT8888 driver bring-up: it calls VS `vcvars64.bat`, discovers the installed WDK
version, adds the WDK/KMDF include and lib paths explicitly, compiles the kernel
objects with `cl.exe`, links `dftfdc.sys` with `link.exe`, then builds the user
control tool.

This avoids depending on the Visual Studio WDK MSBuild integration/toolset name
`WindowsKernelModeDriver10.0`, which is not always installed even when the WDK
headers and libraries are present.


## pass1_compile_fix_2026_06_18

This tree uses the direct vcvars64 + explicit WDK include/lib build path and avoids the VS `WindowsKernelModeDriver10.0` MSBuild toolset dependency. The bridge PCI bus-interface GUID is defined locally in `it8888_pci.c`, and `trace.c` includes `stdarg.h` for the kernel debug trace helper.

## Pass 1.1: instance and raw-port FDC bring-up helpers

This build adds the next hardware bring-up layer after the first successful install:

- per-instance device names: `\\.\DftFdc0`, `\\.\DftFdc1`, ...
- `dftfdcctl list`
- `dftfdcctl --index N ...`
- raw I/O reads/writes for diagnostic probing
- primary/secondary FDC port scans
- selectable active FDC base
- explicit IT8888 positive I/O decode command for 0x3F0 and/or 0x370
- PCI config dump helper

Suggested next sequence on the test PC:

```powershell
cd .\dist\Debug_x64
.\dftfdcctl.exe list
.\dftfdcctl.exe --index 0 scan-fdc
.\dftfdcctl.exe --index 1 scan-fdc
.\dftfdcctl.exe --index 0 pci-dump 0x50 0x30
.\dftfdcctl.exe --index 1 pci-dump 0x50 0x30
```

Then try the explicit decode claim one instance at a time:

```powershell
.\dftfdcctl.exe --index 0 enable-fdc-decode primary
.\dftfdcctl.exe --index 0 probe-fdc
.\dftfdcctl.exe --index 0 scan-fdc

.\dftfdcctl.exe --index 1 enable-fdc-decode primary
.\dftfdcctl.exe --index 1 probe-fdc
.\dftfdcctl.exe --index 1 scan-fdc
```

For a controller at the secondary range:

```powershell
.\dftfdcctl.exe --index 0 enable-fdc-decode secondary
.\dftfdcctl.exe --index 0 set-base secondary
.\dftfdcctl.exe --index 0 probe-fdc
```

The positive I/O decode command programs IT8888 I/O positive decode register 0 as an 8-byte fast decode window for `0x3F0` or `0x370`. With `both`, it programs register 0 for `0x3F0` and register 1 for `0x370`.


## Pass 1.1 access fix

The diagnostic named devices `\\.\DftFdcN` now get an explicit permissive SDDL for bring-up so `dftfdcctl.exe` can open them from a normal shell. This fixes `Open \\.\DftFdc0 failed: 5`.

## Pass 1.2 alias decode note

If primary/secondary low legacy I/O ports read back all `FF` even after enabling decode,
try the alias decode commands:

```powershell
.\dftfdcctl.exe --index 0 enable-fdc-decode primary-alias
.\dftfdcctl.exe --index 0 scan-fdc
.\dftfdcctl.exe --index 0 probe-fdc
```

Alias mode programs the IT8888 positive I/O window at the legacy FDC base with the
IT8888 alias bit set, but uses a high CPU-side access base:

* primary FDC: decode base 0x03F0, access base 0x83F0
* secondary FDC: decode base 0x0370, access base 0x8370

This is intended for modern PCIe/PCI paths where low legacy I/O cycles such as
0x03F0 may not be forwarded to the add-in bridge, while high PCI I/O aliases are.


## Pass 1.5 safety notes

`enable-fdc-decode` no longer performs any immediate port reads. Use `raw-in-walk <base> <len>` to identify the exact port that hangs, because it prints before each single-port IOCTL. Avoid broad `raw-in-range` on marginal ISA cards or side-effectful ports.


## Pass 1.7 sector PIO fix

Changes from 0.1.6 build 7:

- Version is now 0.1.9 build 10.
- Single-sector READ DATA now uses command `0x46` instead of multi-track `0xC6`.
- Single-sector READ DATA now sets EOT to the requested sector instead of the full track SPT.
- `read-sector` prints PIO diagnostics: bytes read, last MSR, debug flags, and result bytes.
- On failed reads with partial data, `dftfdcctl` writes `<out.bin>.partial`.

This specifically targets the observed failure where READ ID works but `read-sector` returns truncated-looking result bytes and no output file.


### Changes from 0.1.7 build 8 to 0.1.9 build 10

- Sector PIO read now treats a 512-byte data transfer followed by a matching trailing C/H/R/N result tail as success.
- This is a pass-1 diagnostic compatibility fix for controllers that return/leave only the tail of the READ DATA result visible after a successful PIO data phase.
- Short-result debug no longer misclassifies C/H/R/N tail bytes as bad ST0/ST1/ST2 status.


### Changes from 0.1.8 build 9 to 0.1.9 build 10

- Sector PIO read now accepts the observed successful-data/end-of-cylinder result case: 512 data bytes read plus full result `40 80 00 C H R 02`.
- This is treated as a pass-1 diagnostic success because the payload is complete and CHRN matches, even though the FDC reports End-of-Cylinder/End-of-Track rather than a clean DMA-terminal-count style completion.
- Added debug flag `0x20` (`DFTFDC_READDBG_EOC_ACCEPTED`).

Known-good hardware state from bring-up:

- DTK PII-101 FDD-II ISA controller at primary alias `0x83f0`.
- TEAC FD-55GFR with `D1`, `DC`, `I`, and `LG` jumped.
- LG jumper fixed density-select polarity; READ ID succeeds at 500/300/250 kbps.


## Pass 1.10 notes

- Version 0.1.10 build 11.
- 360K geometry now defaults to 300 kbps metadata and enables double-step seeks for 360K/DD media in a 1.2M/96-TPI drive. The FDC seek goes to physical cylinder `logical * 2`; READ DATA still requests the logical CHS value.
- Diagnostic PIO reads now return success and write the requested `.bin` whenever a full 512-byte sector payload is captured, even if the trailing 765 result phase is short or reports an EOC/terminal-count warning. Tiny 7-byte result-only transfers still fail and are written as `.partial`.
- EOC acceptance now allows ST0 with the head bit set (`44 80 00 C H R 02`) as well as head-0 (`40 80 00 C H R 02`).


## Pass 1.11 speed dump

Version 0.1.11 build 12 adds a fast one-process dump command:

```powershell
.\dftfdcctl.exe --index 0 dump-image 360k disk360.img
```

Speed changes:
- Removes the 5 second post-data IRQ wait from PIO sector reads; result phase is drained directly.
- Keeps the spindle motor running instead of paying a 500 ms spin-up delay for every sector.
- Skips redundant seeks when consecutive reads stay on the same physical cylinder.
- Allows 360K double-step physical cylinders up to 78 in a 1.2M drive.
- The dump command writes one image file directly and does not print a hexdump per sector.

Expected 360K image size: 368,640 bytes.

## Pass 1.12 retrying fast dump

Version 0.1.13 build 13 keeps the Pass 1.11 fast `dump-image` path but makes it recovery-oriented instead of aborting on the first weak sector.

New usage:

```powershell
.\dftfdcctl.exe --index 0 dump-image 360k disk360.img
.\dftfdcctl.exe --index 0 dump-image 360k disk360.img 20   # optional retry count
```

Changes:

- `dump-image` now retries each failed sector before giving up. Default is 12 attempts; optional fourth argument overrides it, capped at 100.
- Any attempt that returns a full 512-byte sector is accepted and written into the image.
- Recovered sectors are logged as `RECOVER` in `<out.img>.badmap.txt`.
- If a sector cannot be recovered after all retries, the dumper writes a 512-byte `0xF6` filler sector, logs it as `BAD`, and continues the image instead of aborting.
- Progress is printed once per track instead of once per sector.
- The output image is always laid out to the requested geometry size if the command completes. For 360K that is 720 sectors / 368,640 bytes.

This was added after LBA 196 (`C/H/S=10/1/8`) failed several times with a 7-byte result packet (`44 20 00 0a 01 08 02`) but then succeeded on retry 5 with a full 512-byte sector. That proves the sector was recoverable and the dumper needed retry/recovery policy, not a full abort.


## Pass 1.13 - verified image dump

Adds `dump-image-verify <360k|1200k> <out.img> [attempts]`. This mode reads each sector until two full 512-byte reads match, so it can catch silent shifted/corrupt full-length PIO reads that a plain `data_bytes == 512` fast dump may accept. It logs `MISMATCH`, `SINGLE`, and `BAD` events to `<out.img>.verifylog.txt`.

## Pass 1.15 / build 16 - safer DDMA sequencing

Version 0.1.15 build 16 keeps the known-good PIO path and updates the experimental
IT8888 DDMA floppy path after testing showed that isolated DDMA sector reads were
real and repeatable, while the fast sequential DDMA image dumper was not yet
trustworthy.

Changes:

- DDMA read-sector now clears the IT8888 DDMA channel-2 state before programming
  each sector.
- DDMA read-sector now drains any stale FDC result bytes before issuing the next
  READ DATA command.
- DDMA read-sector still uses single-sector READ DATA (`0x46`) with EOT set to
  the requested sector.
- Added debug flag `0x200` (`DFTFDC_READDBG_CHRN_MISMATCH`) when a clean-status
  DDMA read returns a result packet whose final C/H/R/N does not match the
  requested sector. The sector payload is still returned during pass-1 bring-up
  because earlier DDMA tests showed repeatable good payloads with suspicious
  result CHRN bytes.
- Added `dump-image-ddma-safe <360k|1200k> <out.img> [retries]`.
  This is slower than `dump-image-ddma`: it performs reset/recal recovery on
  track boundaries and after failed DDMA attempts, and logs recovery details to
  `<out.img>.badmap.txt`.

Suggested DDMA testing sequence:

```powershell
.\dftfdcctl.exe --index 0 version
.\dftfdcctl.exe --index 0 fdc-init-primary
.\dftfdcctl.exe --index 0 geometry 360k
.\dftfdcctl.exe --index 0 transfer ddma
.\dftfdcctl.exe --index 0 reset
.\dftfdcctl.exe --index 0 recal
.\dftfdcctl.exe --index 0 read-id
.\dftfdcctl.exe --index 0 read-sector 0 ddma_lba000.bin
```

Then try the safer dumper, not the fast DDMA dumper:

```powershell
.\dftfdcctl.exe --index 0 dump-image-ddma-safe 360k disk360_ddma_safe.img 20
```

The PIO dumper remains the current best archival path until the DDMA result/TC
behavior is fully characterized.

# SB step test and PicoGUS SB mode: for the coordinator's review

Status 2026-12-12 07:45, second revision (after the coordinator's review):
- Code and a write-up only. No it8888ctl run, no card access, nothing
  committed.
- Nothing has been sent to the person yet.
- Statements marked "guess" are not verified.

The person remembers the earlier SB freeze at `.\start_isa8888.ps1 -card sb`.
That script is not in the procedure any more, and `-Card sb` now refuses to
run (section 3).

## 1. What was built

All of it8888ctl is in `tools\it8888ctl\x64\Debug\it8888ctl_dev.exe`, built
07:44 with cl /W3 and no warnings. The exe from before the SB work is kept at
`C:\Users\Neptune\AppData\Local\Temp\claude\s\789617826309\scratchpad\it8888ctl_dev-before-sb.exe`.

### `it8888ctl sb-step-test <stage>` (stages 2-7)
- **Same rules as ddma-step-test:**
  - Every step is logged and flushed before it runs, to
    `sb-step-<stage>-<date>.log` in the current folder.
  - A read-only preflight runs first.
  - The DDMA window is touched only by DDMA_ARM, DDMA_START and DDMA_FINISH,
    and the driver settles before each.
  - Each card access is timed. One taking 20 ms or more, or refused by the
    driver, stops the test. An all-ones config read stops it too. Nothing is
    retried.
  - Once a transfer has started, every stop path finishes the channel first,
    then resets the DSP so the card drops DREQ.
- **Preflight** (read-only) checks:
  - driver features include 00000003
  - the driver was not reinstalled this boot
  - cmd/status
  - cfg40-54 equal what `init` writes
  - cfg58 = E4008220
  - the driver is started
  - stages 4-7 only: DDMA ch1 base 8390 and a DMA buffer below 16 MB
- **Every stage starts with** one read of 822E, then a DSP reset; AAh must
  come back within 100 ms. If it does not (GUS mode reads FF), the log says
  "NO SB DSP" and nothing more is sent: exit 4.
- **Guard rails:** channel 1 and base 8220 only, rate 4-22 kHz, bytes
  64-16384, stage 7 at most 7,936 bytes per block.

### `it8888ctl pgus-check` (new, read-only)
Used by the mode-switch script.
- **What it reads:** knock, select and read, for protocol (01h), firmware
  string (02h), boot mode (03h), SB port (06h, low byte at 81D1 and high at
  81D2), SB type (31h), SB IRQ (32h) and SB DMA (33h).
- **Timing:** each access is timed and logged (flushed) first. One that takes
  20 ms or more, or is refused, stops at once with exit 1.
- **No card:** a protocol of FFh, or a firmware string that is all FFh, gives
  exit 4.
- **What it writes:** only the knock (CCh) and the register selects. In
  v4.1.1 `select_picogus` changes no setting; it only resets the string read
  index.
- **Output:** it ends with machine-readable `PGUS ...` lines and
  "end: pgus-check OK, nothing written".

### Dry runs (no hardware)
The test program uses a fake driver, a fake SB DSP and a fake PicoGUS control
port. It is in
`C:\Users\Neptune\AppData\Local\Temp\claude\s\789617826309\scratchpad\sbh`.

| Run | Result |
|---|---|
| sb-step-test 2, SB mode | reset AA, version 4.05, "end: stage 2 done, no freeze" |
| sb-step-test 2 and 5, GUS mode (all FF) | "NO SB DSP ... nothing more was sent", 5 port accesses, nothing armed, exit 4 |
| sb-step-test 3 | "mixer 82h before 20, after F2h 21, after the acknowledge 20: 8-bit IRQ raised and acknowledged" |
| sb-step-test 4 | 1 arm, 1 finish, 6 port accesses while armed |
| sb-step-test 5 | 22 port accesses while armed (1 ms polls) |
| sb-step-test 6 count=3 | 3 arms, 3 finishes |
| sb-step-test 7 seconds=2 | 2 segments; quiet by default, polls with poll= |
| slow access (25 ms) injected | "SLOW: read 822C took 37.2 ms: stopping", then finish, then DSP reset |
| finish reads all ones | "IT8888 NOT RESPONDING: stop, reboot" |
| pgus-check, GUS-mode card | protocol 4, "picogus-gus v4.1.1", boot mode 1, SB 220/2/5/1, exit 0, 40 port accesses |
| pgus-check, no card | stops after 3 accesses, exit 4 |
| pgus-check, slow access | stops at the 5th access, exit 1 |

## 2. Mode switch: `pgus_set_sb_mode_safe.ps1`

The script is in `DFT_VMDA8\it8888vdma_win10_predosbox`, next to
`pgus_set_gus_mode_safe.ps1`.

### Same as the GUS script
- the `dist\Debug_x64\it8888ctl.exe` it uses
- `bridge-iowin 0 28 3 0x8000 0x8fff` and `bridge-iowin 3 0 0 0x8000 0x8fff`
- `cfgwrite 0x60 4 0xe20081d0`
- `pgus-write8 0x03 <mode>` and `pgus-write8 0xE1 0xFF`
- no CMD_REBOOT
- `restore_8888_8893_min.ps1` at the end
- no `init`: the GUS script does not run init either

### Different from the GUS script
- **Reads first.** Before any write, `it8888ctl_dev.exe pgus-check` replaces
  `pgus-protocol` and `pgus-fwstring`. It stops at a slow, refused or
  all-ones read.
- **Stops without writing unless all of these hold:**
  - protocol 4
  - firmware string exactly `picogus-gus v4.1.1`
  - boot mode 1
  - SB port 220h, IRQ 5 and DMA 1
- **Never writes port, IRQ or DMA.** If they differ, it stops and prints them.
- **"Nothing to do".** If the card already runs `picogus-sb v4.1.1` in mode 5,
  it stops and says so.
- **Logging.** Every step goes to `pgus-mode-<date>.log` before it runs, and
  the check has its own `pgus-check-<date>.log`.
- **Boot marker.** The script refuses if any card setup ran this boot. Before
  opening the windows it writes "<boot> pgus-mode" to the shared marker, so
  neither setup can open them again in the same boot.
- **Quiet after the save.** It waits 2 s after CMD_SAVE with nothing on the
  bus, and never reads the card after the save. In v4.1.1 the save erases and
  writes a flash sector with interrupts off, right after the write that asked
  for it. A card access during that time would stall (guess: tens to a few
  hundred ms).
- **Return path.** `-BackToGus` does the same in reverse: it expects
  `picogus-sb v4.1.1` in mode 5, then writes mode 1 and saves.
- **Dry runs.** `-WhatIf` prints the exact commands and runs nothing.
  `-CheckLogForTest <log>` is for dry runs only.

### Writes to the card through the bridge (flagged)
The only writes from Windows are these:
- **IT8888 and bridge config writes:** the two `bridge-iowin` calls, and
  `cfgwrite 0x60 4 0xe20081d0`.
- **Card port writes for the check:** 9 knocks plus 9 selects, all read-only
  in effect. These are 18 of pgus-check's 40 port accesses; the other 22 are
  reads.
- **The real writes:** `pgus-write8 0x03 0x05`, which writes CCh and 03h to
  81D0 and 05h to 81D2. Then `pgus-write8 0xE1 0xFF`, which writes CCh and
  E1h to 81D0 and FFh to 81D2.
- **The restore:** `restore_8888_8893_min.ps1`, 10 config writes to the root
  port and the IT8893.

### Checked against the PicoGUS v4.1.1 tag
I fetched the tag source: tag v4.1.1, commit
74f57e56217066a5ed29bc4fb140308577e9a44e, from raw.githubusercontent.com.
The files are in
`C:\Users\Neptune\AppData\Local\Temp\claude\s\789617826309\scratchpad\dl\picogus-v4.1.1`:

| File | SHA-256 |
|---|---|
| common/picogus.h | 98ad6477a8378f95f0de55b15073f3fefc1f37903f12171387c4453c05a007aa |
| sw/picogus.cpp | 1503b9fc93d1b82ab15317774c04610a5accb0fde82734efaa26a4390651cef6 |
| sw/multifw/bootloader.c | 9d794524c1aead696314be3c012d07dd98dbfebaaa6cd710cf0d2545ed66f338 |
| sw/system/flash_settings.c | ba3e1e2457168422e165a69fc17f2247826b96103b0e3a9617a4cec53638daed |
| pgusinit/pgusinit.c | 38341eb01d6d957c4b8e9320d0617535b546ff9e344ca8ad3808201c52847360 |
| sw/CMakeLists.txt | 4ffe6ee9fbe05261c772d94f09614d5608b5ff3287458e9894c6594b750f9152 |

What the source says:
- **Ports and protocol:**
  - CONTROL_PORT 1D0h, DATA_PORT_LOW 1D1h, DATA_PORT_HIGH 1D2h,
    PICOGUS_PROTOCOL_VER 4.
  - A CCh write to 1D0h sets `control_active`. The next 1D0h write selects
    the register. 1D2h and 1D1h writes go to that register.
  - This matches what `pgus_select` and `pgus_write8_value` in it8888ctl do.
- **Modes:** GUS_MODE 1, SB_MODE 5.
- **Commands:** CMD_BOOTMODE 03h, CMD_SBPORT 06h, CMD_SBTYPE 31h, CMD_SBIRQ
  32h, CMD_SBDMA 33h, CMD_SAVE E1h, CMD_REBOOT E2h.
  - These are the same as in main, so the plan's earlier numbers were right.
- **Boot mode write:** writing 03h sets `settings.startupMode`; nothing else
  happens.
- **Save:** writing E1h queues `saveSettings`, which runs at the end of that
  same I/O write: a flash erase and program with interrupts disabled.
- **Reboot:** CMD_REBOOT puts the mode in a watchdog scratch register and
  reboots the card. We do not send it.
- **At power-on:** the multifw boot loader finds no scratch value after a
  cold boot. It then boots the firmware slot given by the saved
  `startupMode`. Slot 5 is pg-sb, slot 1 is pg-gus.
  - So "write mode, save, cold power cycle" is enough, and needs no reboot
    command.
- **Firmware string:** `PICO_PROGRAM_NAME " v" PICO_PROGRAM_VERSION_STRING`.
  The program names are "picogus-gus" and "picogus-sb", and the version is
  4.1.1. So the expected strings are `picogus-gus v4.1.1` now and
  `picogus-sb v4.1.1` after the switch.
  - Guess: the card prints exactly this. The person's earlier pgus-fwstring
    output is not in the repo to compare against.
- **SB settings:** the SB settings are readable from the GUS firmware: the
  read handlers have no `#ifdef` around them. The defaults are port 220h,
  IRQ 5, DMA 1.
- **pgusinit `/mode`:** it does knock, 03h, value, delay, then optionally
  save, then **CMD_REBOOT**, a live card reboot. That is one more reason not
  to use it through the bridge.

### Was `pgus_set_gus_mode_safe.ps1` ever run successfully on this hardware?
I can't confirm it.
- **Git history:** the script came in commit c07f77c (2026-05-19,
  "ignore"), together with `test_sb.ps1` and `picogus_sb_dma_test.ps1`.
  Nothing has changed it since.
- **No run record:** the script writes no log. No log, txt or md file in the
  repo mentions running it, and I found no `pgus-fwstring` output anywhere.
- **Indirect evidence only:**
  - The card was in SB mode on 2026-12-11, when the SB runs locked the PC
    four times. It has been in GUS mode since.
  - Something switched it back to GUS. That could be this script,
    `test_sb.ps1`-style commands, pgusinit, or a re-flash.
  - The repo does not say which.
- **What we do know works:** the cfg60 = E20081D0 control window. The README
  notes that the firmware string was read through it on 2026-12-11.
- **Ask the person:** how did the card get back to GUS mode after 2026-12-11?

### Was it start_isa8888.ps1 that froze? (facts plus one guess)
- **Fact (README, Open hardware questions):** the *old* `start_isa8888.ps1`
  re-ran `init` and both `bridge-iowin` on a bridge already set up that boot,
  and the PC hard-froze.
- **Guess:** that matches the person's memory. The freeze may have been the
  second init, not the SB windows.
- **Fact:** after `cfgwrite 0x58 4 0xe4008220` (2026-12-11), reads of 58h and
  60h returned FFFFFFFF. Cause unknown.
- **So, flagged:** the cfg58 = E4008220 write is the one SB-specific config
  write left in the procedure. dev_sb_setup does it once, right after
  bridge-iowin, in the slot where the GUS setup writes cfg5C and cfg60.
- **Option for you to decide (not in the run sheet):** in a GUS-mode boot,
  write cfg58 = E4008220 once as the last setup step, with nothing then
  answering at 220h. That would test the write by itself before the mode
  switch.

## 3. Per-boot setup: `dev_sb_setup.ps1`

The script is in `DFT_VMDA8\it8888vdma_dosbox_bridge`, next to
`dev_gus_doom.ps1`.

Line by line against the card setup in dev_gus_doom.ps1:

| dev_gus_doom.ps1 (GUS) | dev_sb_setup.ps1 (SB) | Why |
|---|---|---|
| refuses DDMA after a driver reinstall this boot, but still sets up | refuses to set up at all | sb-step-test's preflight refuses every stage after a reinstall, so there is no point |
| `init` | the same | |
| `bridge-iowin 0 28 3 0x8000 0x8fff` | the same | |
| `bridge-iowin 3 0 0 0x8000 0x8fff` | the same | |
| `cfgwrite 0x5C 4 0xe3008340` (GF1 340h) | not written | GUS only. Init leaves it as it is |
| `cfgwrite 0x60 4 0xe4008240` (GUS 240h) | not written | GUS only |
| none | `cfgwrite 0x58 4 0xe4008220` | SB 220h-22Fh at 8220h: e4 = enabled, fast, 16 ports, the same size and speed code as the working GUS 240h window. The only new config write |
| none | cfg5C = e2008788 (OPL 388h) left out | unconfirmed, and not used by stages 2-7 |
| `in 0x8246 1`, stop on FF | no card read | The SB equivalent would be a read of 822E, which acknowledges an SB IRQ. sb-step-test 2 is the first card access anyway: timed, logged, and it stops cleanly on FF. A read here would be an extra, unlogged access |
| marker "<boot> gus" | marker "<boot> sb" | same file, `%TEMP%\isa8888-setup-boot.txt` |
| `it8888ctl_dev.exe aspm off` | the same | |
| `-DryRun` | `-DryRun` | prints the commands and runs nothing |

### The shared boot marker, in all three scripts
- **Format:** "<boot time> <what>", where what is `gus`, `sb` or
  `pgus-mode`. An older marker with no word counts as `gus`.
- **dev_gus_doom.ps1:** if this boot's marker is `sb` or `pgus-mode`, it
  refuses any real-card run, including `-SkipSetup`. It prints "No real-card
  GUS run this boot". `-Emulated` still works. It writes "<boot> gus".
- **dev_sb_setup.ps1:**
  - Marker `gus` or `pgus-mode` for this boot: it refuses.
  - Marker `sb`: it says the setup already ran and does nothing.
- **pgus_set_sb_mode_safe.ps1:** it refuses if any marker exists for this
  boot.
- **Not covered:** setup typed by hand (for example RUNTHIS.txt) leaves no
  marker, so the scripts cannot tell.

### Other code changes
- `start_isa8888.ps1 -Card sb` now throws "retired: use dev_sb_setup.ps1"
  before it does anything. `-Card gus` is unchanged.
- The sb-step-test preflight and help text now say `dev_sb_setup.ps1`.

### Copies of the files before these edits
All in `C:\Users\Neptune\AppData\Local\Temp\claude\s\789617826309\scratchpad\`:
- `dev_gus_doom-before-marker.ps1`
- `start_isa8888-before-guard.ps1`
- `SB_STEP_TEST_REVIEW-0731.md`

### Script dry runs
These used a test marker file (TEMP pointed at a scratch folder) and no
hardware.
- All four scripts parse with 0 errors.
- I did not run start_isa8888.ps1; I checked its guard by reading.

| Case | Result |
|---|---|
| mode switch -WhatIf, fresh boot | prints the commands in order, ends "boot mode SB saved" |
| mode switch, GUS setup ran this boot | refused before anything ran |
| mode switch, fake GUS-mode card | check OK, then the two writes |
| mode switch, card absent | "pgus-check did not end OK: NO CARD ANSWERING", bridges restored, nothing written |
| mode switch, slow access | "STOPPED on an error", nothing written |
| mode switch, SB IRQ 7 | "SB settings are port 220h IRQ 7 DMA 1 ... Not changed: decide first" |
| mode switch, firmware 4.2.0 | "firmware string 'picogus-gus v4.2.0', expected 'picogus-gus v4.1.1'" |
| -BackToGus, card already GUS | "nothing to do" |
| -BackToGus, card in SB mode | check OK, writes mode 1 and saves |
| dev_sb_setup -DryRun: fresh boot / GUS this boot / switch this boot / SB already / old marker | runs / refuses / refuses / "already ran" / runs |
| dev_gus_doom -DryRun: SB this boot / SB this boot with -Emulated / old-format marker / fresh boot | refuses / runs / skips setup / full setup |

## 4. Run sheet for the person (draft; for your review first)

Use an elevated PowerShell for every step. Close DOSBox-X first, and use one
command per line.
- **Folder P** = `C:\Users\Neptune\Documents\GitHub\PCIe-PCI-ISA\DFT_VMDA8\it8888vdma_win10_predosbox`
- **Folder B** = `C:\Users\Neptune\Documents\GitHub\PCIe-PCI-ISA\DFT_VMDA8\it8888vdma_dosbox_bridge`
- **`ctl`** = `.\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe`, run from P.

**Freeze rule for every step:** hold the power button, then power off at the
wall or PSU switch for 30 s. Boot, and send the newest log named in that step
(the last line names the step that hung). Do not repeat the step.

**Stop rule:** any line starting "STOP:", "FAIL", "SLOW" or "NOT RESPONDING",
or an end line other than the pass line. Send the log and go no further.

### Boot A: the card is in GUS mode now
Start from a fresh boot. Do not run dev_gus_doom first.

| # | Folder | Command | Pass line | On a stop |
|---|---|---|---|---|
| A1 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -WhatIf` | prints steps 1-7, ends "boot mode SB saved" (nothing is run) | send the output |
| A2 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1` | "check OK", then "end: boot mode SB saved, no freeze" | send `pgus-mode-*.log` and `pgus-check-*.log`. Nothing was written to the card if the stop came before step 4 |
| A3 | | Shut down Windows. Switch off at the wall or PSU switch, wait 30 s, then boot. | | |

### Boot B: the card should now be in SB mode
| # | Folder | Command | Pass line | On a stop |
|---|---|---|---|---|
| B1 | B | `.\dev_sb_setup.ps1 -DryRun` | prints init, 2x bridge-iowin, cfgwrite 0x58, aspm | send the output |
| B2 | B | `.\dev_sb_setup.ps1` | "end: SB setup done" | send `sb-setup-*.log`; reboot before anything else |
| B3 | P | `ctl sb-step-test 2` | "DSP read: AA", "DSP version 4.xx", "end: stage 2 done, no freeze" | "NO SB DSP ... card not in SB mode?" (exit 4): the switch did not take, so stop and send `sb-step-2-*.log` |
| B4 | P | `ctl sb-step-test 3` | "8-bit IRQ raised and acknowledged", "end: stage 3 done, no freeze" | "IRQ bit did not behave as expected" is a note, not a stop. Send the log either way |
| B5 | P | `ctl dma-alloc-low 65536` | buffer below 16 MB reported | send the output |
| B6 | P | `ctl sb-step-test 4` | a short 440 Hz beep; "finish: cfg04=02800007 retries=0"; "block end IRQ pending: the card finished the block"; "end: stage 4 done, no freeze" | send `sb-step-4-*.log` |
| B7 | P | `ctl sb-step-test 5` | as B6, plus "N reads of 822E" | as above. A freeze here and not in 4 means SB I/O during a live transfer |
| B8 | P | `ctl sb-step-test 6 count=8` | 8 beeps close together; 8 clean finishes; "end: stage 6 done, no freeze" | send `sb-step-6-*.log` |
| B9 | P | `ctl sb-step-test 7 seconds=10` | 10 s of tone with a short gap about every 1.5 s; "end: stage 7 done, no freeze" | send `sb-step-7-*.log` |
| B10 | P | `ctl sb-step-test 7 seconds=10 poll=1` | as B9 | as B9 |

If dma-alloc-low does not survive between it8888ctl runs, the B6 preflight
says "no DMA buffer below 16 MB". Guess: it does survive, since the driver
keeps the buffer. If not, the stage needs to allocate the buffer itself, and
I would change the code.

### Back to GUS mode (any later fresh boot, before dev_gus_doom)
| # | Folder | Command | Pass line | On a stop |
|---|---|---|---|---|
| G1 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -BackToGus` | "check OK", "end: boot mode GUS saved, no freeze" | send both logs |
| G2 | | Shut down, power off at the wall or PSU switch for 30 s, then boot. | | |
| G3 | B | `.\dev_gus_doom.ps1 -NoDoom` (or the usual GUS run) | the usual setup; GUS status port not FF | as usual |

`pgus_set_gus_mode_safe.ps1` still works as the plain old return path. It has
no checks and no marker.

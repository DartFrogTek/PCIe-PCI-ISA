# SB step test and PicoGUS SB mode: for the coordinator's review

Status 2026-12-12 07:55, third revision (-CheckOnly/-WriteOnly, init added, restore dropped):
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

The script is in `DFT_VMDA8\it8888vdma_win10_predosbox`. Third revision:
`init` added, `-CheckOnly` and `-WriteOnly` added, restore script dropped.

### What happened on 2026-12-11 (from the session transcript)
These are the person's own pasted outputs, all with
`.\dist\Debug_x64\it8888ctl.exe`.

| Time | Commands | Result |
|---|---|---|
| 08:36 | `info` | Fresh boot. Driver started, cfg40-54 at power-on values (cfg40=00000000), so init had not run yet |
| 08:36 | (my instruction for step A) | init, both bridge-iowin, cfgwrite 0x60 4 0xe20081d0, pgus-write8 0x03 0x05, pgus-write8 0xE1 0xFF |
| 08:37 | bridge-iowin 3 0 0 ..., cfgwrite 0x60 4 0xe20081d0, pgus-fwstring 32 | `picogus-gus v4.1.1`. The paste starts at the second bridge-iowin; the init and first bridge-iowin lines are off the top. Guess: run as instructed |
| 08:38 | pgus-write8 0x03 0x05, pgus-write8 0xE1 0xFF, **pgus-write8 0xE2 0xFF** (reboot, not instructed), 2 s, pgus-fwstring | Still `picogus-gus v4.1.1`: the live reboot did not switch the firmware. No freeze |
| 08:39 | pgus-read8 0x03 | `05`: the mode write and the save worked |
| (cold power cycle) | | |
| 08:44 | init, bridge-iowin x2, cfgwrite 0x60 4 0xe20081d0, pgus-fwstring 32 | `picogus-sb-dbopl3 v4.1.1`: SB mode after the cold boot |
| 08:52 | (new boot) info, init, bridge-iowin x2, cfg60 = e20081d0, pgus-fwstring | `picogus-sb-dbopl3 v4.1.1` again |
| 08:52 | **cfgwrite 0x58 4 0xe4008220, then cfgwrite 0x60 4 0xe2008388**, cfgread 0x58 | 58h read **FFFFFFFF** |
| 08:53 | (my next instruction) | step B writes, then `start_isa8888.ps1 -Card sb`, then DOSBox-X |
| (gap) | the four SB lock-ups | the person's later messages are mostly not pasted |
| 09:47 | `.\pgus_set_gus_mode_safe.ps1` | refused by the execution policy, nothing ran |
| 10:35 | (after a driver reinstall) init, bridge-iowin x2, GUS windows, gus-known-good-selftest | **PASSED**: the card was in GUS mode again |

**How the card got back to GUS mode is not recorded.**
- The card was back in GUS mode by 10:35, and there was no time for a cold
  boot between 10:33 and 10:35. So the switch happened before 10:33.
- The only attempt on record in that window is `pgus_set_gus_mode_safe.ps1`
  at 09:47, which was refused. My hint about `-ExecutionPolicy Bypass` came
  only at 10:33.
- Guess: the person ran it another way (or used pgusinit) without pasting it,
  and the lock-up reboots supplied the power cycle.
- So that script stays unproven, as you said. What is proven is the manual
  sequence from 08:37-08:44: init, bridge-iowin x2, cfg60, then the reads,
  the mode write and the save.

**What this means for the freeze (flagged):**
- At 08:52 the person wrote **cfg60 = E2008388**: OPL at real port 8388h.
- `init` places the IT8888's own DDMA registers at 8380h-83FFh. That window
  therefore claimed four of the bridge's own register ports.
- Right after that, the config reads returned FFFFFFFF. The next instructed
  step was `start_isa8888.ps1 -Card sb`, which matches the person's memory of
  where it froze.
- This overlap was found later that day: the OPL window was moved to 8788h,
  and the bridge now refuses 8380-83FF.
- Guess: the overlap, not cfg58 = E4008220, is the likelier cause.
- cfg58 was written and then read back as FFFFFFFF only after the cfg60
  write, so this record cannot clear or blame cfg58 by itself.
- None of the new scripts write 8388 anywhere. dev_sb_setup writes cfg58 only.

### Bridge-side operations in the script, and where each comes from
| Step | Operation | Device | Provenance |
|---|---|---|---|
| 1 | `it8888ctl init` | IT8888 config 40h-54h, as the driver's init sets them | 08:44 and 08:52 (12-11), and every dev_gus_doom boot |
| 1 | `bridge-iowin 0 28 3 0x8000 0x8fff` | root port 0:28.3: I/O decode on, I/O window 8000-8FFF | the same |
| 1 | `bridge-iowin 3 0 0 0x8000 0x8fff` | IT8893 bridge 3:0.0: I/O window 8000-8FFF | the same |
| 2 | `cfgwrite 0x60 4 0xe20081d0` | IT8888 I/O space 2: 1D0h-1D3h at real 81D0h | 08:37, 08:44, 08:52 (12-11) |
| 3 | `it8888ctl_dev pgus-check` | port I/O to 81D0 (writes CCh and the select), 81D1 and 81D2 (reads) | new tool. Same accesses as pgus-protocol, pgus-fwstring and pgus-read8, recorded 08:37-08:52; adds timing |
| 4 | `pgus-write8 0x03 0x05` | 81D0 = CC, 81D0 = 03, 81D2 = 05 | 08:38 (12-11), read back as 05 at 08:39 |
| 5 | `pgus-write8 0xE1 0xFF` | 81D0 = CC, 81D0 = E1, 81D2 = FF | 08:38 (12-11) |

- **init runs first, as in every recorded success.** Port I/O to 81D0-81D2
  without init has never been recorded working. Even the 08:37 paste was
  meant to follow init (it is cut off at the top).
- **init still runs once per boot.** The marker makes the script refuse if
  any setup ran this boot. `-WriteOnly`, or a plain run after `-CheckOnly`,
  skips steps 1-2.
- **CMD_REBOOT is left out.** It was sent at 08:38 on 12-11 and did nothing
  visible. The firmware switch happened at the cold boot.

### `restore_8888_8893_min.ps1`: dropped
Line by line, it makes these config writes:

| Device | Register | Value | Meaning |
|---|---|---|---|
| root port 0:28.3 | 04h command (16-bit) | 0404 | I/O decode off (the value bridge-iowin found before it switched it on: "command old=0x0404") |
| | 1Ch I/O base | F0 | |
| | 1Dh I/O limit | 00 | base > limit: no I/O window (bridge-iowin found F0/00 before) |
| | 30h I/O base upper | 0000 | |
| | 32h I/O limit upper | 0000 | |
| IT8893 3:0.0 | 04h command | 0407 | |
| | 1Ch I/O base | F1 | |
| | 1Dh I/O limit | 01 | no I/O window. Before bridge-iowin these read 00/00, so this is not the exact old value |
| | 30h / 32h upper | 0000 / 0000 | |

- **No recorded run:** there is no output from it anywhere in the transcript
  or the repo. It is only called from `pgus_set_gus_mode_safe.ps1`, which
  was refused at 09:47.
- **Why drop it:** the boot ends in a power-off, and a cold boot resets all
  of these registers anyway (the 08:36 and 08:52 `info` outputs show
  power-on values).
- It would add 10 config writes, unrecorded, and not quite the original
  values. So I dropped it.

### cfg60 in that boot and the next
- **This boot:** after the script, the only things that run are another
  pgus-check and the writes. Both use 81D0. dev_gus_doom refuses to touch
  the real card on a "pgus-mode" boot, and dev_sb_setup refuses to run.
  Nothing else in the flow needs the GUS 240h window.
- **The next boot:** the cold boot resets cfg60. dev_sb_setup never writes or
  reads cfg60; init leaves it alone.
- **sb-step-test:** the preflight reads cfg5C and cfg60 only to print them;
  only cfg58 = E4008220 is required.
- So nothing depends on cfg60's GUS value.

### `-CheckOnly` and `-WriteOnly`
- **`-CheckOnly`:**
  1. On a fresh boot, marks the boot "pgus-mode".
  2. Runs steps 1-2.
  3. Runs pgus-check and prints protocol, firmware string, boot mode and SB
     settings.
  4. Applies the same stop rules. Writes nothing to the card.
  5. Ends with "end: check done, nothing written to the card, no freeze".
- **`-WriteOnly`:**
  - Only on a boot that `-CheckOnly` already set up; otherwise it stops.
  - Skips steps 1-2.
  - Runs pgus-check again, with the same stop rules, then the two writes, then
    2 s of quiet.
- **A plain run:** on a fresh boot it does everything. After `-CheckOnly` in
  the same boot it acts like `-WriteOnly`.
- **Stop rules (no write unless all hold):**
  - protocol 4
  - firmware string exactly `picogus-gus v4.1.1`
  - boot mode 1
  - SB 220h / IRQ 5 / DMA 1
  - Port, IRQ and DMA are never written.
- **Other stops:**
  - Already in SB mode (`picogus-sb-dbopl3 v4.1.1` in mode 5): "nothing to
    do".
  - SB mode already saved but not yet power-cycled (GUS firmware, mode 5):
    "power off now".
- **`-BackToGus`:** the same, expecting `picogus-sb-dbopl3 v4.1.1` in mode 5,
  and it writes mode 1.

### Writes to the card through the bridge (flagged)
- **IT8888 and bridge config, once per boot:** init (cfg40-54), the two
  bridge-iowin calls, cfg60 = E20081D0.
- **The check (each pgus-check run):** 9 knocks and 9 selects to 81D0; the
  rest are reads.
- **The real writes:** 81D0 = CC, 03, then 81D2 = 05. Then 81D0 = CC, E1,
  then 81D2 = FF.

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
  Recorded on this card on 12-11: `picogus-gus v4.1.1` in GUS mode and
  `picogus-sb-dbopl3 v4.1.1` in SB mode (the DBOPL3 SB build of the bundle).
  The script expects exactly these two.
- **SB settings:** the SB settings are readable from the GUS firmware: the
  read handlers have no `#ifdef` around them. The defaults are port 220h,
  IRQ 5, DMA 1.
- **pgusinit `/mode`:** it does knock, 03h, value, delay, then optionally
  save, then **CMD_REBOOT**, a live card reboot. That is one more reason not
  to use it through the bridge.

### Boot identity and Windows Fast Startup (fourth revision, 08:05)
- **What happened:** the person shut down at 07:59 and powered on, and the
  mode switch refused with "already set up for 'gus'". The event log
  explains it:
  - 07:59:24, event 1074: power-off from the Start menu.
  - 07:59:32, Kernel-Power 42: entering sleep.
  - 07:59:52, Kernel-Boot 27: boot type **0x1**, a Fast Startup boot.
  - HiberbootEnabled = 1.
  - LastBootUpTime is still 04:50:25 (the last full boot, a restart, boot
    type 0x0). The marker from the 04:51 GUS setup carried that time, so
    the scripts saw the same boot.
- **The driver state survived that resume:**
  - The IT8888 device's LastArrivalDate is still 04:50:26.
  - The driver has no D0Entry callback. Its EvtPrepareHardware (cached IDs,
    `RefreshDdmaBases`, command bits) runs only at device start, which a
    resume does not repeat.
  - `init` is an it8888ctl IOCTL, not done by the driver itself.
  - So after a Fast Startup resume the chip has been powered off (its
    cfg40-60 back to power-on values), while the driver still holds its
    DdmaBase table, DMA buffer and Started flag from the earlier boot.
  - Guess: init in that state might work, but it has never been tried.
- **Fix:**
  - All three scripts now take the boot identity from the newest Kernel-Boot
    event 27, which is written at every power-on including Fast Startup.
  - They refuse card setup when its BootType is not 0. dev_gus_doom
    `-Emulated` still works.
  - The it8888ctl preflights (`ddst_reinstalled`, used by sb-step-test,
    ddma-step-test and others) now use the later of the tick-count boot time
    and that event, and they fail after a Fast Startup resume.
- **Possible hardware-side check (not run):** read cfg40 after setup. Power
  loss resets it to 00000000, and init sets 83918381. The sb-step-test
  preflight already does this check.
- **For the person:**
  - Shut down with `shutdown /s /t 0`. It is a full shutdown; the Start menu
    and `/hybrid` are not. Restart also does a full boot, but may not cut the
    card's power.
  - Optional, a system setting the person decides on: turn Fast Startup off,
    in Control Panel > Power Options > "Choose what the power buttons do" >
    "Turn on fast startup", or with `powercfg /h off`. Note that powercfg /h
    off also turns hibernation off.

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
- `SB_STEP_TEST_REVIEW-0731.md` and `SB_STEP_TEST_REVIEW-0745.md`

### Script dry runs
These used a test marker file (TEMP pointed at a scratch folder) and no
hardware.
- All four scripts parse with 0 errors.
- I did not run start_isa8888.ps1; I checked its guard by reading.

| Case | Result |
|---|---|
| switch -WhatIf / -CheckOnly -WhatIf, fresh boot | init, 2x bridge-iowin, cfg60, pgus-check (and, without -CheckOnly, the two writes) |
| -CheckOnly, fake GUS card | "check OK", "end: check done, nothing written" |
| -WriteOnly after -CheckOnly in the same boot | "step 1-2: skipped", check OK, the two writes |
| plain run after -CheckOnly in the same boot | the same as -WriteOnly |
| -WriteOnly with no -CheckOnly this boot | refused |
| any switch run, GUS setup ran this boot | refused |
| -WriteOnly again after the save (GUS firmware, mode 5) | "boot mode 5 is already saved ... power off" |
| card absent / slow access / SB IRQ 7 / firmware 4.2.0 | stops with the reason, nothing written |
| card already SB (picogus-sb-dbopl3, mode 5) | "nothing to do" |
| -BackToGus with the SB card | check OK, writes mode 1 and saves |
| -CheckOnly and -WriteOnly together | refused |
| dev_sb_setup -DryRun: fresh boot / GUS this boot / switch this boot / SB already / old marker | runs / refuses / refuses / "already ran" / runs |
| dev_gus_doom -DryRun: SB this boot / SB this boot with -Emulated / old-format marker / fresh boot | refuses / runs / skips setup / full setup |

## 4. Run sheet for the person (draft; for your review first)

Use an elevated PowerShell for every step. Close DOSBox-X first, and use one
command per line.
- **Folder P** = `C:\Users\Neptune\Documents\GitHub\PCIe-PCI-ISA\DFT_VMDA8\it8888vdma_win10_predosbox`
- **Folder B** = `C:\Users\Neptune\Documents\GitHub\PCIe-PCI-ISA\DFT_VMDA8\it8888vdma_dosbox_bridge`
- **`ctl`** = `.\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe`, run from P.

**Shutting down (every "shut down" below):** this PC has Windows Fast
Startup on (HiberbootEnabled = 1). Start > Shut down only hibernates Windows,
so the next power-on is a Fast Startup resume. The scripts and step tests
refuse to run after one (2026-12-12 07:59). Always shut down with
`shutdown /s /t 0`, a full shutdown. Then switch off at the wall or PSU
switch for 30 s, and boot.

**Freeze rule for every step:** hold the power button, then power off at the
wall or PSU switch for 30 s. Boot, and send the newest log named in that step
(the last line names the step that hung). Do not repeat the step.

**Stop rule:** any line starting "STOP:", "FAIL", "SLOW" or "NOT RESPONDING",
or an end line other than the pass line. Send the log and go no further.

### Boot A: the card is in GUS mode now
Start from a fresh FULL boot (after `shutdown /s /t 0`): no dev_gus_doom, no it8888ctl, nothing else first.

| # | Folder | Command | Pass line | On a stop |
|---|---|---|---|---|
| A1 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -CheckOnly -WhatIf` | lists init, 2x bridge-iowin, cfgwrite 0x60, pgus-check, then "end: check done" (nothing is run) | send the output |
| A2 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -CheckOnly` | "card: protocol 4, firmware 'picogus-gus v4.1.1', boot mode 1, SB port 220h ... IRQ 5 DMA 1", "check OK", "end: check done, nothing written to the card, no freeze" | send `pgus-mode-*.log` and `pgus-check-*.log`; nothing was written to the card. Then shut down (no write this boot) |
| A3 | | **Paste the A2 output and wait for the go-ahead.** Leave the PC on, in the same boot, with no other card commands. | | |
| A4 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -WriteOnly` | "step 1-2: skipped", "check OK", the two pgus-write8 lines, "end: boot mode SB saved, no freeze" | send both logs. A stop before step 4 means nothing was written |
| A5 | | `shutdown /s /t 0`, switch off at the wall or PSU switch, wait 30 s, then boot. | | |

If the PC was rebooted between A2 and A4, A4 refuses ("needs the -CheckOnly
run of this same boot first"). In that case start again at A2 on the fresh
boot.

### Boot B: the card should now be in SB mode
| # | Folder | Command | Pass line | On a stop |
|---|---|---|---|---|
| B1 | B | `.\dev_sb_setup.ps1 -DryRun` | prints init, 2x bridge-iowin, cfgwrite 0x58, aspm | send the output |
| B2 | B | `.\dev_sb_setup.ps1` | "end: SB setup done" | send `sb-setup-*.log`; reboot before anything else |
| B3 | P | `ctl sb-step-test 2` | "DSP read: AA", "DSP version 2.01 (SB 2.0)" (the card is set to SB type 3 = SB 2.0, read 12-12 08:11), "end: stage 2 done, no freeze" | "NO SB DSP ... card not in SB mode?" (exit 4): the switch did not take, so stop and send `sb-step-2-*.log` |
| B4 | P | `ctl sb-step-test 3` | "8-bit IRQ raised and acknowledged" (mixer 82h reads 70h/71h: v4.1.1 answers 82h for every SB type, upper bits 70h), "end: stage 3 done, no freeze" | "IRQ bit did not behave as expected" is a note, not a stop. Send the log either way |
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
| G1 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -BackToGus -CheckOnly` | "firmware 'picogus-sb-dbopl3 v4.1.1', boot mode 5", "check OK", "end: check done" | send both logs |
| G2 | | paste the output and wait for the go-ahead (same boot) | | |
| G3 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -BackToGus -WriteOnly` | "end: boot mode GUS saved, no freeze" | send both logs |
| G4 | | `shutdown /s /t 0`, power off at the wall or PSU switch for 30 s, then boot. | | |
| G5 | B | `.\dev_gus_doom.ps1 -NoDoom` (or the usual GUS run) | the usual setup; GUS status port not FF | as usual |

`pgus_set_gus_mode_safe.ps1` is unproven (section 2) and is not part of
this sheet.

## 5. Boot A results (2026-12-12 08:11, full boot after `shutdown /s /t 0`)

`-CheckOnly` passed, and nothing was written to the card:
- init, both bridge-iowin (status 3320, the same as on 12-11), cfg60. Each
  took 10-64 ms as a whole program run.
- pgus-check: protocol 04, firmware `picogus-gus v4.1.1`, boot mode 1, SB
  port 220h, type 3, IRQ 5, DMA 1. "end: pgus-check OK".
- 40 accesses, about 4.5-10 ms apart. That spacing includes writing and
  flushing the log line before each one, and the 20 ms stop rule never
  triggered.
- SB type 3 is SB 2.0, DSP 2.01 (pgusinit v4.1.1 `dspver[]`). The v4.1.1
  sbdsp.cpp answers mixer 82h for every type, as `0x70 | pending bits`, so
  the stage 3-6 IRQ and block-end checks still work. Source: sw/sbdsp/sbdsp.cpp
  at v4.1.1, SHA-256 f460d349...daa21c.
- The person has since turned Fast Startup off.
- Next, if approved: `-WriteOnly` in the same boot, then
  `shutdown /s /t 0` and 30 s off at the wall.

## 6. Boot B results and the two stage 3 freezes (2026-12-12)

### What happened
- `-WriteOnly` at 08:15:26 saved boot mode 5. After a full shutdown, boot
  08:16:34 came up in SB mode.
- **Boot 08:16:34:**
  - dev_sb_setup 08:17:27
  - stage 2 08:18:14 passed (AA, DSP 2.01, SB 2.0)
  - stage 3 08:18:23 froze
- **Boot 08:19:04:**
  - stage 2 at 08:20:25 refused (cfg40 = 0: the reset cleared the chip)
  - dev_sb_setup 08:20:45
  - stage 2 08:20:49 passed
  - stage 3 08:22:04 froze
- Both freezes: Kernel-Power 41 with BugcheckCode 0, no WHEA event, no dump.
  That is a hard stall, not a bugcheck.
- Both stage 3 logs end at the same line, "driver features 00000003". The
  next operation is the preflight's first config read (`cfg_settle`: a
  CFG_READ of 00h, which the driver itself does as a settle read plus a
  read). That is followed by GET_INFO and 58h/5Ch/60h. All of these are
  config reads through GetBusData. No port access and no DDMA window are
  involved.
- The boot-time "discrepancy" was two reboots, with setup run once in each.

### The probe (boot 08:22:45, dev_sb_setup 08:34:37)
`sb-step-test 2 probe=each cfgafter=10`, log
`sb-step-2-20261212-083450.log`:

    61.350 ms  card: read 822E (DSP read status)
    65.769 ms  card:   822E = 7F in 0.016 ms
    75.298 ms    cfg (i): raw (one cycle) config read 00h
   125.223 ms    cfg (i): SLOW 45.500 ms (= FFFFFFFF): stopping, no more card or config access

- One read of 822E in SB mode made the next raw config read of the IT8888
  take 45.5 ms and return all ones. No event was logged.
- 45 ms is the same signature as the dead DDMA window (42-52 ms, stages 10-12
  in DDMA_LOCK_INVESTIGATION.md): a request that never completes until the
  root port's completion timeout, or the IT8893's 50 ms limit, gives up.
- Reading: the freezes were the stage 3 preflight piling up such timeouts.
  That preflight makes 2 + 14 + 6 config cycles. The DDMA work showed that
  about 8 timeouts in a row jam the path.

### GUS mode for comparison (same raw read, same IOCTL)
`tools/it8888ctl/ddma-precheck-first-read-20261212-025645.log`, driver probe
(`fr_own`: the same raw CFG_READ of 00h as cfg (i)):

    649.881 ms  driver probe, stimulus 1 (read 8246), rep 1
    655.519 ms    -> NO ANSWER (FFFFFFFF)

- From line to line, that is 5.0-5.6 ms for all 5 reps. A log line alone
  takes about 4.3-5.4 ms here. So the GUS read and the lost config read
  together took about 1 ms or less.
- In SB mode the one config read took 45.5 ms. The two cases differ in kind.

### 12-11 record (no timings)
- In SB firmware, cfg60 = E20081D0, then `pgus-fwstring 32`: about 25
  control-port reads. The next process wrote cfgwrite 58 and cfgwrite 60
  (e2008388), then ran `cfgread 0x58` = FFFFFFFF.
- That driver had no settle read. In GUS mode only the first config cycle
  after I/O is lost, but here the third returned all ones.
- This fits the same SB-mode timeouts. The confounder is the e2008388 write,
  which overlaps the DDMA block 8380-838F, if it landed at all.

### New tool: `port-cfg-probe <port> [write=<val>]`
- One card access, then raw config reads 00h, 00h and 04h, each timed. It
  stops at the first that takes 20 ms or more.
- The preflight is read-only and names the window that maps the port, or
  "subtractive". It works in either card mode.
- The port must be in 8000-8FFF and outside 8380-83FF.
- Dry-run on the fake driver: all paths behave as intended (fast, slow stop,
  subtractive, GUS-like windows, write, bad arguments).

### E3 result (boot 15:57:07, `dev_sb_setup.ps1 -GusLikeWindows`): PASS
- Setup: cfg5C = E3008340 and cfg60 = E4008220. cfg58 was left at E4000220,
  as the preflight showed.
- `port-cfg-probe 0x822E`, log `port-cfg-probe-822E-20261212-155806.log`:
  - read 822E = 7F in 0.029 ms
  - (i) FFFFFFFF in 0.019 ms (the lost first cycle, fast)
  - (ii) 88881283 in 0.020 ms
  - (iii) 02800007 in 0.019 ms
  - "end: port-cfg-probe done: all three config reads fast, no freeze"
- Same card, same SB firmware and same port as the 08:34 run, which took
  45.5 ms. Only the window layout differs. So the layout causes the timeout,
  not the firmware or the card.
- The standard SB layout has 8220 in cfg58, and 5C = E3000330 and
  60 = E2000388 stay enabled. Which part matters (the cfg58 slot, or the
  enabled 330/388 defaults) is not yet separated.

### The two layouts side by side (both runs used the same card, firmware and port)

    08:34 standard layout:  cfg58=E4008220 cfg5C=E3000330 cfg60=E2000388
      65.769 ms  card:   822E = 7F in 0.016 ms
     125.223 ms    cfg (i): SLOW 45.500 ms (= FFFFFFFF): stopping, no more card or config access
    15:58 GUS-like layout:  cfg58=E4000220 cfg5C=E3008340 cfg60=E4008220
      61.100 ms  card:   822E = 7F in 0.029 ms
      75.289 ms    cfg (i): = FFFFFFFF in 0.019 ms (the known lost first config cycle after I/O; not a failure)
      84.611 ms    cfg (ii): = 88881283 in 0.020 ms
      98.666 ms  end: port-cfg-probe done: all three config reads fast, no freeze

**Change:** `dev_sb_setup.ps1` now uses the GUS-like layout by default.
- `-GusLikeWindows` is still accepted; it is the same as the default.
- The old layout is available only as `-Cfg58Layout`, which prints a warning
  that it causes the timeouts.
- sb-step-test's preflight accepts 8220 mapped by cfg58, cfg5C or cfg60.

### Which element was responsible (a guess, not proven)
- The failing layout differed in two ways:
  - (a) cfg5C = E3000330 and cfg60 = E2000388 stayed enabled;
  - (b) 8220 sat in cfg58, not cfg60.
- cfg58 being enabled is not enough by itself: in the working layout it still
  holds E4000220 (enabled, base 0220).
- The datasheet defines all six I/O-space registers identically and states no
  priority or overlap rule. So (b), the slot by itself, is the less likely
  cause by the datasheet.
- Against (a): with alias = 0, bases 0330 and 0388 cannot match 8xxx host
  addresses. The root port and IT8893 forward only 8000-8FFF to bus 3, so
  those two windows should never claim a cycle.
- So neither is explained by the datasheet. The best remaining guess is chip
  behaviour the datasheet does not describe. For example, the decoder might
  compare fewer address bits than documented when several fast windows are
  enabled, making 0330/0388 match 8330/8388; 8388 is inside the DDMA block.
- The working layout also has two enabled windows with the same low 10 bits
  (0220 in cfg58, 8220 in cfg60), and that was harmless. So "10-bit overlap
  between windows" alone is not the mechanism.
- **Separating experiment (one boot, later, not urgent):**
  - Setup: init, both bridge-iowin, cfgwrite 0x5C 4 0xe3008340,
    cfgwrite 0x60 4 0xe4008240 (both defaults overwritten with the GUS
    values), then cfgwrite 0x58 4 0xe4008220 (8220 in cfg58 again).
  - Then `port-cfg-probe 0x822E`.
  - Fast: (a), the enabled 330/388 defaults, was the cause.
  - 45 ms: (b), the cfg58 slot or its value, was the cause.
  - An interaction between the two would show as fast here; the opposite
    split (defaults on, 8220 in cfg60) would then confirm it.

### OPL (388h) and MPU (330h) windows (prepared, unproven)
- **Constraints:**
  - The card decodes 10 bits, so any 8xxx host address whose low 10 bits are
    388h reaches card port 388h.
  - Not 8388h: that is inside the IT8888 DDMA block 8380-83FF.
  - The alias bit must stay 0. With alias = 1 the chip ignores A15:10, so a
    0388 window would also claim 8388 (the DDMA block) and 8788 (fine), and
    the layout would no longer say exactly which host address goes where.
  - The bridge already sends guest 388-38B to real 8788-878B (README: sb
    `388-38b:8788`).
- **`dev_sb_setup.ps1 -Opl`** adds `cfgwrite 0x64 4 0xe2008788`: enabled,
  fast, alias off, 4 bytes at 8788. Why register 64h:
  - It is disabled (0) at power-on (before_ddma_init_cfg.txt).
  - It has never been written.
  - 58h, 5Ch and 60h stay byte-for-byte as in the proven layout. Reusing 58h
    would put the OPL window in the slot that is still a suspect in (b).
  - No overlap with 8220-822F, 8340-8347 or 8380-83FF.
- **The probe for that boot:** `port-cfg-probe 0x8788`. It is one OPL status
  read; the firmware answers it with `OPL_Pico_PortRead`, a register read.
  port-cfg-probe now reads and prints 58h-6Ch and names the window that maps
  the port.
- **MPU later (not built):** 330/331 at 8730 (8730h & 3FFh = 330h), 2 bytes:
  E1008730 in 68h. It needs its own probe boot.

### Step tests on the GUS-like layout (boot 15:57:07): all passed
- Stages 2, 3, 4, 5, 6 (count=8), 7 (seconds=10) and 7 poll=1, logs
  `sb-step-{2..7}-20261212-1558..1600*.log`.
- Every finish showed cfg04=02800007 and retries=0. The block-end IRQ was
  pending each time (mixer 82h = 71), every run ended "no freeze", and the
  person heard every beep.
- **Not yet proven:** poll=1 made only 89-94 reads of 822E per 1475 ms, about
  16 ms apart. That is the Windows timer granularity, so dense polling during
  a live transfer is untested.
- In stage 7, a segment's FINISH and the next ARM are about 14 ms apart;
  mostly that is log flushing.

## 7. The dropout at every stage 7 segment (2026-12-12, evening)

The person heard the stage 7 beeps stop and start at every segment
(`sb-step-7-20261212-160147.log`, all finishes clean).

**Cause (from the firmware source and the log).**
- PicoGUS v4.1.1 `sbdsp.cpp`: decoded samples pass through a ring of
  `SB_RING_SIZE` = 8 samples. When DREQ is not answered, the output holds the
  last sample, and the block counter stops, because it counts the DMA bytes
  that arrive. So the card tolerates about 8 sample periods: 0.72 ms at
  11 kHz, 0.36 ms at 22 kHz.
- Stage 7 logged 10-14 ms from FINISH (mask) to START (unmask). That gap is
  four log lines, each flushed write-through, at about 4.5 ms each. The
  result is a 10-14 ms silence at every segment.
- The tone also restarted at buffer offset 0. 16384 bytes is not a whole
  number of tone periods (25.25 samples each), so each restart also jumped
  the phase.
- The 1475 ms wait is by design: 8 blocks of 2048 bytes at 11111 Hz. The
  2048-byte slack is armed but never played.
- The bridge logs nothing between FINISH and ARM, so its gap is the IOCTL
  time only. That time is not measured yet; `mode=fastrearm` measures it.

**What the chip supports.**
- IT8888G v0.9, section 6.4:
  - a write to DDMA +0Bh is "Write to 8237 Mode register";
  - writes to +0h/+4h set the base address and base count;
  - reads of +0h/+4h return the current address and count.
- The datasheet refers to 8237 data books for what the registers mean. It
  does not mention auto-init.
- My guess: the core is a real 8237. If so, mode bit 4 reloads the base
  address and count at TC, and the channel stays live. This is unproven until
  `stage 7 mode=autoinit` runs.
- The driver's `BuildMode()` always writes 49h for ch1 (single, read, no
  auto-init).

**Option A: auto-init ring (recommended).**
- Arm once with mode 59h. The channel reloads by itself and is never
  re-armed, so there is no gap.
- In the step test, the ring is refilled ahead of the card. In the bridge,
  the ring mirrors the game's own auto-init buffer and is synced with guest
  RAM every tick.
- The card position comes from the sample clock, so no DDMA-window reads are
  needed.
- Two routes:
  - Installed driver: DDMA_ARM (channel masked), a throw-away config read,
    one port write of 59h to 839Bh, then DDMA_START.
  - Driver change (prepared and compiled, not installed): flag
    `IT8888_DDMA_FLAG_AUTOINIT` (4000h), feature bit 08h.

**Option B: fast re-arm.**
- `mode=fastrearm` measures it.
- Even with microsecond IOCTLs, a Windows thread would have to hit a window
  of 0.36-0.72 ms at every segment.
- It also skips or repeats bytes by the clock error.
- It can shrink the gap but not remove it.

**Built (dry-run on the fake driver only):**
- `sb-step-test 7 mode=autoinit [refill=1|0] [via=auto|port|driver] [irqtime=1]`
  - A ring of 8 blocks, armed once and never re-armed.
  - refill=1 (default): the pitch alternates 440/660 Hz every second,
    rewritten half a ring ahead of the card from the sample clock, with
    continuous phase.
  - refill=0: a steady tone of whole periods.
  - irqtime=1: polls mixer 82h every 1 ms and times the card's own block
    IRQs. This gives the card clock against the host clock in ppm. A missing
    period would mean the card waited on DREQ.
  - (Superseded, see section 8.) The run ended with FINISH first, then a DSP
    reset; that ending stranded the card's DREQ and the next command froze.
- `sb-step-test 7 mode=fastrearm`
  - Segments hold whole tone periods.
  - The config read, FINISH, ARM and START run back to back with no log line
    between them; the masked time is logged afterwards.
- `pollus=N` (stages 5 and 7)
  - Reads 2xEh every N us by spin-wait.
  - poll=1 is really 16 ms (Sleep granularity); pollus=1000 is really 1 ms.
- Stage 7 without `mode=` is unchanged.
- Bridge: `sb ring = true` (default false); see README.

## 8. The freeze after the first auto-init run (2026-12-12, 16:27-16:28)

**Runs (boot 15:57:07):**
- `sb-step-test 7 mode=autoinit refill=0 seconds=10` (log 16:27:36): PASSED.
  10 s of tone with no gap: the IT8888 does 8237 auto-init with the mode
  register written as 59h through the DDMA window (839Bh). Ending: FINISH
  (cfg04 = 02800007, retries 0), DSP reset (AAh came), D3h. Every access
  in that ending took the usual ~4.5 ms (log write included), none slow.
- `sb-step-test 7 mode=autoinit irqtime=1 seconds=30` (log 16:28:12): the PC
  froze 26 s later at the first config read of the new process's
  preflight (last line: the second "driver features" line, 48.9 ms), before
  any card access.

**What differs from every earlier run today:** run 16:27:36 is the only one
that finished the channel while the card was still streaming. Stages 4-6
finish after the single-cycle block is over; old stage 7 sends DAh and waits
a block before its last finish; its middle segments finish under the card
but re-arm about 5 ms later.

**Source (PicoGUS v4.1.1, SHA-256 in dl/picogus-v4.1.1-more/SOURCES.txt):**
- SB DMA uses `dma_write_multi` (isa/isa_dma.pio): one byte per request;
  `set pins, 1` raises DREQ and it stays high until IOW+DACK; `out x, 32`
  waits for the next request. No IOCHRDY side-set in that program.
- `sbdsp_dma_isr` (sbdsp.cpp ~442-520) chains the next request after each
  byte while `dma_enabled`; at a block end with autoinit 0 it clears
  `dma_enabled` and returns: DREQ low. `sbdsp_generate_sample` also restarts
  the chain while `dma_enabled` and no request is pending.
- `sbdsp_dma_disable()` (~307) only clears `dma_enabled` and `dma_pending`;
  nothing cancels the PIO request (`DMA_Cancel_Write` exists in isa_dma.h but
  the SB code never calls it). It is called by D0h (~686) and by DSP reset
  value 1 (~1147). So after D0h or a reset the request already held stays,
  DREQ high, until one more DACK.
- In run 16:27:36 the FINISH masked the channel while the card held a
  request, so that DACK never came: DREQ1 stayed high for the 26 s until the
  freeze. The DSP reset (AAh) and D3h did not change that.
- IOCHRDY: the `iow` program holds IOCHRDY low only until the write handler
  returns. The D3h write handler only stores the byte (`sbdsp_write`, ~1397);
  the reset-1 handler spins on `dsp_busy` (TODO timeout, ~1143), which
  `sbdsp_process` sets only while it runs and never blocks in (its
  `DMA_Multi_Start_Write` uses `pio_sm_put_blocking`, which would block only
  with 4 requests queued). The reset answered AAh and D3h returned in the
  usual time; PCI I/O writes are not posted, so the IOCTL returning means the
  ISA cycle ended.

**Verdict:**
- The coordinator's hypothesis (an ISA write left held by IOCHRDY) is not
  supported: no handler in that ending can hold IOCHRDY, and every access
  completed in normal time.
- Supported by the source: the stop left DREQ1 asserted under a masked
  channel, the one state no earlier run left behind.
- Cannot decide (guess): how the IT8888 gets from that state to retrying
  config cycles 26 s later. Two candidates: (a) with DDMA-concurrent on
  (cfg54 bit 31) the chip retries all PCI cycles while DDMA owns the ISA
  bus (datasheet 5.10), and a pending DREQ under the mask may eventually win
  the ISA arbiter; (b) the installed driver's FINISH writes 04h to the
  single-mask register, which by the datasheet's bit-0 rule unmasks before
  the master clear, so with DREQ high a DDMA cycle may have started and been
  cut by the master clear. (b) also happened in the middle segments, but
  each of those was re-armed 5 ms later. PC/PCI DMA is off (cfg48 byte 00h).

**Stop rule (sb-step-test and the bridge, rule 5):** stop the card while
the channel is live, give the live channel time to serve its last request,
only then FINISH; never FINISH under a playing card unless a re-arm follows
at once.
- sb-step-test mode=autoinit ends: DAh, then mixer 82h bit 0 polled about
  every 1 ms for the card's block-end IRQ (at most one block + 50 ms; a
  pending IRQ is acknowledged first), then FINISH, then read 2xEh. If no IRQ
  comes: DSP reset while live, 2 ms, FINISH. No DSP reset after the FINISH.
- Every stop path (`sbst_emergency`): DSP reset while live, 2 ms, FINISH.
  If the channel may already be finished under a playing card: arm 4096
  bytes of silence first. After a SLOW access: FINISH only, then reboot.
- Every stage ends with a health check: three raw config reads of 00h,
  20 ms or FFFFFFFF stops with "health: BAD ... reboot first". It cannot
  catch a hang that develops later (run 16:27:36 would have passed it: its
  own post-finish accesses were fast).
- Bridge: see README (rule 5). Unit tests model the card's DREQ (kept after
  D0h/reset until one byte is served) and fail any run that leaves it
  pending over 20 ms under no live channel; the previous bridge fails 28
  checks there, this one passes all.
- Fake-driver harness models the same; the previous it8888ctl strands DREQ
  in mode=autoinit, this one does not in any mode or stop path except after a
  SLOW access (by design: no more card access, reboot).

## 9. The freeze inside the first DDMA_ARM of boot 16:29 (2026-12-12, 16:59:47)

**Restarts (System event log):** 15:56:08 a clean power-off (User32 1074,
Kernel-General 13), OS start 15:57:07. 16:29:08 and 17:00:57: OS start after
an unclean stop (Kernel-Power 41, BugcheckCode 0, PowerButtonTimestamp 0, no
long press). Event 41 cannot tell a reset button from a power loss. 16:29:08
is 56 s after the 16:28:12 freeze, POST included. Between 16:29 and 16:58
nothing touched the card: no file in the repo was written (only my builds),
and the next card access is dev_sb_setup at 16:58:59 (init, two
bridge-iowin, cfg5C/cfg60, ASPM off: no card port or DDMA access).

**Where it hung:** the log's last line is not 48h. The 48h, FFh and 07h
writes passed; the last line is 165.797 ms "ring DDMA_ARM ch1 count 16384
(mode 49h)". So it hung inside the DDMA_ARM IOCTL: one settle config read,
then 9 DDMA-window writes (839D master clear, 8390-8395, 8398, 839B), the
first DDMA-window access of that boot (the preflight makes none).

**Same binary path as the pass:** every line up to that ARM is the same step
with the same values as run 16:27:36, which passed (first lines diffed). The
new stop and health code runs only after DDMA_START. Not a regression.

**Firmware:** 48h only stores the block size (sbdsp.cpp ~742). It cannot hold
IOCHRDY. The card's state survives anything but its own power-on: v4.1.1 has
no ISA RESET DRV input, so a PC reset that keeps the card powered leaves
DREQ1 held from 16:27. The DSP reset and AAh (seen at 16:59) do not clear it.

**Verdict:** stale card state is the only difference I can find (guess, not
proven: the event log cannot say whether the card lost power). The window
hung at its first access in a state with DREQ1 possibly held for 31 minutes;
the old segment boundaries wrote the window with DREQ1 held for ~5 ms and did
not hang, so the length of time or the post-reset IT8888 state may matter
(guess).

**Rejected guard:** reading the 8237 status register (8398h) for the DREQ1
request bit. It is itself a DDMA-window access, the step that hung; no window
read on record has returned anything but FF (DDMA_LOCK_INVESTIGATION.md).

**Built guard (no hardware access):** `sb-card-dirty.txt` next to the exe,
written before a stage's first hardware access, removed only after a clean
ending (health OK, no slow access, no stop path that could leave DREQ1
pending). While it exists every stage refuses; `cardoff=1` says the card has
been without power since and removes it. Seeded by hand for 16:59:47.

## 10. Stage 4 at 17:12:07: a 44 ms config read after a clean stage 4

**Run (boot 17:00:57, the owner says the PC was fully without power):**
the ARM passed (9 ms, like the first ARM of boot 15:57), the tone played,
FINISH cfg04 = 02800007, mixer 82h = 71, read 822E, D3h; then the health
check's raw config read 1 took 44.473 ms and read FFFFFFFF. The tool
stopped there (one timeout, not chained). The PC did not freeze.

**Is a silent 45 ms timeout old?** No sign of one today. In every log since
08:18, the preflight's config block (GET_INFO = 8 driver-path reads, each a
settle read plus the read, then 3 more) takes 4.5-6.7 ms line to line,
log write included; every FINISH (throw-away read, FINISH, its config read)
4.3-10.5 ms; every ARM 4.0-11.4 ms. The only 45 ms reads on record are the
08:34 probe (standard layout) and this one. This health check is the first
timed config read right after the end of a DMA run, so the state may be
older than today's data can show.

**Freeze paths, counted:** 16:28 preflight: about 22 config cycles in a row
(8 x 2 in GET_INFO, 3 x 2 more) with no stop; 16:59 ARM: 1 settle read and 9
window writes. DDMA_LOCK_INVESTIGATION stage 10: in this state every access
took ~50 ms and the 9th never returned. Both freezes fit "the same slow state,
then a chain of accesses" (guess).

**Changes (it8888ctl, dry-run only):**
- Gate before every DDMA_ARM: one timed raw config read; 20 ms or more stops
  before the ARM and nothing touches the window again in that process (no
  FINISH either). The ring's own settle read does the same.
- sbst_finish logs the throw-away read and the FINISH times; 20 ms or more
  stops all further card and window access.
- sbst_in / sbst_out refuse once a slow access was seen (before, a slow
  FINISH read was followed by the mixer and 822E reads).
- Health: a fast FFFFFFFF on read 1 is the known lost first cycle, not BAD.
- `sb-step-test 4 probe=each`: config check (i)-(iii) after the FINISH, the
  mixer read, the 822E read and D3h; stops at the first slow read.

## 11. Slow config read after DSP command E1h, no DMA (boot 17:27:31)

**Runs:** `port-cfg-probe 0x822C write=0xD3`: clean (lost FFFFFFFF fast,
then valid). `sb-step-test 2 probe=each cardoff=1`: reads 822E, 822E, 822A,
822C and writes 8226=01, 8226=00 each clean; write 822C = E1h (0.017 ms),
then cfg (i) SLOW 45.201 ms, FFFFFFFF. No DMA in that boot.

**Firmware (source, commit 74f57e5 = v4.1.1):** a 22Ch write is handled in
the PIO0_IRQ_1 handler (highest priority): `handle_iow` puts IO_WAIT (the
`iow` program then drives IOCHRDY low), calls `sbdsp_write` (stores the
byte, sets dav_dsp), and puts IO_END at its end (IOCHRDY released). E1h and
D3h differ only later, in `sbdsp_process` in the main loop: E1h puts two
reply bytes in the outbox, D3h clears a flag. Neither touches DREQ, IRQ or
IOCHRDY. One quirk: the `iow` program waits for the handler's first word
with IOCHRDY high, so if the handler runs late, IOCHRDY goes low briefly
after IOW has already ended. Nothing in the source holds it for milliseconds.

**Position never measured on the good boot:** on boot 15:57 no raw config
read ever followed a DSP command write. The only config cycles right after
DSP writes were the ARMs' settle reads after the data bytes A6h (stages 4-6)
and 07h (ring); all about 4.5 ms per ARM. Since then: 16:59 ARM after 07h
hung, 17:12 ARM after A6h fast, 17:12 read after D3h slow, 17:30 D3h fast,
8226 writes fast, E1h slow. Setup, registers (cfg40-60, cmd/status), driver
(installed 04:49) and link (x1 gen1, ASPM 3 -> 0) are identical in all boots.

**Where 45 ms comes from:** both limits fit: the root port's completion
timeout (Device Control 2 = 0400, value 0 = default range 50 us-50 ms) and
the IT8893 TLCR 50h = 01B9ABF2 (completion timeout 50 ms, discard timer on).
No status register was read after any slow read, so the data cannot say
which. RP and IT8893 secondary status already show received-master-abort
from boot (02:31 snapshot), so those sticky bits cannot show a new event.

**port-cfg-probe options (dry-run only):** `wait=ms` (spin between the card
access and the first config read), `status=1` (root port 0:28.3 and IT8893
status, device status, device control 2 and bridge control before and after;
buses 0 and 2 only, each read timed), `again=s` (after a SLOW read only: one
more raw read after s seconds).

## 12. E1h alone wedges the IT8893 (boot 18:13:57, 18:18:13)

`port-cfg-probe 0x822C write=0xE1 status=1 again=10`, the first card access
of a cold boot: write 0.026 ms; cfg (i) 40.4 ms FFFFFFFF; 10 s later 41.8 ms
FFFFFFFF again; root port device status 0010 -> 0012 (non-fatal error
detected, UR 0: a completion timeout is non-fatal by default); then the
IT8893's own config 04h (bus 2, its PCIe side) took 94 ms and read FFFFFFFF.
The wedge persists at least 10 s and reaches the IT8893, not only the IT8888.

**Every config cycle after a card access today (logs 15:58-18:18):**

| last card access before it | next cycle | fast | slow / hung |
|---|---|---|---|
| any read (822E, 822A, 822C, mixer) | config | all (~25) | 0 |
| write 8226 (reset 01/00) | raw config | 2 | 0 |
| write 22C = A6h (40h data) | ARM settle | 5 | 0 |
| write 22C = 07h (48h data), ~5 ms | ARM settle | 4 | 1 (16:59 hang) |
| write 22C = 07h/1Ch/DAh, 0.2-10 s quiet | FINISH settle | 17 | 0 |
| write 22C = D3h, ~5-15 ms | raw config | 1 (17:30) | 1 (17:12) |
| write 22C = D3h at process end, s later | next preflight | 6 | 1 (16:28) |
| write 22C = E1h, ~15 ms | raw config | 0 | 2 (17:30, 18:18) |

Rule that fits every case: only a config cycle whose last preceding card
access was a WRITE to 22Ch has gone slow; never after a read, never after the
8226 writes. E1h (the one command that leaves reply bytes unread) is 2 of 2;
D3h 2 of 9; 07h 1 of 21; A6h 0 of 5. On boot 15:57 every E1h was followed by
reads, never by config.

**cfg50/cfg54 (IT8888G V0.9, 6.3.10-6.3.11):** cfg50 byte 50h = 23h:
subtractive decode on (bit 0), delayed transaction for PIO on (bit 1), not in
PPDMA (bit 2), port 80h snoop (bit 5), palette ignored. 51h = F0h: top of
memory 16 MB, 8/16-bit I/O recovery 3.5 BCLK. cfg54 = 8C003F3F: retry timer
3Fh (x8 = 504 retries) without SERR#, discard timer 3Fh (x256 PCI clocks,
about 0.5 ms at 33 MHz) without SERR#, DDMA-concurrent on. The datasheet
(5.1): with delayed transaction the IT8888 retries every PCI cycle, config
included, until the ISA cycle in progress finishes; the discard timer only
drops a latched cycle the master never repeats. Nothing in 50h-57h bounds an
ISA cycle held by IOCHRDY.

**port-cfg-probe additions (dry-run only):** `then=p[,p..]` (up to 4 timed
reads after the card access, before the config check; a slow read stops),
`repeat=N` (1-10 rounds of access + check, stopping at the first slow read),
and `status=1` now reads only the root port after a slow read (status,
secondary status, device status, device control 2, link control/status, root
status; AER is in extended config space, not reachable through this path).

## 13. Rule 6: a card read between a card write and any config cycle (boot 18:30:18)

| Run (port-cfg-probe, same boot) | Result |
|---|---|
| `write=0xE1 then=0x822E,0x822A,0x822E,0x822A status=1` | fast (write 0.362 ms this time); replies 02, 01 |
| `write=0xE1 then=0x822E status=1` (replies left unread) | fast |
| `write=0xE1 then=0x822E repeat=10 status=1` | 10 of 10 fast |
| `write=0xE1 wait=100 status=1` (no read) | SLOW 42.4 ms FFFFFFFF; RP device status 0010 -> 0012 (non-fatal); link x1 gen1 DLL-active |

Write to 22Ch, one card read, then config: 12 of 12 clean (it does not
matter whether the read takes the reply). Write to 22Ch then config with no
read: 3 of 3 wedged (17:30, 18:18, 18:40), and 100 ms of waiting does not
clear it. All the freezes and slow reads of the day fit (table in section 12).
The mechanism is unknown; the rule is what the evidence supports.

The normal "lost first config cycle" FFFFFFFF in 0.02 ms after card I/O sets
the root port's secondary received-master-abort bit and logs no error; the
wedge logs a non-fatal error (most likely a completion timeout). They are two
different events.

**Rule 6, built (uncommitted, no hardware access):**

- **it8888ctl:** every IOCTL goes through one wrapper. A port write to
  8220-822F sets "write pending"; a card read clears it. Before any IOCTL that
  is not a plain card access or host memory only (config, GET_INFO, PCI
  config, DDMA ARM/START/FINISH/POLL, 8237, IRQ ack, batches with non-card
  ports), a pending write gets one timed read of 822Ch first, logged as "rule
  6: guard read". At process exit too (16:28 froze at the next process's
  preflight after a final D3h write). A guard read that fails or takes 20 ms
  stops the run, and the IOCTL is not issued; the sb-step-test stop path then
  skips its FINISH (channel left as it is, marker set). A write elsewhere in
  8000-8FFF left as the last access prints a warning at exit (no safe read port
  known). `port-cfg-probe guard=0` turns the rule off for one run.
- **Bridge (SB mode):** writes (single, batched) set the flag, reads clear it.
  Before every DDMA arm, ring arm and finish, and at quiesce, a pending write
  gets one timed read of base+0Ch. A failed or slow read (slow-stop limit, or
  20 ms) blocks every later DDMA call and goes dead. Stats: `sb_guard_reads`,
  `sb_guard_blocks`, printed in DOSBox-X's exit lines.
- **Windows backend:** with `isa8888_win32_set_guard` (DOSBox-X sets it to
  host base+0Ch in SB mode), every IOCTL passes the same check under one lock,
  which covers the watchdog thread's and close's finishes; a guard read at
  close; a slow read after a write blocks every later IOCTL.
- **Why 22Ch and not 22Eh:** PicoGUS v4.1.1 serves 2xCh reads from the
  write-buffer status without changing state; a 2xEh read acknowledges the
  8-bit IRQ (in the bridge it would eat the guest's IRQ). The proof used 822Eh;
  822Ch is the same window (cfg60, 16 bytes at 8220h, fast DEVSEL) and the
  same card decode, one step less proven.
- **Fake driver (it8888ctl):** a config/DDMA IOCTL as the next cycle after an SB
  write counts as a violation. With rule 6: 0 in every stage 2-7 and mode; with
  it off: 2-10 per run. A slow access swept over every step of stages 4, 5, 6, 7
  autoinit and 7 segments: 0 violations.
- **Bridge tests:** the sim card counts a DDMA call (or the next process) right
  after a card write as a wedge. All tests pass; built without rule 6, 19 fail.
  New `test_sb_rule6` covers segments, ring, single cycle, a guest's last D3h
  write, and a slow guard read (no finish after it, even at exit).

**GUS mode, report only:** the bridge arms GUS DDMA right after the guest's
41h kick is intercepted. The guest's register select (3x3) is a forwarded
write and no read comes between it and the arm (from the code; the logs do not
show each access). That is about 45,000 uploads in 10 DOSBox-X runs that ended
with a summary line. So write-then-config was routine in GUS mode through the
cfg5C window (E3008340: fast DEVSEL, 8 bytes at 8340h; cfg60 is also fast
DEVSEL). The 2026-12-11 GUS DDMA locks (uploads 2 and 17, and at Doom's
upload rate) have no recorded cause. That points at the SB firmware's write
handling (or 22Ch specifically), not the window or the DEVSEL speed (a guess).

## 14. Boot 19:20: a guard read did not stop the wedge (stage 7, 19:26)

`sb-step-test 7 mode=autoinit refill=0 seconds=10`: reset AA, E1h -> 02 01,
D1h, 40h A6h, 48h FFh 07h, then the ring gate: the rule-6 guard read of 822Ch
(FF in 0.016 ms) ran about 4.5 ms after the 07h write, and the gate's raw config
read about 4.5 ms after that took 46 ms (FFFFFFFF). Stopped cleanly, marker set.
Earlier in that boot, 10 E1h writes each followed by a read of 822C were clean,
but they left 20 reply bytes queued. The next stage 4 reset answered 02: in
PicoGUS v4.1.1 a written but unprocessed byte (dav_dsp) survives a DSP reset,
runs afterwards, and replaces AAh.

**Gaps measured from the logs** (each log line costs about 4.5 ms, so the gap is
the line distance; "after" = the last card access before the config cycle):

| boot | after | gap to config | result |
|---|---|---|---|
| 15:57 | write A6h (x3), 07h (x4) | 4.0-5.8 ms | ok x7 |
| 15:57 | read 22Eh (stage 6) | 4.1-8.3 ms | ok x7 |
| 16:27 -> 16:28 | write D3h (process end) | 26 s | froze at the next preflight |
| 16:59 | write 07h | 4.6 ms | hang in DDMA_ARM |
| 17:12 | write A6h | 9.4 ms | ok |
| 17:12 | write D3h | ~0.1 ms (no log line between) | SLOW (health) |
| 17:30 | write D3h (first access of the boot) | 14.6 ms | ok |
| 17:30 | reads, writes to 8226 | 12-15 ms | ok x6 |
| 17:30, 18:18 | write E1h | 15 ms | SLOW x2 |
| 18:30-18:40 | read 22Ah/22Eh | 13-19 ms | ok x12 |
| 18:40 | write E1h + 100 ms wait | 117 ms | SLOW |
| 19:26 | read 22Ch (write E1h 9 ms before) | 12-20 ms | ok x10 |
| 19:26 | write 07h, 4.5 ms, guard read 22Ch | 4.5 ms after the read | SLOW |

No timing rule fits every row. The 15:57 boot did write-then-config and
read-then-config at 4-6 ms fifteen times without trouble. On every later boot a
config cycle after a write (any gap, 26 s and 100 ms included) went wrong 7 times out of 9 (ok:
A6h at 9.4 ms, D3h as the first access of a boot). Reads with 12-20 ms before
the config cycle are 29 of 29 clean. The one read that did not help came 4.5 ms
after the write and 4.5 ms before the config cycle. Two candidates fit all the
post-15:57 rows: the read must come some ms after the write (the card done
with it), or the config cycle must come some ms after the read. A per-boot or
per-card-state factor is needed to explain 15:57 either way.

**Changes (uncommitted, no hardware access):**

- it8888ctl rule 6: after the guard read, 10 ms off the bus before the IOCTL
  (`guardgap=ms`, 0-100, in port-cfg-probe and sb-step-test); the wait is left
  out of every timed access (sbst_ms subtracts it), so a 10 ms guard never
  counts as a slow config read.
- port-cfg-probe: `seq=b,..` (up to 8 DSP bytes, each after a bit-7-clear poll,
  like sb-step-test), `wgap=ms` (last write to the then= reads), `gap=ms` (last
  read to the config check), `drain=1` (read 22Ah while 22Eh bit 7 is set, 16
  max). With wgap= or gap= the log lines from the card access to the end of the
  check are buffered (no console or file write in between), so the gaps are
  exact; a line before the section says so.
- sb-step-test DSP reset: drain stale bytes first; if the answer is not AAh,
  drain and reset once more before judging "NO SB DSP".
- Bridge: 10 ms after each guard read (`sb_guard_gap_us`, default 10000;
  `sb_guard_wait_us` stat); Windows backend: 10 ms after its own guard reads.
  Cost: segments mode pays 10 ms per arm/finish that follows a card write; the
  ring arms once. DOSBox-X is NOT rebuilt (its tree still has the 18:56 copies).

## 15. Boot 19:47: 55 clean probe rounds, then a freeze at the stage 4 finish

Probes (all clean, every config read fast, no root-port error): 48h FFh 07h
with wgap/gap 10/15, 10/0, 0/15 and 0/0 (40 rounds); E1h + read + drain (5);
D1h 40h A6h 48h FFh 07h, wgap=5 gap=5 (10). Then `sb-step-test 4 cardoff=1`:
reset AA, E1h -> 02 01, D1h 40h A6h; gate: guard read 7F, 10 ms, raw config
FFFFFFFF in 0.046 ms (fast); ARM; START; 14h FFh 07h; 184 ms off the bus;
then the finish: **guard read 822C = 7F in 0.018 ms**, 10 ms, the throw-away
raw config read, DDMA_FINISH -> frozen (no further line, so it is not known
whether the raw read returned slow and the FINISH chain then froze, or the raw
read itself hung; every earlier wedge returned a slow raw read in 40-46 ms and
froze only in driver-path chains, so the first is likelier - guess).

**What is proven about that finish.** The same stage 4 finish (block end,
nothing on the bus, throw-away raw config read, FINISH) ran clean about 40
times today (15:59 stages 4, 5, 6 x8, 7 x21 finishes, 16:27 ring, 17:12 stage
4). The 19:51 finish is the only one with a card access between the block end
and the finish: the rule-6 guard read. The driver's 2026-12-01 note (GUS,
DDMA_PROVEN) says the IT8888 stops claiming its window and config space after
terminal count until a master clear, and bridge rule 2 is "the next access
after a completed transfer is the finish". Rule 6 broke rule 2 there. That is
the strongest single candidate for this freeze (not proven: one event).

**Gaps and I/O counts do not separate the cases.** Identical histories went
both ways on different boots:

| history before the config cycle | clean | wedged/hung |
|---|---|---|
| D1 40 A6 48 FF 07, ~4.5 ms, ARM (no read) | 15:58 x3, 16:27 | 16:59 |
| D1 40 A6 48 FF 07, 4.5 ms, read 822C, 4.5 ms, config | 19:51 (wgap 5/gap 5) x10 | 19:26 (read said FF = busy) |
| A6, 4.5-9 ms, ARM or gate | 15:59, 17:12, 19:51 | - |
| D3 last, ~30 s, next process's config | 15:57 boot x6 | 16:28 (after a ring stopped by DSP reset) |
| D3 last, ~0.1 ms, config | - | 17:12 |
| E1h, no read, 15-117 ms, config | - | 17:30, 18:18, 18:40 (3 of 3, plus 18:13) |
| E1h, read, 9-20 ms, config | 22 of 22 | - |
| block end (DMA), no card access, throw-away + FINISH | ~40 | - |
| block end, card read, 10 ms, throw-away + FINISH | - | 19:51 |

Time since the last config cycle (11 ms to 36 s), card I/O count since it (1
to ~1500 reads, 1 to ~10 writes) and DMA cycles since it (0 to ~110000) are
all found on both sides. Only two groups are deterministic: E1h with no read
(4 of 4 wedged) and finishes with nothing in between (about 40 of 40 clean).
The 15:57 boot stays an anomaly for every timing rule: 16:59 repeated its
stage 7 ARM history exactly and hung.

**Changes (uncommitted; no hardware access):**

- Finish gate. it8888ctl: the throw-away raw config read before every FINISH
  (stage finishes, fast re-arm, stop path) is timed; refused or 20 ms or more
  means no FINISH, no more card or window access, channel left as it is,
  marker kept. Windows backend: the same gate (one timed raw config read)
  before every DDMA_ARM and DDMA_FINISH in SB mode; a slow one refuses that
  IOCTL and every later one.
- Rule 2 before rule 6: no guard read between a block end and its finish (tool:
  `r6_tc`; bridge: `ddma_finish` no longer calls the guard; backend: no guard
  before DDMA_FINISH). A finish that answered clears the pending-write flag.
  The guard before ARM, before the gate, and at exit stays. Rule 6 is now
  documented as unproven.
- Dry runs: every stage, no guard read before any finish; a slow throw-away
  read (stages 4, 6, 7 ring, 7 segments) stops with no FINISH. Bridge tests
  all pass (17 fail with the guard compiled out). DOSBox-X not rebuilt.

## 16. Boot 20:25: stages 4, 6, 5 clean; stage 7 ring gate slow again; arm moved

Boot 20:25 (first runs with the finish gate and no guard before a finish):
stage 4, stage 6 (8 blocks) and stage 5 clean, 10 finishes, throw-away read
88881283 in 0.02 ms (with nothing between block end and finish the first
config read is no longer the lost FFFFFFFF), health OK. Then stage 7
autoinit: D1 40 A6, ring fill, 48 FF 07, guard read 7F, 10 ms, ring gate SLOW
41 ms, not armed, stopped cleanly. A config cycle after 48h FF 07 is now bad
3 of 7 (16:59, 19:26, 20:43); after A6h it has never failed. Not explained.

**it8888ctl, stage 7 (all three modes):** the arm now comes where stages 4-6
put it: gate right after A6h, DDMA_ARM (autoinit: ARM, settle read, 839Bh
mode write, START, as at 16:27), then 48h lo hi and 1Ch with the channel
live. 48h only stores the block size (sbdsp.cpp v4.1.1) and the card asks for
data only after 1Ch, as 14h does in stage 4. No config cycle or window access
from 48h until the stop. Ring stop: DAh, block-end IRQ by mixer 82h reads,
then the finish gate, so the last card access before it is a read; if no IRQ
comes, the DSP reset is now followed by one read of 2xCh before the gate.
In auto-init the 8237 reloads at terminal count and stays live, so the
2026-12-01 "after TC the IT8888 stops claiming config space" state should not
arise; DAh ends the card's requests before the finish.

**Bridge: not changed.** It arms in `sb_exec` when the start command
arrives, before its last byte reaches the card: for 1Ch that is right after
the guest's 48h lo hi (the failing ordering), for 14h lo hi it is between lo
and hi. Possible designs, none yet proven:

1. Arm a silence ring early (at the guest's 40h xx, matching stage 4) and
   keep it armed; stream guest data into a fixed host ring by the sample
   clock instead of mirroring the guest's buffer 1:1. One ARM per session,
   one FINISH at exit. Risks: the host ring length no longer equals the
   guest's buffer, so position/IRQ mapping and wrap handling become new code;
   a guest that never sets a time constant needs another trigger; unproven on
   the card for long silences with the channel live.
2. Arm at the guest's 8237 programming (unmask) if that comes before the DSP
   parameters. Order varies by game; often it comes after 48h lo hi.
3. Keep the current arm point but put a read and a delay in front of it (rule
   6): failed at 19:26 and 20:43.

DOSBox-X not rebuilt; its tree still has the 18:56 copies.

## 17. Boot 21:11: all passed; the bridge now arms once, after 40h (option a)

Boot 2026-12-12 21:11:54 (full power-on, dev_sb_setup.ps1, ASPM off):

| Run | Result |
|---|---|
| stage 4 | clean, finish with no guard read before it |
| stage 7 reordered (gate after A6h, ARM, settle, 839Bh = 59h, START, then 48 FF 07 1C), 10 s | clean, tone heard |
| stage 2 | clean |
| stage 7 reordered, 30 s, irqtime=1 | clean; 162 card IRQs, period 184.4938 ms vs 184.3218 ms expected (card -932 ppm), largest single-period error 0.719 ms, no missing period; stop IRQ 47.7 ms after DAh; finish clean |

So the arm right after the time constant held 4 times out of 4 today with
the gate in front, and the ring ran 40 s with no re-arm.

Bridge change (option (a), coordinator brief 02:18Z): `sb ring = true` is now
a session ring, armed once right after the guest's first 40h xx and finished
only at exit, with no DDMA call in between. Design, the proven recipe and the
unproven parts: SB_DDMA_PLAN.md section 8. Unit tests all pass, including the
invariant "after the first DSP write, only the session arm and the exit
finish". DOSBox-X rebuilt (Release SDL2 x64) with the new bridge; Doom's
timedemo ran to the end on DOSBox-X's emulated SB 2.0 with the bridge
disabled. The bridge with the session ring has not run on the card yet.

## 18. First session-ring run (dev_sb.ps1, 21:50:49): a plain card access timed out at 189 s

Same boot (21:11:54). Armed once after `40h A6` (real 2.84 s). Played until
real 189.154 s (emulated 181.2 s, 95 % speed), then one card port access took
44 300 us. The old slow-stop path then sent a DSP reset (that write took
49 264 us) and tried a finish, which the backend's gate refused (slow config
read: the backend's "1 failed or slow"). DOSBox-X exited normally; the PC
stayed up.

What the counters say (no per-access trace existed in this build):
- Port writes 19 277 = 19 256 mixer index writes (one per mixer 82h read; the
  game never wrote the mixer, so no index restores) + 1 bridge DSP reset + 20
  game writes. The game sent about 20 card bytes in the whole session, all at
  start (reset, E1h, 40h A6, 48h, 1Ch...): no DSP command later, so the demo
  change at about 150-160 s did not reach the card. One auto-init transfer
  ran the whole time.
- Port reads 32 781 = 19 256 mixer data reads + 13 525 game reads (13 461
  acknowledgements of 2xEh, about 64 at start).
- 13 461 card IRQs in about 186 s = 72 per second: Doom's block is about 154
  bytes (13.8 ms) at 11 111 Hz (inferred, not logged).
- About 2.07 MB went through the 32 KB ring: about 63 wraps, each in the
  middle of a card block, all fine until the end.
- Which access was slow (inference): not a mixer data read (8225h). That
  read always follows the index write, and the backend blocks every later
  call when a read after a write takes 20 ms or more. It did not block: the
  DSP reset after it reached the bus and took 49 ms. So the slow access was
  a mixer index write (8224h = 82h) by the bridge, a game read of 2xEh, or a
  game write (unlikely: none after start).
- Mid-session driver calls, from the code: PORT_READ, PORT_WRITE (the emulator
  thread only, all under the backend's io_lock) and DMA_WRITE (RtlCopyMemory
  into the common buffer: host memory, no IT8888 cycle). The watchdog thread
  issues nothing for a ring (deadline 0). The only config reads are at
  startup (cfg58/5C/60) and in the gates. "0 DDMA calls refused mid-session".
  So no config cycle or DDMA-window access came anywhere near the failure.
  This is the first slow plain card I/O cycle. All earlier slow events were
  config reads, and they took the same 40-49 ms.

Changes (built, unit tests pass; DOSBox-X rebuilt with only these two):
- Trace ring: the bridge keeps the last 256 card accesses and events (guest or
  bridge read/write with value and duration, guard reads, host ring writes,
  guest IRQs, DDMA arm/finish) and writes them to the log when it stops on a
  slow access. dev_sb.ps1 puts them all in its report.
- Slow access: no DSP reset, no finish, no more card or driver calls (the
  backend's new stop_all refuses everything, the close's finish and guard read
  included); the host ring is filled with silence first (host memory). The
  log asks for a power-off at the wall.

## 19. Simulated card, Doom on the sim, the small-block session stage (2026-12-12, 22:20-23:30; no hardware)

Nothing in this section touched the card or the driver. One mistake came
first: at 22:17 a launch script lost its `backend=sim` argument and the normal
DOSBox-X opened the driver on the card, which was still wedged from 21:54. The
PC froze, showed CLOCK_WATCHDOG_TIMEOUT and rebooted at 22:18:22 (Kernel-Power
41, BugcheckCode 0, no new dump). That script is retired. Since then the only
exe that runs is a simulator-only build, and the launch script checks it
before every start.

### Tools (all uncommitted)
- `core/isa8888_backend_sim.c/.h`: a simulated IT8888 + PicoGUS SB behind the
  same backend interface. It runs on the host clock with the card at -932 ppm
  and models a DSP 2.01 subset plus mixer 82h. It can write WAV files and has
  an oracle: for every byte the card plays, the byte a real SB + 8237 would
  play from guest memory at that moment.
- A simulator-only DOSBox-X (`bin\x64\SimOnly`, compiled with
  `/DISA8888_NO_DRIVER`). The win32 backend compiles to stubs, so the exe
  contains neither the device path nor `IT8888VDMA`. `simrun.ps1` (scratchpad)
  refuses to start an exe that contains either one. It runs muted (`nosound`)
  and writes its own conf.
- New `[isa8888]` options: `backend=driver|sim`, `sim ppm`, `sim wav`,
  `sim ack wait`, `sb lag us`, `sb self ack`.
- `it8888ctl_fake.exe` is a separate build of it8888ctl (`/DIT8888CTL_FAKE`,
  `tools/it8888ctl/fake/`): `open_dev` returns a dummy handle, and every
  DeviceIoControl goes to the same simulated card. The exe contains no device
  name. The real it8888ctl only gains new code and options (it still compiles
  clean); I did not run it.

### What Doom does (sim, SIM watch log)
- Transfer 1 is `14h`, 12 bytes. Transfer 2 is `1Ch` auto-init with
  128-byte blocks at 11 111 Hz, from a 4096-byte guest buffer.
- At each IRQ, Doom writes the block after the one now playing.
- The earlier "154-byte block" inference in section 18 is wrong. The block is
  128 bytes. See item B for what that means for the 21:50 run.

### Feed fix and results (Doom `-timedemo demo1`, cycles fixed 30000)
| Run | Wrong bytes vs real SB | Host ring writes | Realtics |
|---|---|---|---|
| Before the fix (22:11) | 2011 in 313 runs | 37 968 (183.7 MB) | - |
| lag 0 (td2) | 149 in 9 runs | 15 020 (50.1 MB) | 5220 |
| lag 0 (td4, repeat) | 155 in 13 runs | 15 029 (50.1 MB) | 5220 |
| lag 1000 us (td3) | 38 853 in 7443 runs | 14 996 | 5221 |
| DOSBox-X's own SB, isa8888 off | - | - | 5219 |

- About 1.67 M bytes were compared per run. Every wrong byte in the lag 0 runs
  falls in the first 4 s of play, while the game is loading. Each run of wrong
  bytes starts at a block start: Doom refilled the block just as the card
  started it, up to about 2 ms late. A real SB fetches each byte just in time.
  The bridge copies at the 1 ms tick, so those bytes are gone. Getting to 0
  would need a lag, and the lag costs far more (td3). `sb lag us` stays 0.
- One earlier run (td0, 22:42) had 500 461 wrong bytes, mostly silence. Two
  repeats with the same exe gave 149 and 155. I do not know the cause. My
  guess is that something else on the PC starved the emulator thread.
- Emulated speed matches DOSBox-X's own emulated SB: 5220 vs 5219 realtics
  for 5026 gametics. Pitch: the card took 1.668 M bytes in 150 s = 11 111 Hz
  (time constant A6), as a real SB would.
- The video is fine in direct3d. The black window on 12-12 came from
  `output=opengl` (OpenGL 1.1 here). dev_sb.ps1 now sets direct3d.

### 4a. Ring refresh cost
- Writes: about 100 DMA_WRITE calls a second, one per game refill plus the
  lead steps (under 1000/s at most: one feed per tick). Only the changed span
  is written, about 3.3 KB on average.
- Per-call cost: each call sends the whole 65 544-byte `IT8888_DMA_WRITE`
  struct, because the driver's `GET_IN` asks for the full size. That is about
  6.5 MB/s of buffered copy into the kernel. It is host memory only, with no
  IT8888 or ISA cycle.
- Possible change: a driver that accepts `8 + Count` would remove most of this
  copy. That is not needed now, and I have not changed the driver.

### B. Lost IRQs, double acks, re-entry
- The 21:50 hardware run had 13 461 card IRQs in about 186 s, 72 per second.
  128-byte blocks at 11 111 Hz should give 86.8 per second. The bridge counted
  none from time. So the card's own block period was about 13.8 ms, not
  11.52 ms. Stage 7, with 2048-byte blocks and no 2xEh acks, measured the
  exact rate.
- A guess that fits "slow and slightly distorted": the PicoGUS may hold its
  next auto-init block until the 2xEh ack. Doom's audio would then run about
  17 % slow, with a short gap at every block.
- The sim model of this (`sim ack wait`) loses only 4 % (5.9 s in 150 s),
  because in the sim the ack follows within about 0.5 ms. Bridge acking
  (`sb self ack`) made no difference in the sim: the delay is the bridge's
  poll latency, not the guest's. I left it in, off by default.
- The hardware test that decides it: `session=1 bytes=128 ackdelay=0` against
  `ackdelay=3000`. If the card waits, the measured block period grows by about
  the ack delay. On the fake, a waiting card gives 12.02 ms and then 15.00 ms;
  a card that does not wait gives 11.53 ms both times.
- Double ack: when a timed block end has covered a block, the card's later IRQ
  is acknowledged by the bridge (`stale`). With self ack on, the game's 2xEh
  reads during a transfer get 7Fh without a card access, except while a DSP
  reply is pending. So the game cannot acknowledge a block the bridge has not
  seen yet.
- Re-entry: a guest IRQ is raised once per block end. If the game has not
  acknowledged the previous one, the PIC line is already high and the two
  merge, as on a real SB.

### C. Candidates for the 44 ms plain I/O cycle (21:50, at 189 s)
1. The IT8888's PCI-side retry limit. The 44 ms matches the 40-49 ms of every
   earlier slow config read. Whatever held the ISA cycle, the 44 ms is
   probably how long the IT8888 and host waited, not the hold itself (a
   guess).
2. The PicoGUS holding IOCHRDY, for example while its firmware handles a
   block end or an ack. With 128-byte blocks there are 87 block ends a second,
   13 times stage 5's rate.
3. DDMA arbitration: a PIO cycle meeting the IT8888's distributed-DMA cycle
   for the card's DREQ. That happens 11 111 times a second and is constant,
   so it is less likely to explain one event in 189 s unless it needs a
   coincidence with (2).
4. If the card waits for the ack (B), the game's 2xEh read lands exactly when
   the card restarts DMA, 87 times a second.
- The 256-entry trace (in both the bridge and it8888ctl) will name the access
  next time. The session stage reproduces this bus pattern without DOSBox-X.

### D. Next hardware plan (for review; expected-good first)
Each step on a cold boot: power off at the wall for 30 s, then
dev_sb_setup.ps1 once. Stop at the first SLOW line or freeze, and send the log
with its trace.
1. `sb-step-test 4` (the proven single block).
2. `sb-step-test 7 mode=autoinit seconds=300` (2048-byte blocks, no polls).
3. `sb-step-test 7 mode=autoinit irqtime=1 seconds=300` (mixer polls, no acks).
4. `sb-step-test 7 mode=autoinit session=1 bytes=128 seconds=60`, then
   `seconds=300`: Doom's bus pattern without DOSBox-X (mixer polls near block
   ends, a 2xEh ack per IRQ, one DMA_WRITE per IRQ).
5. `... session=1 bytes=128 seconds=60 ackdelay=3000`: compare the "card block
   period" line with step 4.
6. Doom on the card only after that, with the `sb self ack` setting chosen
   from step 5.

## 20. Boot 22:18:22 (post-crash, no wall power-off): a mixer index write during DMA wedged; polls are now read-only

The person's runs (logs in it8888vdma_win10_predosbox):
- `sb-step-test 4`: clean.
- `sb-step-test 7 mode=autoinit seconds=300`: 300 s clean. This was 4811
  host refills with no card access while the card played. The stop IRQ came
  156.6 ms after DAh, the finish was fast and health was OK. It is the first
  5-minute DMA run.
- `sb-step-test 7 mode=autoinit irqtime=1 seconds=300`
  (sb-step-7-20261212-233338.log): after 8273 ms, 8118 mixer polls and 44 IRQs
  (period 184.4892 ms, -907 ppm), `SLOW: write 8224 = 82 took 40.5 ms`.
  - The trace shows a steady pattern: write 8224 = 82, then read 8225 -> 70,
    every 1 ms, plus a DMA_WRITE of about 556 bytes every 50 ms.
  - At -5.994 ms a poll read 71 (block-end IRQ), followed by the 822E ack.
    After five more normal polls came the slow index write.
  - The tool stopped as designed: no finish, marker left set.

**Reading:** a card write while the card is in a DMA transfer goes slow
roughly once per 10 000-30 000 writes:
- this run: 8118 index writes;
- the 21:50 Doom run: 19 256 index writes before its slow access (section 18);
- the 21:17 irqtime run survived 29 987.

Five minutes of DMA with no card access is clean. The boot was not a cold
one, since the card kept power across the 22:18 crash reboot. So the rate is
from one warm-boot run plus two earlier ones.

**PicoGUS source** (polpo/picogus `sw/sbdsp/sbdsp.cpp`, `sw/picogus.cpp`,
read from GitHub; no line numbers):
- The mixer index (`sbdsp.mixer_command`) is set only by a write to 2x4.
  Neither the DSP reset, the DSP commands nor the DMA ISR changes it.
- A 2x5 read (`sbmixer_read`, register 82h = `0x70 | irq_8_pending`) has no
  side effect.
- So one index write, then reads only, works.
- Every SB port write holds the ISA wait for the whole `sbdsp_write` call (the
  "slow" write path). Reads also wait.
- The 8-bit auto-init DMA goes on to the next block without waiting for the
  2xEh ack. The ack only clears `irq_8_pending`. This rules out the
  "waits for the ack" guess of section 19.
- The 72 IRQs/s of the 21:50 run is therefore still unexplained. My guess:
  IRQs were merged while the game's ack was late, which the
  `session=1 ... ackdelay=3000` run will show as missing card IRQs.

**Changes** (code, fake dry runs, unit tests; nothing run on the card):
- it8888ctl:
  - The tool now remembers the last index it wrote to 2x4. Before each DMA
    start (1Ch, 14h) it writes 82h once, while the card is not asking (the
    log line is "mixer: 8224 = 82 once now, before the card starts asking").
  - Every poll after that only reads 2x5: irqtime=1, session=1, the ring stop
    and the stage checks.
  - `pollwrite=1` restores the old write-then-read polls, for a deliberate
    wedge-rate test later.
  - New counter at the end of every auto-init ring: "card writes while the
    card was asking ...: N (expected 1: DAh)". DAh is the one unavoidable
    write: there is no write-free way to end auto-init. The other stops
    (D0h, DSP reset) are writes too, and a FINISH under an asking card
    strands DREQ.
  - Ring stop: if an IRQ was pending at DAh and no further IRQ comes within
    one block + 50 ms, the acknowledged one was the last. The card has
    stopped, so there is no DSP reset (that would be two more writes).
  - `session=1 mixer=0`: no mixer access at all. Block ends come from the
    clock, with a 2xEh read at each.
- Bridge:
  - The index 82h is written once at the session arm, and again before a DSP
    byte only when the card is not in a transfer and its index is not 82h.
  - Polls read 2x5 only.
  - If the game writes its own index (forwarded, as before) and the card is in
    a transfer, the bridge does not poll. Block ends then come from time
    (`sb_mixer_skipped`), until the card is idle again.
  - A game read or write of 2x5 first puts the game's own index back on the
    card. That write is the game's.
  - The old "restore the game's index after each poll" write is gone.
  - New stats: card writes during a transfer, split three ways: the bridge on
    its own (must be 0), the game's own, and the stop at exit (DAh or reset).
- Unit tests: every card write made while the simulated SB is in DMA, outside
  a guest access and outside quiesce/destroy, fails the run.
  - New bridge: 0, with 32 guest writes, all passed.
  - Previous bridge: 16 297, failed.
- Sim Doom timedemo (sim-only exe, muted):
  - 0 wrong bytes of 1 667 866 (this run had no startup misses);
  - 34 379 read-only mixer polls;
  - 0 bridge writes during a transfer and 3 game writes (my guess: Doom's
    48h/1Ch bytes while its first 12-byte single-cycle transfer was still
    playing);
  - 5221 realtics.

**The day's wedges under this lens:** keep the two triggers apart. The
section 12/13 wedges (E1h with no read before a config cycle; 48h FF 07 then
the ARM settle; D3h then config) all had the card idle, with no DMA. Their
rule is "a config cycle right after a card write", and the fix was a card read
in between (rule 6). The 21:50 and 23:33 slow accesses were plain card I/O
during DMA, with no config cycle involved. What they have in common: in every
case the last card access before the bad cycle was a write. They are not the
same trigger, and I have not merged them.

## 21. Cold boot 23:50:20: read-only polls, all clean

Logs: sb-step-4-20261212-235157.log, then sb-step-7-20261212-235204, -235322,
-235332 and -235407. The person ran shorter durations than planned.

| Run | Result |
|---|---|
| `4 cardoff=1` | marker removed; index 82h written once before 14h; clean, health OK |
| `7 mode=autoinit irqtime=1 seconds=30` | 29 978 read-only polls; 162 IRQs, 184.4940 ms (-933 ppm); stop IRQ 54.6 ms after DAh; 1 card write while asking (DAh); health OK |
| `7 ... session=1 bytes=128 seconds=6` | 520 IRQs, 0 timed; period 11.5293 ms; 1 write while asking; health OK |
| `7 ... session=1 bytes=128 seconds=30` | 2601 IRQs, 0 timed, 9314 polls; period 11.5306 ms; longest gap 12.96 ms; 1 write while asking; health OK |
| `7 ... session=1 bytes=128 seconds=6 ackdelay=3000` | period 11.5305 ms, the same as with no delay: the card does not wait for the ack (as the source says) |

- The ring stop now ends without a DSP reset on 128-byte blocks: "the
  acknowledged one was the last".
- The card gives 86.7 IRQs/s at 128 bytes, so the 72/s of the 21:50 Doom
  run came from the bridge/emulator side. My guess is that card IRQs merged
  when the game's ack came more than one block late (95 % emulated speed),
  and the old bridge then counted one block end for two. The simulator can
  check this with a slow-ISR guest; the hardware check would be
  `ackdelay=12000` (longer than a block).

## 22. Doom on the card, read-only bridge (23:54:50, same cold boot) and merged IRQs after stalls

**Doom run** (dosbox-x\isa8888-test\last-report.txt; DOSBox-X built 23:48:00):
- 140.2 s of auto-init play (real), exit by DAh with the stop IRQ 1.0 ms
  later, finish. No slow access; the slowest port access was 147 us (13 us
  average over 44 082 reads and 21 writes).
- Card writes during the transfer: 0 by the bridge, 2 by the game.
  31 964 read-only mixer polls.
- Guest IRQs: 12 056, all from the card (0 timed), which is 86.0/s. The card at
  -932 ppm gives 86.72/s, so 12 156 were expected: about 100 short (0.8 %).
  The 21:50 run (write-then-read polls) had 72/s.
- Speed: 141.1 s emulated in 143.0 s real = 99 % (21:50: 95 %).

**The 100 missing IRQs:** the bridge in that build snapped a card IRQ to the
block end after the last one it counted. After an emulator stall longer
than a block, several card IRQs show as one pending mixer bit. The bridge
then counted one block, re-anchored behind the card, and stayed behind
(each later poll found the next IRQ already pending).

New unit test `test_sb_ring_stall`: Doom-like guest (4096-byte buffer,
128-byte blocks), card at -932 ppm, 9 s, with an emulator stall every 2 s
(no tick, no guest action). Results with the old code:

| stall | guest IRQs / card block ends | guest 8237 vs card | wrong bytes after the stalls |
|---|---|---|---|
| 15 ms | 778 / 780 | +266 bytes | 2998 |
| 30 ms | 773 / 780 | +906 bytes | 0 |
| 100 ms | 749 / 780 | -118 bytes | 0 |

Fix (`ses_card_end`, code and unit tests only, not in any build yet):
- On a card IRQ, the bridge takes the latest block end the time estimate has
  passed (1 ms slack for clock error) and counts every block end up to it.
  The guest gets all of them, one per tick.
- The position snaps to that boundary only when the IRQ was seen within the
  3 ms poll window. When it was seen late, the time estimate stays.
- New stat `sb_irq_merged`.
- After the fix, at 0, 15, 30, 37, 100 and 250 ms stalls: guest IRQs equal
  card block ends (780 / 780) every time, 0 wrong bytes, and the guest is
  +10 bytes from the card, the same as with no stall (no drift).
- The full suite passes, with 0 bridge writes during DMA.
- A first try that allowed the full 3 ms window when counting gave one extra
  IRQ and a lasting one-block lead at 30 ms. Counting a block end the card
  has not reached leaves its real IRQ pending for the next poll.

## 23. Why Doom sounded bad on the card: position drift after emulator stalls (sim reproduction)

The person heard Doom on the card (23:54:50 run) as "distorted ... kinda
played slow", even though the run log was clean.

**PicoGUS fetch model** (polpo/picogus `sw/sbdsp/sbdsp.cpp`, `sbdsp.h`):
- `SB_RING_SIZE 8`. The card fetches one DMA byte per request, back to
  back, while the 8-entry sample ring has room.
- The block IRQ is raised when the last byte is fetched, not when it is
  played.
- So the card fetches at most 8 bytes (0.7 ms) ahead of the audible sample.
  That is too small to matter.
- The ring is cleared only by a DSP reset, not by 14h/1Ch, DAh or D0h.
- Output: `sbdsp_generate_sample()` resamples to the output rate with linear
  interpolation and holds the last sample when the ring is empty.

**What the sim could not see:**
- The DOSBox oracle compares each byte the card plays with guest memory at
  the card's own byte count.
- If the guest's 8237 view drifts from the card, Doom ("write the block
  after the one playing") writes a block the card has already fetched.
  The card and the oracle then read the same stale previous-lap data
  (368 ms old), so the oracle reports 0 wrong.
- New sim metric "SIM position": card byte minus the guest's 8237 position,
  with catch-up bursts after a stall left out.
- New sim option `sim stall ms` / `sim stall every ms`: the emulator stops
  in the tick handler while the simulated card plays on. A first version
  stalled inside a port read, and the bridge correctly stopped on it as a
  40 ms slow access.

**Sim Doom timedemo, 230 s, stall every 2 s:**

| bridge | stall | guest IRQs raised / card block ends | wrong bytes | position error >= 256 bytes |
|---|---|---|---|---|
| old | 0 | 13 027 / 13 030 | 168 | 0 |
| old | 20 ms | 12 968 / 13 039 | 471 749 (28 %) | 85 % of bytes |
| old | 40 ms | 12 950 / 13 166 | 1 168 812 (69 %) | 87 % of bytes |
| new | 0 | 13 030 / 13 031 | 266 | 2 bytes |
| new | 20 ms | 13 034 / 13 032 | 1 308 | see note |
| new | 40 ms | 13 163 / 13 164 | 518 | 104 bytes |
| new + one-block lag (`sb lag us=11520`) | 40 ms | 13 159 / 13 160 | 245 | 0 |

The old bridge with 20 ms stalls loses 73 guest IRQs. The card run lost
about 100 in 140 s. That is the same signature: on the card, Windows
scheduling stalls DOSBox-X (99 % speed).

Note: one new-bridge 20 ms run shows the guest's 8237 *ahead* of the card by
up to 510 bytes (mean -304). The bridge's own estimate stays within about
10 bytes of the card at every mismatch line. The 40 ms run and the no-stall
run show -22 to -28. The cause is not found. A guest ahead of the card only
makes Doom write further ahead; it cannot give stale data, and the wrong-byte
count agrees.

**Lead budget:** at guest IRQ k, Doom writes block k+2 while the card fetches
block k+1. So the lead is one block (128 bytes, 11.5 ms), less:
- the IRQ detection latency (about 1 ms, at most the 3 ms poll window);
- the guest's ISR latency;
- one tick for the bridge's copy (at most 1 ms).

So the copy must reach the host ring within about 8-9 ms of Doom's write,
and the bridge's position must not trail the card by more than about 100
bytes. The old bridge's trailing error grew with every merged IRQ and never
corrected (section 22). Mod 4096 it soon covered most of every block, so
most of what played was stale previous-lap audio. That fits "distorted" and
"slow": repeated 368 ms-old fragments. The IRQ rate (87/s) rules out a wrong
playback rate.

A one-block lag (the card plays guest byte p-128 at stream position p;
the guest still sees the card's position) adds 128 bytes of margin, about
20 ms against stalls, for 11.5 ms more latency. The lag cap was half a
block; it is now one block. The default stays 0.

**Design (b), the guest FIFO, is not recommended:**
- The bridge cannot see which bytes the guest wrote at an ack: it has no
  write hook on guest memory.
- Games that poll the 8237 count and mix up to it without using IRQs would
  break.
- It would cut the guest's 8237 view off from what plays.

The stream-position design is what a real SB + 8237 does. Its failure was
the position tracking, which is fixed directly.

**Calibration on the card:** the card offers no position readback. The IT8888
8237 window reads FFh, and SB 2.0 has no DMA identification command. The
block IRQ (mixer 82h bit 0) is the only position evidence, and with the
8-byte ring it marks the fetch point within 8 bytes. The bridge now logs, at
exit: "SB card IRQs against the bridge's clock: estimate minus block end
X to Y bytes; N seen late ...; M block ends found merged ...". In the sim,
this is -22 to +94 with no stall (two merges) and -34 to +116 with stalls.
The next card run gives the real numbers with no extra hardware test.

## 24. The guest-ahead drift: a second flaw in the stall fix, fixed; DOSBox-X rebuilt

**Cause:**
- A once-a-second sim log ("SIM position sample", in the trace) showed the
  guest's 8237 drifting slowly ahead of the card, to about -414 bytes, and
  never coming back. It was not a jump.
- The first stall fix kept the clock's estimate whenever a card IRQ was seen
  more than the 3 ms poll window after its block end. Once the estimate ran
  ahead of the card by more than that, every IRQ looked "late" and nothing
  pulled the estimate back.
- A second try bounded the position by the last mixer read with bit 0 clear.
  That failed too, because the guest's 2xEh ack can clear the bit of a block
  end the bridge never saw (during catch-up). The bound then left the bridge
  a block behind.

**Rule now (`ses_card_end`):**
- *Fresh IRQ*: since the last anchor the bridge ran every tick (no service
  gap over 2 ms) and made every poll. The card is at the block end nearest
  the clock's estimate, never before the next one. This snaps an estimate
  that ran ahead back to the card, and steps over a block end whose IRQ an
  ack cleared.
- *Unsure* (a service gap, a poll held back because the guest had not
  acknowledged, or the index not 82h): the card is at the estimate (never
  before the next block end), and every block end up to it is counted.

**Unit test `test_sb_ring_stall`:**
- Now tracks card minus guest 8237 continuously, and checks that the guest
  is never ahead (more than 64 bytes) and never behind by more than the
  stall + 2 blocks.
- Cases: card at -932 ppm, stalls of 0/15/30/37/100/250 ms, guest ISR
  0.3 ms after its IRQ, plus 0-4 ms and 0-9 ms jitter at 20/40 ms stalls.
  All pass: guest IRQs equal card block ends, 0 wrong bytes after the
  stalls, card minus guest from 0 to the stall length.
- Three limit cases are printed only: guest ISR up to 15 ms late (more than a
  block), and two with the card clock 20x worse. There the IRQs are rarely
  fresh and block ends come from time. The bridge before today failed these
  as well.

**Sim Doom timedemo (final bridge):**

| stall | guest IRQs / card block ends | wrong bytes | card minus guest 8237 |
|---|---|---|---|
| 0 | 13 030 / 13 031 | 217 | mean -27.1, -127..+49 |
| 20 ms | 13 037 / 13 039 | 1 064 | mean -26.8, -127..+217, none >= 256 |
| 40 ms | 13 164 / 13 165 | 590 | mean -26.8, -127..+333, 126 bytes >= 256 |
| 40 ms + `sb lag us=11520` | 13 164 / 13 165 | 638 | mean -153.8 (the lag's -128 shows, since the metric subtracts it) |

The remaining wrong bytes are the ones the card played during the stalls,
before the game could refill. No lag can cover those, so the lag is neutral
in the sim. It stays an option for a card A/B.

**Other changes:**
- `dev_sb.ps1 -Lag` passes `isa8888 sb lag us=11520`. The default is no
  delay, and the run line says which is in use.
- The exit-log wording is now "seen after a stall or a held poll".

**Build:** normal DOSBox-X (Release SDL2) exit 0 at 01:03:58. Its sources in
dosbox-x\src\hardware are byte-identical to the repo.

## 25. Doom on the card with the fixed bridge: sounds right (boot 23:50:20, runs 01:05 and 01:08)

| | `.\dev_sb.ps1` (no delay) | `.\dev_sb.ps1 -Lag` (11.5 ms) |
|---|---|---|
| Heard | "sounded great" | "also sound pretty good, couldn't tell a difference" |
| Play time (1Ch to DAh, real) | 153.2 s | 154.2 s |
| IRQs raised to the guest | 13 198 | 13 276 |
| Card IRQs seen / merged | 13 195 / 1 | 13 274 / 0 |
| Estimate minus block end | -19 to +33 bytes | -19 to +26 bytes |
| Seen after a stall or held poll | 1 766 | 2 096 |
| Bridge card writes during transfer | 0 (game 2) | 0 (game 2) |
| Slowest port access | 117 us | 131 us |
| Speed | 99 % | 99 % |
| Exit | DAh, stop IRQ 1.0 ms, finish | same |

**Reading:**
- The guest got one IRQ for every card block end the bridge saw, plus the
  merged one. The estimate stayed within -19 to +33 bytes of the card at
  every card IRQ: no drift. Only 1 merge in 153 s, against about 100 lost
  IRQs at 23:54. That run was on the same boot and the same Doom, with the
  old bridge.
- No difference was heard with the one-block delay. My recommendation is to
  leave the delay off (default) and keep `-Lag` for a machine that pauses
  DOSBox-X more.

**Small open point (not audible):** the card's block IRQs came at 86.15/s
and 86.08/s over these runs (13 198 in 153.2 s). That is about 0.7 % below
the 86.72/s that the tool's stage 7 session runs measured on the same boot
(11.5306 ms per block). 86.15 x 128 = 11 027 Hz, close to 11 025 Hz. My
guess, from the PicoGUS source: its time-constant fix-up maps A6h (11 111
Hz) to 11 025 Hz in some configuration or command order (Doom's sequence
differs from the tool's). That is a pitch difference of about 12 cents,
inaudible here. The bridge follows the card's IRQs, so no data is lost
either way.

## 26. AdLib (OPL) music on the card: design, firmware, tools (2026-12-13, code + fake + sim only)

**Window: none needed.** The PicoGUS SB build (picogus.cpp `handle_iow` /
`handle_ior`, polpo/picogus main) decodes OPL inside its own SB block:
- writes: SB base +0/+8 bank-1 address, +1/+9 bank-1 data, +2 bank-2
  address, +3 bank-2 data; everything else goes to `sbdsp_write`;
- reads: base +0/+8 OPL status, +2 bank-2 status; base +1/+3/+9 reads go to
  `sbdsp_read` (the DSP), so they must never be sent;
- the separate 388h block (`(port & 0x3fc) == oplBasePort`, default 388h,
  10-bit decode) is only reached when the SB block did not match.

So guest 388h-38Bh goes to real 8220h-8223h, inside the proven window
cfg60 = E4008220. cfg58/5C/60 stay as they are and cfg64 is not written.
`dev_sb_setup.ps1 -Opl` (cfg64 = E2008788) is no longer needed, and nothing
from this work depends on it. It stays in the script, unused and unproven.

About 8788 versus 8388 (the coordinator's question): with a 10-bit card
decode both alias to 388h on the card. But 8388 is inside the IT8888's own
DDMA registers (8380-83FF), and the bridge refuses any range that lands
there. 8788 was chosen for that reason. Re-pointing cfg5C would break the
layout that was proven as a set. Both questions are moot now.

**Firmware behaviour (read from source, not measured):**
- **Bus hold.** IOCHRDY is held only when the handler's first word to the
  IOW state machine is non-zero (`isa_io.pio`: `out X` / `jmp !X restart`,
  then `out null` stalls with IOCHRDY asserted until a second word).
  - OPL address writes release the bus at once: IO_END goes first, then the
    address is stored.
  - OPL data writes hold IOCHRDY (IO_WAIT) while the write is handled.
  - The default pg-sb build (DBOPL, the owner's `picogus-sb-dbopl3`) has
    `OPL_CMD_BUFFER=1`. A data write only queues `{addr, data}` into a
    256-entry ring for core 1. Timer registers (reg <= 4) are applied at once.
  - So the hold is short. It is shorter than a DSP or mixer write, which
    holds for the whole of `sbdsp_write`.
- **Queue overflow.** head and tail are `uint8_t` with no full check. More
  than 256 pending writes would silently overwrite old ones: wrong notes,
  not a bus problem. In the dbopl build, core 1 drains inside the emulator's
  buffer refill (from a source comment I did not verify).
- **Status (opl_pico.c).** The status read returns 06h | flags. Flags are
  recomputed at every read, only from enabled timers: timer 1 at 80 us per
  tick, timer 2 at 320 us. reg 4 = 80h disables both, and 60h is a no-op.
  The read has no side effects. The classic detection gives 06h, then C6h,
  which passes `& E0h`. The bank-2 status read returns FFh.
- **Speed.** `oplSpeedSensitive` (default false) would add a 1 us busy wait
  per data write while the bus is held.

**Is OPL during SB DMA safer or worse than the mixer write that wedged
(guess):**
- Address writes do not hold the bus at all.
- Data writes hold it for a queue push, much shorter than a mixer write.
- If the wedge needs a held IOW cycle to meet a DMA cycle, OPL makes the
  window smaller but not zero, and Doom sends about 200 data writes per
  second.
- If the wedge is something else, nothing here predicts it. Stage 7
  `opl=` measures exactly this.

**Doom's AdLib traffic (sim, timedemo demo1, 151 s, Doom 1.9 DMX, snd_musicdevice 2):**

| Item | Value |
|---|---|
| Register writes (address + data pairs) | 32 060, about 212/s |
| Writes while the SB was in a transfer | 99 % |
| Timer register writes | 22 (detection only) |
| Burst peak: data writes in one 1 ms slice | 74 |
| Burst peak: data writes in one 10 ms slice | 239 |
| 388h status reads | 772 794, about 24 per write, used as a delay |
| 389h reads | 189 426, also a delay |

**Bridge (core/isa8888_bridge.c, SB mode):**
- Guest 388h-38Bh writes go to the card (`raw_write`) and are counted:
  `sb_opl_writes`, and `sb_opl_writes_dma` while in a transfer.
- 389h/38Bh reads are answered FFh and never sent (`sb_opl_reads_local`).
- 388h status reads go to the card only while the game has an OPL timer
  running, tracked from its reg 4 writes. Otherwise the bridge answers 06h,
  which is what the firmware returns with both timers off
  (`sb_opl_status_local`). The option `sb opl status from card=true` sends
  them all.
  - In the sim this cut card reads from 772 794 to 522, and detection still
    worked.
- Rule 6 is unchanged: OPL writes are SB-window writes, so the guard read
  covers them.
- DOSBox-X now refuses SB port ranges outside 8220-822F. The SB default
  ports are now `220-22f` only (they used to add `388-38b:8788`).
- New exit log line: "AdLib (388h-38Bh to the card's OPL at base+0..3): N
  writes (M while the card was in a transfer), ...".

**Sim:** the sim card models the OPL like opl_pico.c (06h | timer flags,
timer 1/2) plus OPL write statistics. Each status read counts at least 4 us
of OPL time. Without that, a guest timing the 80 us timer with status reads
saw it never expire, and Doom found no AdLib. `sim\simrun.ps1 -Music` runs
Doom with music on the sim card.

The sim run with the final bridge:
- 13 149 guest IRQs for 13 157 card IRQs;
- 210 wrong bytes;
- position within -127..+222.

These match the music-off runs of section 25.

**Unit test:** `test_sb_opl` checks the routing to 8220-8223, the local
389h/38Bh and timers-off status reads, card reads while a timer runs, and
the counts during the ring. All tests pass, with 0 bridge writes during DMA.

**it8888ctl (sb-step-test):**
- **Stage 8:** reads the OPL status at 8220, then health. Then repeat=10
  rounds: the first half select register 01 only, the rest select plus
  data 00 (the test register, the usual init). Each round is followed by a
  status read and a health check.
- **Stage 9:** AdLib detection, with a card read after every write. It
  prints "OPL FOUND" or "NOT FOUND".
- **Stage 10:** key off on all 9 channels, then one note (channel 0, F-number
  241h block 4, about 438 Hz) for 2 s, then key off.
- **Stage 7 `mode=autoinit session=1 opl=N [oplhz=140] [oplread=0|1]`:** the
  session ring plus N OPL data writes per second in oplhz bursts.
  - The writes go to silent registers (A0h-A8h, all keys off first, card
    idle). `oplread=1` adds a status read after each.
  - It prints "opl: W OPL register writes ... in B bursts, L while the card
    was asking; ... longest OPL write X ms".
  - OPL writes are not counted in the "card writes while the card was
    asking" line (still expected: 1, DAh).
- **Fake dry runs:**
  - stage 8: 06h, 11 health OK;
  - stage 9: 06h, then C6h, OPL FOUND;
  - stage 10: 33 writes;
  - stage 7 session with opl=500, opl=500 oplread=1 and opl=2000 oplhz=100,
    20 s each: 10 000 / 10 000 / 40 000 writes, 1734 card IRQs, DAh = 1,
    health OK.

**dev_sb.ps1 -CardOpl:**
- isa8888 ports=220-22f,388-38b:8220 and DOSBox-X's OPL off.
- Doom DOOMSBM.CFG with snd_musicdevice 2.
- Refused together with -Music or -Emulated.
- Parse check: 0 errors. Not run: the script runs `it8888ctl aspm`.

**Builds (compile only):**
- the normal DOSBox-X Release SDL2, 01:49:42;
- the sim-only build;
- it8888ctl_dev.exe and it8888ctl_fake.exe.

The 7 bridge sources in dosbox-x are byte-identical to this repo's.

**If OPL during DMA wedges (proposals, not built; guesses):**
- Queueing OPL writes and sending them right after a card block-end IRQ
  does not avoid DMA: the card asks for a byte every 90 us all the time.
  It only batches them.
- What would help, if the wedge is a held IOW cycle meeting DDMA:
  - fewer held cycles. The data writes are the only held ones, and
    coalescing repeated writes of the same value to one register is cheap
    in the bridge;
  - or a firmware build with OPL at 388h only and without IOCHRDY hold for
    data writes, which the queue would make safe.
- cfg54 bit 31 (DDMA-concurrent) and cfg50 bit 1 (delayed transaction for
  PIO) are the chip's controls for PIO during DDMA. Turning DDMA-concurrent
  off gave a BSOD before (DDMA_LOCK_INVESTIGATION.md, C), so it is not a
  candidate. Delayed transaction is untested with DDMA. I would not change
  either.

## 27. OPL on the card, first hardware runs (boot 23:50:20, 01:53)

**Results:** all four ran clean and "all sounded okay".

| Run | Result |
|---|---|
| `sb-step-test 8` | status 8220 = 00; 10 rounds of select, or select + data, each followed by health OK |
| `sb-step-test 9` | before 00, after timer 1 C0: OPL FOUND |
| `sb-step-test 10` | the note played; 33 writes; longest OPL access 0.055 ms |
| `sb-step-test 7 mode=autoinit session=1 bytes=128 seconds=10 opl=200` | 2000 OPL writes, all while the card was asking |

Details of the stage 7 run:
- 867 card IRQs, 0 timed block ends;
- block period 11.5298 ms;
- card writes while asking: 1 (DAh);
- longest OPL write 0.043 ms;
- health OK.

So OPL writes during SB DMA: 0 wedges in 2000 writes. That is far short of
the 1-in-10-30k rate that mixer index writes had, so the longer runs below
are still needed.

**The status is 00h, not 06h.** The owner's `picogus-sb-dbopl3` answers like
an OPL3. The bridge no longer assumes 06h. The first 388h read goes to the
card, and its low bits become the bridge's answer while no timer runs.
Unit tests pass. DOSBox-X has been rebuilt (01:55:06) and so has the
sim-only build.

**Next:**
1. `seconds=60 opl=500`, then `seconds=300 opl=500`, then `seconds=300 opl=2000`.
2. Then `dev_sb.ps1 -CardOpl`.

## 28. Card writes during SB DMA: every wedge so far, new tests, OPL write skipping

**The 02:09:53 run (sb-step-7-20261213-020953.log):** `session=1 bytes=128
seconds=300 opl=500` stopped at 39.6 s with `SLOW: write 8220 = A5 took
43.4 ms`.
- It had done 19 733 OPL register writes, all while the card was asking.
- The earlier runs on the same boot were clean: 2 000 writes (opl=200,
  10 s) and 29 996 (opl=500, 60 s).
- So the count is 1 wedge in about 51 700 register writes, which is about
  103 000 bus writes.

### Wedges of plain card I/O while the card was asking (no config cycle involved)

| When (log) | Slow access | Before it (from the trace) | Card writes in the run before it | Block, and last card IRQ seen |
|---|---|---|---|---|
| 21:50 Doom bridge run (section 18) | 44-49 ms; which access is an inference: most likely the mixer index write 8224 = 82 | not traced (no trace in that build) | about 19 256 index writes | Doom blocks (~154 bytes); IRQ timing unknown |
| 23:33 `irqtime=1` (sb-step-7-20261212-233338.log) | `write 8224 = 82`, 40.5 ms | read 8225 -> 70 1 ms before; the pattern was write 8224, read 8225 every 1 ms | 8 118 index writes | 2048-byte blocks (184.5 ms); IRQ seen 6.0 ms before |
| 02:09:53 `session=1 opl=500` (sb-step-7-20261213-020953.log) | `write 8220 = A5` (OPL register select), 43.4 ms | write 8221 = E4 (OPL data) 8 us before; read 8225 -> 70 1.0 ms before | 19 733 OPL pairs (39 466 writes) | 128-byte blocks (11.53 ms); IRQ seen 12.04 ms before |

Runs that survived, for the rate:
- 21:17 `irqtime=1`: 29 987 index writes;
- 01:53 opl=200: 2 000 pairs;
- 02:08 opl=500: 29 996 pairs.

The 300 s DMA runs with no card write during the transfer were all clean
(several boots, sections 20-21). Every DMA run with read-only polls was also
clean (section 21).

**Evidence:**
- Every slow access during DMA has been a card **write**, or very likely
  one at 21:50.
- No read has ever gone slow during DMA. Every run with read-only polls
  (sections 21, 22 and 25, and the session runs) did many thousands of 8225
  and 822E reads each while the card was asking.
- The rate is about 1 per 10 000-100 000 writes.
- The register-select write 8220, which the firmware releases at once
  (IO_END before any work), wedged. So holding IOCHRDY for the length of
  the handler is not needed for a wedge. The data write before it did hold
  it, briefly, for the queue push.

**Timing within the block (02:09:53; a deduction, not measured):**
- The previous card IRQ was seen at -12.04 ms. The real block end came at
  most 1 ms before that, because polls are 1 ms apart.
- With a measured period of 11.531 ms, the next block end fell between
  -1.5 and -0.5 ms. The poll at -1.02 ms still read 70h, so it was most
  likely between -1.0 and -0.5 ms.
- So the slow write, and the data write 8 us before it, came 0.5-1.0 ms
  after a block end. That is, near the end of the block's first byte times:
  at 90 us per byte, the 6th to 11th byte of the new block.

At 23:33 the slow write came 6-7 ms after a block end, out of a 184 ms
block.

**A guess, not evidence:** both events fall early in a block, at 4-9 % and
3-4 % of the block. If writes were spread evenly over the block, the chance
of both landing that early is about 0.3 %. That is a weak hint from two
events. The 21:50 event has no timing at all.

A firmware mechanism that could fit, also a guess:
- At a block end the PicoGUS core takes the IRQ path: it raises IRQ 5 and
  starts the next block.
- If core 0 is busy then, the IOW state machine may get its decision late
  (`out X` after the bus cycle has ended), and IOCHRDY then lands on a later
  cycle.
- I have not read the firmware's DMA or IRQ path closely enough to support
  this.

**The coordinator's guess (labelled so):** an I/O write cycle that collides
with a DDMA cycle on the IT8888.
- It fits "writes yes, reads never".
- It does not by itself explain the early-in-block hint.
- The new tests separate these.

### New tool tests (dry-run on the fake: all clean)

- **`sb-step-test 11 [opl=500] [oplhz=140] [seconds=300]`:** the same OPL
  bursts with NO DMA at all (the channel is never armed, and the card never
  asks).
  - Ends: "opl: N OPL register writes ... no DMA; ... status 00", health OK.
  - If stage 11 wedges, DMA is not needed and the guesses above are wrong.
- **`oplread=2`** (stage 7 and 11): a status read of 8220 between the
  select and the data write, and after each pair, so writes are never back
  to back.
- **`wgap=us`** (stage 7 and 11): spin that long between the select and the
  data write.
- **`oplwin=lo-hi`** (stage 7 session=1 only): bursts only lo..hi ms after
  the last card IRQ seen, at the same rate (larger bursts). For example,
  `oplwin=3-8` keeps writes away from the first 3 ms and the last 3.5 ms of
  each 11.5 ms block.
- Every SLOW line in a session now also prints the time since the last card
  IRQ seen ("SLOW: the write started X ms after the last card IRQ").

### Mitigations, ranked

1. **Fewer OPL writes (built, on by default).** The bridge skips data writes
   of the value a register already holds, and register selects the card
   already has: a select is sent only just before a data write that needs
   it.
   - Timer registers 2-4 and test register 1 always go.
   - A rewrite of the same value cannot change an OPL. A key-on needs a 0 to
     1 change of bit 5 in B0h-B8h, so a repeat does not retrigger it.
   - This only lowers the number of chances per second. It is harmless.
   - DOSBox-X option `sb opl all writes=true` turns it off.
   - Unit test `test_sb_opl`: a repeated value is not sent, the select is
     held back, and timer register 4 is always sent.
   - The effect on Doom's write rate in the sim: pending (no sim runs until
     the coordinator says the person is not testing).
2. **Write only in a safe part of the block, if a timing pattern is real.**
   The bridge knows the card's block ends (mixer 82h polls). It can queue
   OPL writes and send them in a chosen window (for example 3-8 ms after the
   block end), at a cost of up to about 8 ms of music latency, which cannot
   be heard.
   - Worth building only if `oplwin=3-8` survives far more writes than the
     plain runs (for example 300 s at opl=2000, which is 600 000 writes).
3. **No card writes during DMA for music at all.** Send OPL only while the
   SB is idle (Doom stops the SB between sound effects), and keep the rest
   for later.
   - This loses or delays music while sound effects play. It is not usable
     for Doom, where effects overlap almost all the time.
4. **Firmware side (not ours to change now):**
   - The OPL also decodes at 388h in its own block. That does not change
     the bus.
   - A card build that answers OPL data writes without IOCHRDY at all would
     only help if holding the bus mattered, and the 02:09 wedge (on a select
     write) says it may not.
5. **Chip settings:** DDMA-concurrent (cfg54 bit 31) and delayed
   transaction for PIO (cfg50 bit 1) are the controls the datasheet ties to
   PIO during DDMA. Turning DDMA-concurrent off gave a BSOD (DDMA_LOCK_
   INVESTIGATION.md, C). Not proposed.

### Builds (compile only, plus the fake)
- The normal DOSBox-X at 02:18:26 and the sim-only build;
- it8888ctl_dev.exe and it8888ctl_fake.exe.

The bridge sources in dosbox-x are identical to this repo's. Unit tests all
pass, with 0 bridge writes during DMA.

## 29. Cold boot 04:45:58: OPL writes need DMA to wedge; the block position does not matter

**Runs (logs in it8888vdma_win10_predosbox):**
- `sb-step-test 11 opl=2000 seconds=300 cardoff=1`
  (sb-step-11-20261213-045849.log):
  - 600 000 OPL register writes (1.2 M bus writes) with NO DMA: clean;
  - longest OPL write 1.764 ms; status 00; health OK.
- `sb-step-test 7 mode=autoinit session=1 bytes=128 seconds=300 opl=2000
  oplwin=3-8` (sb-step-7-20261213-050555.log): `SLOW: write 8220 = A5 took
  47.5 ms` at 55.5 s.
  - That was after 110 732 OPL pairs, all inside the window and all while
    the card was asking.
  - The write started 7.076 ms after the last card IRQ was seen, so 7-8 ms
    into an 11.53 ms block.
  - The data write 8221 = 17 came 7 us before it.

**Evidence:**
- **A card write needs DMA to wedge:**
  - 0 wedges in 1.2 M bus writes with the card idle;
  - 3 OPL wedges, about 1 in 80 000 register writes, while it was asking
    (2 000 + 29 996 + 19 733 clean or wedged on the warm boot, 110 732 on
    this one).
- **The position in the block does not matter:** this wedge came mid-block,
  inside the 3-8 ms window. The early-in-block hint of section 28 is
  refuted.
- Both OPL wedges were the register-select write 8220 = A5, 6-8 us after a
  data write to A4h. With 9 registers cycling and select or data each half
  the writes, that is a 1-in-18 coincidence or a hint. The mixer wedge at
  23:33 was a write 1 ms after a read, not back to back.

**Guesses (labelled):**
- The coordinator's collision guess (an I/O write meeting a DDMA cycle)
  fits everything so far.
- A card-side version of it: during a DDMA cycle the card misreads or misses
  part of a CPU write, and its IOW state machine is left holding IOCHRDY.
  The ISA cycle then never ends, the IT8888 retries every PCI cycle, and
  only a power-off clears the card. That matches "power off before the next
  run". Nothing here tells the two versions apart.

**What it means for Doom music on the card:** Doom sends about 212 register
writes per second during sound effects. At about 1 in 80 000 that is one
wedge every 6 minutes or so, before skipping repeats. That is not usable as
is. Skipping repeated values lowers the rate, but by how much is still
unmeasured: the sim run waits for the coordinator's go. It cannot reach
zero.

**Next tests (proposed):**
- `oplread=2`: no OPL write right after another write. This is cheap. The
  mixer wedge says it will probably not help, but both OPL wedges were back
  to back.

**Ways to get music without card writes during DMA:**
- AdLib music on DOSBox-X's own OPL, played by the PC's own audio output,
  with only the SB on the card. That means mixer on and OPL only (sbtype
  none, PC speaker off). Sound effects come from the PicoGUS and music from
  the PC. It is a small change to dev_sb.ps1, needs no card change, and has
  no wedge risk.
- GUS mode, which already plays Doom music and effects from the card.
  Its DMA is only for sample uploads, not continuous playback.

## 30. Reads against writes during DMA, the read-only soak, OPL write skipping, and options (code, fake and sim only)

### Every card access while the card was asking (all logs I have)

**Reads (no wedge):**

| Run | Reads during DMA |
|---|---|
| tool 21:17 ring (82h polls) | 29 987 |
| tool 23:33 irqtime (8225 reads, the wedge was a write) | 8 118 |
| tool 23:52 ring | 29 978 |
| tool 23:53:22, 23:53:32, 23:54:07 session (polls + 822E acks) | 2 366 + 11 915 + 2 357 |
| tool 01:53, 02:08, 02:09:53, 05:05 session (polls + acks) | 3 924 + 23 562 + 15 587 + 21 801 |
| DOSBox-X Doom 21:54, 23:57, 01:07, 01:10 (all port reads; a few hundred are before the first DMA) | 32 781 + 44 082 + 50 050 + 50 791 |
| **Total** | **about 327 000, 0 wedges** |

**Bus writes:**

| Run | Writes during DMA | Wedge |
|---|---|---|
| Doom 21:50 (mixer index writes) | about 19 256 | yes (inferred access) |
| tool 21:17 (index writes) | 29 987 | no |
| tool 23:33 (index writes) | 8 118 | yes |
| tool 01:53 opl=200 | 4 000 | no |
| tool 02:08 opl=500 | 59 992 | no |
| tool 02:09:53 opl=500 | 39 466 | yes |
| tool 05:05 opl=2000 oplwin | 221 464 | yes |
| Doom 23:57 and 01:07 (the game's own) | 4 | no |
| **Total** | **about 382 000, 4 wedges** | |

The coordinator's numbers are right. The GUS runs are left out: their DDMA
is short uploads, not continuous playback.

**How strong "reads never wedge" is (a calculation, not a test):**
- If a read wedged as often as a write over all writes (4 in 382 000),
  327 000 reads would give 3.4 wedges, and 0 has a chance of about 3 %.
- The rate is not uniform, though:
  - index writes: 2 in about 57 000;
  - OPL writes: 2 in about 325 000.
- Against the OPL rate, 327 000 reads would give 2.0 wedges, and 0 has a
  chance of about 13 %.
- So the claim is only weakly supported: p is between 0.03 and 0.13.
- **A soak of 1 000 000 reads during DMA settles it:** at the OPL write rate
  it would expect about 6 wedges, so seeing none has a chance of about
  0.2 %.

### Tool: `oplreadonly=N` (built, fake dry run only)

- `sb-step-test 7 mode=autoinit session=1 bytes=128 seconds=300
  oplreadonly=4000` does N reads of base+0 (OPL status, 8220) a second, in
  the same oplhz= bursts.
- It makes no OPL write at all, and skips the key-off.
- It keeps the same SLOW trace and stop, oplwin=, and the "card writes while
  the card was asking" check, which must still be 1 (DAh).
- The summary line reads "oplreadonly: R status reads of 8220 in B bursts
  while the card was asking ... longest read".
- oplreadonly allows up to 20 000 reads a second. It is refused together
  with opl=, oplread= or wgap=, and outside a session (stage 7) or
  stage 11.
- 4000/s for 300 s is 1.2 M reads.
- Fake dry run, 20 s at 4000/s: 80 000 reads, 2 800 bursts, 0 late, card
  writes during the ring 1 (DAh), health OK, "no freeze".
- Builds of it8888ctl_dev and the fake: exit 0.

### Sim: Doom timedemo demo1 with AdLib music, skipping on and off

`simrun.ps1 -Music` (skipping on) against `-Music -OplAllWrites` (new switch,
"sb opl all writes" true), 155 s each:

| | Guest OPL writes | Writes that reached the card | Card writes per second | Most data writes in 1 ms / 10 ms |
|---|---|---|---|---|
| all writes | 64 120 | 64 120 | about 425 | 77 / 245 |
| skip repeats | 64 120 | 44 365 (9 860 repeated values, 9 895 selects not sent) | about 294 | 52 / 239 |

- Skipping cuts card writes by 31 %.
- Both runs had 13 149 guest IRQs and the AdLib was detected and played.
- Reading the run with the OPL wedge rate (about 1 in 160 000 bus writes):
  - all writes: a wedge about every 6 minutes;
  - skipping: about every 9 minutes.
- So skipping alone does not make card OPL usable during SB playback.

### (a) A DDMA byte on the IT8888, and why a write could deadlock where a read does not

**Facts from the repo and the PicoGUS source:**
- The PicoGUS asks for each byte with DRQ; the firmware chains a one-byte
  request whenever its sample ring has room.
- The IT8888 runs the 8237 side (DDMA channel registers at 839x). For a
  playback byte it must get the byte from host memory as a PCI bus master:
  - a memory read upstream through the IT8893 and the root port, which is
    non-posted and waits for a completion;
  - then it drives an ISA DMA cycle: DACK1 and IOW# together, with AEN
    high.
- A CPU write to 8220 goes the other way: the root port, then the IT8893,
  then a PCI I/O write on bus 3, which the IT8888 claims and turns into an
  ISA IOW# cycle.
- PCI I/O writes are non-posted. The CPU instruction does not return until
  the write completes, so software cannot time it out; only the root port's
  completion timeout ends it (about 40-50 ms here, read as FFFFFFFF).

**Guesses, in order of how well they fit:**
1. **Card side: an IOCHRDY hold leaks.**
   - The PicoGUS IOW state machine holds IOCHRDY on an OPL data write until
     the handler's second put.
   - Both OPL wedges were the select write right after a data write, 6-8 us
     later. That fits a lost or late second put, which leaves IOCHRDY low.
     The next cycle, the select, then never ends.
   - DMA could matter because the DMA IRQ (sbdsp_dma_isr) runs at the
     highest IRQ priority, and the PIO's RX FIFO and the IO handler compete
     with it.
   - The 23:33 index-write wedge followed a read, not a data write, so this
     does not explain everything.
2. **Bridge side, an ordering deadlock:**
   - The IT8888 is waiting, as a master, on its upstream memory read. At the
     same time it is the target of the downstream I/O write.
   - If the IT8888 cannot accept the write while its own read is pending,
     and the IT8893 will not return the read completion while its
     downstream write is outstanding, neither side moves.
   - A read does not deadlock in this picture only if the IT8888 handles a
     target read differently from a target write. For example, it may post
     ISA I/O writes into a buffer and start the next ISA cycle, the DMA one,
     on top of them. Reads cannot be posted, so they wait for the ISA bus.
     That is a guess: the IT8888 datasheet notes in the repo do not say
     whether it posts I/O writes.
3. **The card misreads a DMA cycle as an I/O write.** If its decode does not
   qualify on AEN or DACK while a CPU write is in flight, this would happen.
   This is the weakest of the three: 300 s of DMA alone is always clean.

**What would tell them apart (proposals, no hardware):**
- oplread=2, so a read sits between every two writes: if a read then goes
  slow after a data write, guess 1 is likely.
- The oplreadonly soak: if 1 M reads stay clean, reads really are safe,
  which fits guesses 1 and 2.

### (b) Recovering a wedge without a power-off (analysis only)

**What the history shows:**
- The 22:17 crash rebooted the PC without a wall power-off (the card kept
  power), and after the 22:18:22 boot the card worked normally. The clean
  300 s run at 23:28 and the 23:33 run, which wedged only after 8 118
  writes, both came on that boot. The card had been wedged since 21:54.
- So a platform reset was enough once. That reset is PERST# to the IT8893,
  then PCI RST# to the IT8888, then RESETDRV on the ISA bus.
- **The wedge sits in state that a bus reset clears, not only in state
  that needs the card powered down.** This is from one event, so treat it
  as a hint.
- Nothing in the repo or docs has tried a secondary bus reset, link
  disable or retrain:
  - it8888ctl only reads and prints the IT8893 bridge control register,
    and flags SBR if it is set;
  - no script writes it.

**What a software reset would need (design only, not to be built without
review):**
- After the SLOW access returns, set Secondary Bus Reset (bridge control
  3Eh bit 6) on the root port 0:28.3 for at least 1 ms, then clear it and
  wait at least 100 ms for the link.
- That resets the IT8893 and IT8888 below it. Then restore:
  - the IT8893's config (bus numbers, I/O window, command);
  - the IT8888's init (cfg04, 40h-60h windows, DDMA bases);
  - the card setup.
- The driver already does that restore at start, so a reset is roughly a
  driver re-init.

**Risks (guesses):**
- Windows owns the root port, and an SBR behind its back may raise a
  surprise-down or AER error, which can bugcheck.
- A user-mode write of the root port's config is not possible without the
  driver.
- If the IT8893 is still holding a request at that moment, the reset might
  hang the CPU instead.
- Disable and enable in Device Manager does not reset the link.

**A safer first step (a proposal):** an opt-in it8888ctl verb that, after a
wedge, only reads the root port and IT8893 status, set to run after a warm
`shutdown /r`. That would confirm that a warm restart alone clears it.
Owners of the hardware decide.

### (c) Mixing DOSBox-X's OPL into the PCM stream the card already plays

**Facts:**
- The bridge already runs one auto-init session for the whole game, at a
  fixed rate set by the bridge (Doom: about 11 111 Hz, 128-byte blocks).
- It feeds the guest's DMA bytes into a host ring ahead of the card,
  "refill 445 bytes ahead".
- The card's reads (82h polls, 822E acks) are the only card accesses
  during the session.
- The PicoGUS OPL is itself a software emulator (dbopl), so DOSBox-X's OPL
  is no less authentic.

**Design (sketch):**
- DOSBox-X's own OPL is on (the guest sees it at 388h as usual). Nothing at
  388h goes to the card.
- The bridge takes the OPL channel's output instead of sending it to SDL:
  - it resamples it to the session rate;
  - converts it to unsigned 8-bit mono;
  - adds it to the guest's bytes as they enter the ring, around 80h, with
    clamping;
  - when the guest is not playing an effect, the ring gets OPL alone
    rather than silence.
- **Rate and format:** SB 2.0 is 8-bit mono only. Auto-init 1Ch works up to
  about 22 kHz. High speed 90h exists on the PicoGUS (the same code path,
  and no rate clamp in the source), but the bridge would have to stop
  following the guest's rate to use it.
- At Doom's 11 kHz the music is muffled and has 8-bit hiss (a judgement
  guess). Running the session at 22 050 Hz and resampling the guest's
  11 kHz effects up gives better music. Either is a bridge choice.
- **Latency:** the ring lead, about 40 ms at 11 kHz, plus the mixer's
  block.
- **Drift:** the card's block period was measured at 11.531 ms against
  11.520 ms (+0.1 %). The OPL source must follow the card's consumption, not
  the host clock: render OPL samples on demand at refill, or drop and repeat
  samples.
- No card writes during DMA, so there is no wedge exposure. It keeps
  everything already proven.

**Effort (a guess):**
- 11 kHz, mixing at refill: about 1-2 days. That covers rendering the OPL
  in the bridge's refill path, the 8-bit mix, the sim checks (the sim
  compares bytes with guest memory today, so that check needs a "mixed"
  mode) and unit tests.
- 22 kHz with guest resampling: about 3 days more.

**A simpler stopgap:** DOSBox-X's OPL out of the PC's own speakers and only
the SB on the card. That is a dev_sb.ps1 option, about an hour of work,
also with no card writes. The music then comes from the PC, not the card.

### (d) PicoGUS firmware: fetch bytes in bursts so DMA-free gaps exist (from the source)

**Facts (polpo/picogus main, sbdsp.cpp, isa_dma.pio):**
- Playback DMA is pulled by the playback side. sbdsp_generate_sample pops
  decoded samples from a ring.
- The DMA ISR (sbdsp_dma_isr, highest IRQ priority) chains the next request
  as soon as the ring has room. For 8-bit mono a request is one byte, so in
  steady state there is one DMA cycle per sample, spread evenly. That is
  why oplwin found no quiet part of the block.
- The PIO program dma_write_multi already does N transfers per request with
  DRQ held (written for WSS).
- The block-end IRQ is raised when the last byte is fetched, not when it is
  played.
- The ring indices are uint8_t, so the ring holds at most 255 samples.

**Change (feasible, small):** chain the next request only when the ring
has room for, say, 64 or 128 samples, and then request that many bytes back
to back.
- The changes are in sbdsp_dma_isr and sbdsp_generate_sample ("restart DMA
  chain"), plus the reset and cancel paths.
- At 11 kHz, 128 samples are 11.5 ms of DMA-free time per burst.
- The IT8888 would fetch the burst at a few us per byte (a guess: one PCI
  read each), so it is busy for well under 1 ms per burst.
- The bridge already knows the card's block timing from the polls. It could
  then send card writes, such as OPL, only in the gap: wait about 1 ms
  after a burst.

**Risks (guesses):**
- Single mode with DRQ held may give back-to-back cycles or may not; the
  8237 releases between bytes in single mode, but DRQ held simply
  re-requests at once. To be tested.
- If the wedge is a card-side IOCHRDY leak (guess 1 in (a)) and not a
  collision, gaps may not help.
- It needs a firmware build and flash on the owner's custom
  picogus-sb-dbopl3.

**Effort (a guess):** half a day of firmware code. Testing is the big part,
because it needs the wedge rate again: about 300 k writes per answer.

### Ranked recommendation

1. **(c) Mix DOSBox-X's OPL into the ring:** no card writes during DMA, no
   firmware change, 1-2 days, and the sim can check it. For hearing music
   now, use the PC-speakers stopgap (about an hour).
2. **The oplreadonly soak (1.2 M reads, 300 s), when hardware time allows:**
   if reads are proven safe, every design that only reads during DMA,
   which is the current one, is on firm ground.
3. **oplread=2:** cheap, and it tells guess 1 (IOCHRDY leak) from guess 2
   in (a).
4. **(d) Firmware burst fetch:** only if card OPL or other writes during
   playback are really wanted. It needs the cause known first, from 3.
5. **(b) Software recovery by SBR:** last. It is risky on Windows. A warm
   restart may already be enough; that can be checked without new code.

Card OPL with skipping stays in the code (default ports are 220-22f only,
and AdLib to the card is opt-in), but it should not be used for play.

## 31. Does a plain restart clear a wedge? Evidence, the `alive` check, warm=1, setup gate (code and fake only)

### Every wedge followed by a restart, from the logs and the event log

The event log cannot tell a restart from a power-off here:
- every unclean boot on 12-12 has Kernel-Power 41 with BugcheckCode 0,
  PowerButtonTimestamp 0 and no long press;
- there is no crash dump and no BugCheck 1001 event for 12-12;
- AutoReboot is 1.

So the only source for what the person did is what they said.

| Boot | Before it | Restart or power-off | First bridge access, and result |
|---|---|---|---|
| **22:18:22** | 21:50 Doom bridge run: a 44-49 ms card access (port access slowest 49 264 us). Then, at about 22:16:45, my mis-launched DOSBox-X opened the driver; its trace stops before the IT8888 setup reads, and the PC froze. | **Restart without power-off.** The person: "it froze and bsod" (22:22), and to my question whether they had powered off: "no i didn't ... i think it said clock watchdog" (22:24). The boot came about 90 s after the launch, which fits an automatic restart after the BSOD. | The driver's own start at boot (below). Then 23:27:43 dev_sb_setup: all fast. 23:28:08 stage 4: clean. 23:28:13 stage 7 for 300 s: clean. 23:33: a new wedge only after 8 118 index writes during DMA. |
| 16:29:08 | 16:28 freeze in a preflight (about 22 chained config cycles) after a stage 7 run | **Not recorded** (event 41 only). The boot came 56 s after the freeze, POST included, which is short for a 30 s power-off. | 16:58:59 dev_sb_setup (init, bridge-iowin, cfg writes): all worked. 16:59:47 stage 7 **froze inside its first DDMA_ARM**, the first DDMA-window access of the boot (section 9). |
| 17:00:57 | the 16:59:47 freeze | power-off: the person said the PC was fully without power | stage 4 played; then the health read took 44 ms. That is a new event after that boot's own DMA run, not a carry-over. |
| 19:20:45, 19:47:11, 20:25:10 | freezes or slow reads (sections 13-16) | not recorded | first probes fast each time; later events came after new card I/O |
| 21:11:54 | 20:43 ring gate slow | "full power-on" (section 17) | all passed |
| 23:50:20, 04:45:58 | wedges at 23:33 and 02:09 | power-off (said; 04:45 is a clean power shutdown, event 1074) | clean |

**Evidence:**
- One restart without power-off, 22:18, was followed by normal operation:
  config, card I/O, single-cycle DMA and 300 s of auto-init DMA.
- That the bridge was wedged right before it is an inference, not a timed
  read. A 44-49 ms access ended the 21:50 run, and the next driver use froze
  the PC at its first config access. That is strong, but no read measured
  it.
- 69 minutes passed between that boot and the first card access, so "it
  cleared with time" cannot be ruled out. Section 12 only shows the state
  lasting at least 10 s.
- 16:29 is the possible counter-case: config cycles worked after the
  restart, but the first DDMA access froze. Whether the card had power in
  between is unknown.

**Guesses:**
- The card is not reset by a PC restart: PicoGUS v4.1.1 has no ISA RESET
  DRV input (section 9). The IT8893 and IT8888 are reset, by PERST# and
  PCI RST#.
- So at 22:18 the stuck part was most likely in the bridge chips, not the
  card. That weakens my guess in section 30 that the card keeps IOCHRDY
  held, unless the card's state machine let go by itself in the 69 minutes.
- At 16:29 the card may still have held DREQ1 or been mid auto-init, and
  that, not the bridge, may be what froze the first DDMA access.

### What touches the bridge on a normal boot, before the person runs anything

- **The firmware (BIOS) enumerates PCI** and reads bus 3 config before
  Windows starts. Nothing in this repo can change or gate that.
- **The it8888vdma driver at device start (EvtPrepareHardware, every boot)
  does:**
  - reads of 00h, 02h and 08h;
  - RefreshDdmaBases, which reads 40h, 44h, 48h and 4Ch;
  - EnableCommandBits, a read and a write of 04h.
  - Each goes through the driver path with "config read before config
    access" on, so about 16 config cycles in a row, untimed. There is no
    card I/O and no DDMA.
- If a wedge survived the restart, this chain would be where it bites: 16
  cycles of 40-50 ms each. The 16:28 and 22:17 freezes were chains like
  that, so the boot could hang or show a BSOD (a guess).
- It cannot be gated without a driver change: a kernel config read cannot
  be timed out either.
- At 22:18 the boot went through, and a platform reset resets the IT8893 by
  design. So I expect it is fine; that is a guess.
- **Opening the device does nothing on the bus:** the driver has no
  file-create callback.

**dev_sb_setup.ps1 before this change had no timed gate.** Its init does:
- command bits;
- six config writes, each with a settle read;
- RefreshDdmaBases;
- two bridge-iowin;
- two cfgwrite.

That is about 30 config cycles in a row, which on a wedged bridge is the
chain that froze the PC. **New:** setup now first runs `it8888ctl_dev.exe
alive`.
- On anything but exit 0 it stops, writes no setup marker, and says to power
  off.
- If the SB card-state marker (sb-card-dirty.txt) is present, it prints
  which first run to use: `sb-step-test 2 warm=1` after a restart,
  `cardoff=1` after a power-off.

### `it8888ctl_dev.exe alive` (built; fake only)

- It does only raw config reads of the IT8888's 00h: one GetBusData each,
  with no settle read, no card I/O, no DDMA and no write. That is at most 3,
  and read 2 or 3 only if the read before was fast.
- **ALIVE** (exit 0) needs a read under 20 ms returning 1283:8888. A fast
  FFFFFFFF on read 1, the known lost first cycle after card I/O, allows one
  more read.
- A read of 20 ms or more, a refusal, or no good value in 3 reads gives
  **STILL WEDGED** (exit 3), and it stops at once: "run nothing else; power
  off at the wall for 30 s".
- The timer is initialised in the command itself. A bad timer counts as
  slow, never as fast. The first build printed "nan ms", and NaN >= 20 is
  false, so a slow read would have passed; that is fixed.
- **Fake dry runs:**
  - healthy: `read 1: 00h = 88881283 in 0.000 ms`, ALIVE, exit 0;
  - with the new `IT8888_FAKE_WEDGED=1` (each config read sleeps 45 ms
    and returns all ones): `read 1: 00h = FFFFFFFF in 46.474 ms`, STILL
    WEDGED, exit 3, and no second read.

### Card state after a restart, and `warm=1`

- The card keeps power through a restart, so it may still be in auto-init
  with DREQ1 held.
- A written but unprocessed DSP byte also survives a DSP reset (section 14),
  so the first reset may answer something other than AAh.
- The DSP and mixer settings are those of the wedged run.
- cardoff=1 means "the card has been without power", which is false after a
  restart. So there is a new **`sb-step-test 2 warm=1`**:
  - It is allowed only with stage 2, which is DSP reset and version, with
    no DMA. It is refused together with cardoff=1.
  - It replaces the card-state marker with its own. The marker is removed
    only if stage 2 ends clean, and stage 2's health check runs as usual.
  - It logs that the card kept power and that the next DMA stage should be
    stage 4.
  - Without either flag, the marker refusal now also names the restart path.
- **Fake dry runs:**
  - stage 4 warm=1: refused, exit 2;
  - stage 2 with no flag: refused, exit 1;
  - warm=1 cardoff=1: refused, exit 2;
  - stage 2 warm=1: DSP 2.01, health OK, marker removed.
- **Stage 4 after that is the risky step,** the 16:59 analogue: the first
  DDMA-window access with the card possibly still asking. Single-cycle mode
  means any held request is served once from the tool's own buffer.
- Builds of it8888ctl_dev and the fake: exit 0. dev_sb_setup.ps1: parse 0
  errors. I did not run it, not even -DryRun.

### Proposed procedure after the next wedge (for the coordinator's review)

1. When a run reports SLOW, close everything and **restart** Windows (Start,
   Restart, or `shutdown /r /t 0`). Do not power off. Note that a restart
   was used.
2. If the boot hangs or shows a BSOD, that is the answer "no": power off at
   the wall for 30 s.
3. `.\dev_sb_setup.ps1`. Expected first lines:
   ```
   > it8888ctl_dev.exe alive
       alive: this boot started about <time>; up to 3 raw config reads of the IT8888 00h, nothing else
       alive: read 1: 00h = 88881283 in 0.0xx ms
       ALIVE: the IT8888 answers config reads at normal speed (this says nothing about the card)
   Card-state marker present: ...
   ```
   Then the usual setup lines, ending "end: SB setup done".
   - STILL WEDGED (`read 1 took 4x ms`): setup stops by itself. That is the
     answer "no". Power off at the wall for 30 s and do the usual cold boot
     (cardoff=1).
4. `dma-alloc-low 65536` as usual.
5. `sb-step-test 2 warm=1`. Expected: "warm=1 says the PC restarted but the
   card kept power", DSP reset AA, "DSP version 2.01", health OK, "end:
   stage 2 done, no freeze".
   - If the reset answer is not AA, or anything is SLOW: stop and power
     off.
6. `sb-step-test 4`: one short tone. Expected: a tone, health OK, "end:
   stage 4 done". This answers whether DMA works after a restart, which
   16:29 put in doubt.
7. If all pass, a restart is enough for this kind of wedge. Go on with the
   planned test.

## 32. Cold boot 05:33:21: 1.2 M reads clean, and 600 000 OPL writes with a read after each write clean

**Runs** (logs in it8888vdma_win10_predosbox; the boot followed a wall
power-off):
- **Setup:** `dev_sb_setup.ps1 -GusLikeWindows` with the new alive gate:
  "read 1: 00h = 88881283 in 0.022 ms", ALIVE, then the usual setup.
- **Stage 2 with warm=1:** this was the first run on the boot; the card had
  in fact been off. Reset answered AA, version 2.01, health OK, and the
  marker was removed. So the warm=1 path is harmless on a cold card.
- **Stage 4:** clean.
- **Stage 7 session, oplreadonly=4000, 300 s** (sb-step-7-20261213-054008.log):
  - 1 200 000 status reads of 8220 during DMA, in 42 000 bursts, 0 late;
  - longest read 0.937 ms;
  - 26 017 card IRQs; card writes during the ring 1 (DAh); health OK.
- **Stage 7 session, opl=2000 oplread=2, 300 s**
  (sb-step-7-20261213-054535.log):
  - 600 000 OPL register writes (1.2 M bus writes), all during DMA. Each
    write was followed by a status read of 8220: one between select and
    data, one after the data.
  - Longest write plus read 0.166 ms; health OK; **no wedge**.

**Evidence:**
- **Reads during DMA:** now about 1.53 M reads (327 000 earlier) and
  1.8 M more in the oplread=2 run, all with 0 wedges.
- **Writes during DMA with no read in between:** 4 wedges in about 382 000.
  The OPL-only rate was 2 in about 162 000 register writes, so about 1 in
  81 000.
- **The same OPL pattern and rate (2 000 a second during DMA), with a read
  after every write:** 0 wedges in 600 000 register writes. At the old rate
  that run would expect about 7.4 wedges, so seeing none by chance has a
  probability of about 0.06 %.
- **So the trigger is a card write that follows another card write closely
  with no read between.** Both OPL wedges were a select write 6-8 us after a
  data write.
- **The 23:33 mixer-index wedge does not fit cleanly.** There the slow write
  8224 came 1 ms after a read of 8225. The 1 ms gap was not back to back, so
  something else, such as the DMA_WRITE refill, may have counted. That
  exception is open.

**Guesses (labelled):**
- A read cannot complete until every earlier ISA cycle has, so it forces
  ordering: it flushes or waits out the previous write. That fits a
  bridge-side cause, the IT8888 holding or posting a write while the next
  one, or a DMA cycle, arrives. It also fits 22:18, where a restart cleared
  the state although the card kept power.
- It also fits a card-side cause, where the read gives the card's IOW state
  machine time to release IOCHRDY before the next write. Nothing here tells
  the two apart.
- Either way, the practical rule is: **during DMA, no card write directly
  after a card write; put a harmless read between.**

**What this means for Doom music on the card (proposal, not built):**
- The bridge would follow every OPL card write during a session with one
  read of base+0 (8220, the OPL status, which has no side effects). That is
  what oplread=2 did.
- Cost:
  - about 294 card writes a second with skipping, so about 294 more reads;
  - at about 20-80 us each, that is under 3 % of one core.
- The bridge already answers the guest's own status reads itself. This read
  goes to the card, and its value is dropped.
- Other card writes during DMA are only the game's own, 2 per Doom run,
  and DAh. The same rule could apply to all of them.

**Next tests (proposed, for the coordinator):**
- **opl=2000 oplread=1** (a read after the data write only, so select comes
  right after a read, and data right after select). This tells whether every
  write needs a read after it, or only every pair.
- **The restart question still needs a wedge.** The old pattern, opl=2000
  with no oplread, made one on average within about a minute at this rate.
  If it is run on purpose, follow section 31's procedure after the SLOW.

## 33. Read after write in the bridge; what each wedge trace shows; tool variants (code, fake, compile only)

### The tested pattern, exactly (it8888ctl sbst_opl with oplread=2)

For each register, in order:
1. `out 8220 = reg` (select);
2. `in 8220` (status);
3. [wgap spin, 0 in the run];
4. `out 8221 = val` (data);
5. `in 8220` (status).

The bursts are back to back: within a burst, the select of the next pair
comes right after the read that ends the previous pair. Only bank 0 (8220
and 8221) was tested.

### Bridge (default on): "sb opl read after write" and "sb read after write during transfer"

**After every card write, raw_write itself makes one read of base+0** (real
8220h, the OPL status). It does this:
- for every OPL write, always: "sb opl read after write";
- for every other card write while the card is in a transfer: "sb read
  after write during transfer". That covers the game's DSP bytes and mixer
  writes, the game's mixer index put back for it, and the bridge's own DAh
  or DSP reset at exit, all of which pass through raw_write.

**Why base+0 for every port:**
- It is the one read proven side-effect free during DMA: 1.2 M reads in the
  oplreadonly run.
- It decodes as OPL status on the card, so it touches no DSP state. 822C
  (the rule-6 guard read) has been read at the end of runs, but not
  millions of times during DMA.
- 822E acknowledges the IRQ and 822A pops DSP data, so neither can be used.

**OPL path:**
- **The select is now always sent with its data**, even if the card already
  has that register selected. A skipped select would put a data write right
  after the read that ended a different pair. That is the same bus pattern,
  but I kept it identical to the test, as asked.
- The guest's select is still held back until its data write. Nothing is
  written in between, and the guest's 388h delay reads are answered locally.
- **An unchanged data value still skips the whole pair** (select and data),
  which keeps the pattern intact.
- Bank 2 uses select 8222, read 8220, data 8223, read 8220. That is an
  untested port pair; Doom's music is OPL2 and does not use it, as far as
  I know.

**Counts in the exit report (new line):**
```
ISA8888: SB read after write: W card writes while the card was in a transfer, Z card writes right after another card write with no read between (must be 0); R reads of base+0 after a card write (Rd during a transfer)
```
- Z is counted in raw_write: a write while the card is asking, when the last
  card access was also a write made while it was asking.
- The first 8 game writes (non-OPL) during a transfer are logged one by
  one: `SB: the game wrote 22C = xx while the card was in a transfer (a read
  of base+0 follows; shown for the first 8)`. That answers which "2 game
  writes" the earlier Doom runs had; the logs never said.
- The sim card counts the wedge pattern itself:
  ```
  ISA8888: SIM card: N card writes while it played, M of them right after another card write with no read between (the wedge pattern)
  ```
  M must be 0. Not run yet: sims are on hold.

**Expected numbers for Doom demo1 with card music (an estimate from the
skip run of section 30; not run):**
- 32 060 guest data writes, of which 9 860 are unchanged. That leaves
  22 200 pairs, so about 44 400 OPL card writes and 44 400 reads after them.
- About 290 writes and 290 reads a second, a few percent of one core.

**Unit tests (all passed; the same known print-only stall lines as
before):**
- The old OPL test runs with the option off and is unchanged.
- The new test_sb_read_after_write checks:
  - the exact sequence `8220=A0, r8220, 8221=41, r8220`;
  - the same register again: the select is sent anyway;
  - an unchanged value: nothing at all;
  - bank 2;
  - 0 back-to-back writes, both outside a transfer and during the ring
    (50 OPL pairs, then the game's mixer index, mixer data and a DSP byte,
    each followed by a read);
  - during the ring: `sb_ww_dma` = 0 and protective reads = writes during
    the transfer.
- Every other SB test now runs with the default on and still passes.

### dev_sb.ps1

Card runs now state both options as true on the command line, so a conf
file cannot turn them off. The `-CardOpl` port list is unchanged
(220-22f,388-38b:8220). Parse: 0 errors. Not run.

### What each wedge trace shows just before and just after the slow access

| Wedge | Slow access | Access just before | Gap | Would have come after | Pattern in that run |
|---|---|---|---|---|---|
| 21:50 Doom bridge | probably mixer index write 8224 = 82 (inferred) | not traced | ? | the poll's read of 8225 | each poll was write 8224, read 8225; plus the game's own I/O |
| 23:33 irqtime | write 8224 = 82, 40.5 ms | read 8225 -> 70 (the previous poll) | about 1 ms | read 8225 | write 8224, read 8225 every 1 ms; a DMA_WRITE refill every 50 ms |
| 02:09:53 opl=500 | write 8220 = A5 (select), 43.4 ms | write 8221 = E4 (data) | 8 us | data write 8221 | select, data, select, data ...; a read of 8225 1 ms before |
| 05:05 opl=2000 oplwin | write 8220 = A5 (select), 47.5 ms | write 8221 = 17 (data) | 7 us | data write 8221 | the same |

**What fits all four (guesses, labelled):**
- **"A write with no read after it" does not fit:** at 23:33 every index
  write was followed by a read about 1 us later, and it still wedged.
- **"Write right after a write"** fits the two OPL wedges, not 23:33.
- **"A write not closely preceded by a read"** (the last access a write, or
  a read long ago) fits all four:
  - OPL: the previous access was a write 7-8 us earlier;
  - 23:33: the previous access was a read 1 ms earlier.
  - In oplread=2 every write had a read 1-20 us before it, except the first
    write of each burst, whose previous access was a read up to about 1 ms
    earlier: a mixer poll or the previous burst's last read.
  - That is 42 000 burst-first writes with no wedge. Against the mixer-pair
    rate (2 in about 57 000) that expects about 1.5, so P(0) is about 0.22.
    That does not separate the cases.
- **The mixer index register may be special:** it is a card write the
  firmware handles at once. Nothing here tests that.
- **In a steady burst, "read before each write" and "read after each write"
  are the same bus stream** (W R W R ... and R W R W ...). They differ only
  at the ends of a burst, so a test can only separate them through those
  ends or through timing.

**Tests that would separate the ideas (proposed for the coordinator):**
1. `opl=2000 oplread=1`: a read after each data write only, so the select
   and data go back to back. Tests whether "write right after write" is bad
   in the select-then-data direction too. Both wedges so far were
   data-then-select.
2. `opl=2000 wgap=50 oplgap=50`: no read at all, but every write 50-100 us
   from the last. Tests whether time alone protects, or it has to be a read.
3. `opl=2000 oplread=3`: a read before each write and none after. In
   steady bursts it is the same stream as oplread=2, but it leaves the last
   write of each burst unread, while every write still has a read just
   before it. If it is clean, a read just before is enough.

All three are built and pass fake dry runs (10 s each: 20 000 writes, card
writes during the ring 1 (DAh), health OK). With the gaps, one write timed
2.9 ms on the fake (Windows scheduling), still far below the 20 ms stop.

### Builds (compile only)

- normal DOSBox-X: exit 0;
- sim-only DOSBox-X: exit 0;
- it8888ctl_dev: exit 0;
- fake: exit 0;
- unit tests: all passed.

The bridge sources were copied to dosbox-x/src/hardware before both builds.

### Proposed run (for the coordinator's review)

Cold boot, `dev_sb_setup.ps1 -GusLikeWindows`, `dma-alloc-low 65536`, then
from it8888vdma_dosbox_bridge: `.\dev_sb.ps1 -CardOpl` and Doom's demo or
play as before.

**Expected new report lines:**
- `SB read after write: ... 0 card writes right after another card write
  with no read between (must be 0)`;
- `AdLib ...: about 64 000 writes ...; about 44 000 writes reached the card
  (about 9 900 repeated values and about 9 900 selects not sent)`;
- up to 8 `SB: the game wrote ...` lines;
- no `took ... us` SLOW lines.

## 34. The plain opl=2000 control wedged; a Start-menu restart hung on a black screen (boots 05:33:21 and 06:07:41)

**Control run** (sb-step-7-20261213-055300.log, boot 05:33:21):
- `opl=2000` with no oplread wedged after 329 973 OPL register writes
  (165 s) on a **data** write to 8221.
- The stop path did no FINISH (rule 6) and left the marker set.
- Unlike the two earlier OPL wedges, both selects, this was a data write
  right after its select. So a write right after a write wedges in either
  order.

| Writes during DMA | Wedges |
|---|---|
| no read between writes (OPL, all runs) | 3 in about 492 000 register writes |
| a read after each write (oplread=2) | 0 in 600 000 |

**The restart experiment (no answer yet):**
- The person restarted from the Start menu. Windows shut down cleanly:
  event 1074 at 06:05:51, event 13 at 06:06:07.
- The PC then sat on a black screen, powered, fans on, and did not come
  back.
- The person switched it off at the surge protector and on again. The next
  start was at 06:07:41, with no event 41, because the shutdown itself had
  finished cleanly.
- So the card lost power, and 06:07:41 is a cold boot. The restart question
  is not answered.
- **But a normal restart with the bridge wedged hung after Windows had shut
  down:**
  - in the platform reset or in POST;
  - for at least as long as the person waited, under about 90 s.
- At 22:18 on 12-12, after a BSOD, the automatic restart came through. A
  normal restart and a bugcheck restart may reset the platform differently
  (ACPI reset register or keyboard controller, warm or cold); that is a
  guess.
- Another guess: the firmware's PCI or ISA scan in POST waits on the
  wedged bridge or a card still holding IOCHRDY.
- **Practical result for now:** after a wedge, a Start-menu restart does
  not give a working PC without a power cut. Power off at the wall is
  still the recovery.

**Cold boot 06:07:41, the runs after it:**
- alive: 0.022 ms;
- setup normal;
- stage 2 warm=1: AA, 2.01, health OK;
- stage 4: tone, health OK;
- stage 4 cardoff=1: no marker to clear, tone, health OK.

So the warm=1 path and the alive gate are confirmed harmless on a cold
boot.

## 35. Doom with music on the card: sound effects only, no music (boot 06:07:41, run 06:32:59)

**Run** (`dev_sb.ps1 -CardOpl`, 273 s, speed 99 %):
- 69 956 card writes during the transfer and 0 back to back.
- 93 378 guest OPL writes; 70 456 reached the card (35 228 select + data
  pairs).
- 523 status reads from the card; 0 slow accesses; slowest access 3185 us.
- 23 504 IRQs, all from the card.
- **The person heard the effects ("sounded good") but no music.**
- This was the first Doom run ever with music on the card's OPL. Section 27
  had the stage 10 note audible: select, data, read, no DMA.

**Checked, read only:**
- **DOOMSBM.CFG:** music_volume 8, snd_musicdevice 2 (AdLib), snd_mport -1.
  Doom found the AdLib: it sent music, as the 70 456 card writes show.
- **Bridge skip cache:** a register counts as known only after its first
  write (bit per register), so a first write of 00h is always sent. The
  calloc'ed shadow is never taken as card state. Registers 01h-04h are
  always sent. Unit tests pass.
- **PicoGUS firmware** (polpo/picogus main, read by a web-fetch subagent):
  - An IOR of SB base+0 returns `OPL_Pico_PortRead()`, the timer status
    only. It does not touch the address latch, the command queue or the IOW
    state.
  - A select latches into `opl_cmd_buffer.cmds[head].addr`. The data write
    takes that address and queues the pair. Registers 00h-04h of bank 1 go
    straight to the chip.
  - So a read between select and data should change nothing (code reading,
    not yet heard).
  - OPL output is mixed unconditionally (`audio_sample_handler`). It does not
    depend on DSP DMA, the speaker or the mixer, except mixer 26h as gain;
    Doom wrote no mixer data.
  - The default SB build is dbopl, an OPL3 core in OPL2 mode until 105h bit
    0 is set; its idle status is 00h.

**Open, not yet measured (guesses, in my order):**
1. The music did reach the card, but something in it is silent. Examples:
   carrier levels at 3Fh, or an OPL3 path taken because the card answers
   status 00h where the sim answered 06h. Doom 1.9's DMX may check status
   bits 1-2 for OPL3; that is a guess, unverified.
2. OPL output is not heard while the SB DMA plays. The firmware code says
   it is mixed, but this was never heard.
3. The read between select and data matters after all, against the code
   reading.

**Added (code, compile, fake only):**
- **it8888ctl:**
  - `sb-step-test 10 oplread=2` plays the stage 10 note in exactly the
    bridge pattern, and logs the pattern.
  - `oplnote=1` for stage 7 session=1 and stage 11 plays an audible 440 Hz
    note on channel 0: key on 1 s in, key off 1 s before the end. The
    bursts then use A1-A8 only.
  - Fake dry runs:
    - stage 10 oplread=2: 33 writes, OK;
    - stage 7 session=1 opl=200 oplread=2 oplnote=1 seconds=10: key on at
      1000 ms, key off at 9001 ms, card writes while asking 1, health OK;
    - stage 11 oplnote=1: OK;
    - oplnote=1 without opl= is refused.
- **Bridge:**
  - A new "AdLib detail" exit line gives the first card status, key-on
    writes, key-ons with the carrier at 3Fh, the average carrier level,
    bank-2 writes and the last 105h value.
  - `sb opl log=N` logs the game's first N OPL data writes, marking each
    one skipped as unchanged. dev_sb.ps1 -CardOpl sets 400 and keeps those
    lines out of the printed report.
- **Sim:** `sim opl status=0|6` (simrun `-OplStatus 0`) makes the sim card
  answer 00h like the owner's card; `-OplLog N` is also available.
- **Builds:**
  - normal DOSBox-X 06:49:21, SimOnly 06:50:35;
  - the five bridge sources are byte-identical in dosbox-x;
  - the unit tests pass (the same print-only stall lines as before).

**Update (06:54-06:55 runs, after section 35 was written):**

*Runs on the card:*
- **stage 10 oplread=2:** tone heard.
- **stage 7 oplnote=1:** the 440 Hz note was hard to tell from the SB square
  wave. The person later said it "sounded like one tone with an extra tone
  on top".
- **Doom -CardOpl with `sb opl log=400`:** still no music.
  - AdLib detail: first status 00h; 566 key-ons, none with a silent carrier;
    average carrier level 26; 0 bank-2 writes; 105h never written.
  - Order of events:
    - OPL detection at 1796 ms (emulated time);
    - DMX's full register init (40-55 = 3F, 60-F5 = 00, 01-3F = 00, then
      04 = 60/80, 01 = 20, 08 = 40) at 1838-1847 ms;
    - music from 2124 ms;
    - SB ring armed at 2052 ms.
  - Every value skipped as unchanged had been sent earlier.

*PicoGUS v4.1.1 (tag 74f57e5, read by a web-fetch subagent):*
- OPL is mixed into every 44.1 kHz sample whenever its FIFO has data, with
  no check on the DSP state.
- The OPL command buffer (cmd_buffers.h) has 256 entries with uint8
  indices and no fullness check: 256 pending writes look like none. It is
  drained only in dbopl `refill_prebuf`, about every 128 samples (2.6 ms).
- `volume.opl` is set both from the saved settings (`set_volume_scale`,
  which can give 0) and from the mixer reset default, 26h = EEh (about
  0.42).
- A DSP reset touches neither the OPL nor the mixer nor the volume.

*Added (script and tool only):*
- `dev_sb.ps1 -CardOpl -OplAllWrites` sets "sb opl all writes=true"; the
  reads after writes stay.
- `dev_sb.ps1 -CardOpl -NoSfx` runs Doom with snd_sfxdevice 0: no SB DMA,
  and the bridge never arms the ring.
- it8888ctl `oplnote=1` is now a high beep, about 1760 Hz (F-number 244h,
  block 6), pulsing 250 ms on and 250 ms off.
- `oplnote=2` (stage 7 session=1) keys the high note on 2 s before the ring
  with no DMA, holds it through the ring, keeps it 2 s after, then keys it
  off.
- Fake dry runs: both OK, 1 card write while asking, health OK.

## 36. Doom card music is there but far too quiet; a note was left playing at exit (07:01-07:02 runs)

**What the runs showed:**
- **A, `-CardOpl -OplAllWrites`, with sound effects:**
  - The person heard "a quick bit" of music at launch with the volume full
    up, and none in the demo.
  - 10 506 OPL writes in 38.3 s.
- **B, `-CardOpl -NoSfx`:** music was audible but extremely quiet.
  - 8 474 OPL writes in 30.7 s.
  - The last note kept playing after DOSBox-X closed.
- **stage 7 `oplnote=2`:** the high note keyed on before the ring kept the
  same loudness through the ring.
- **stage 7 `oplnote=1`:** the pulsed note, written during DMA, was clearly
  audible.
- **Conclusion:** the OPL path works during DMA; the problem is the level.

**Run A's log:**
- The 0 key-ons and average level 0.0 in A came from the statistics bug.
  With "sb opl all writes" the data write returned before the detail counts
  and before the `sb opl log` lines. That is why A logged no OPL writes.
- Write rates: 274/s in A, 276/s in B. The music stream did not change
  when the SB ring started.
- No per-second breakdown exists in the logs.

**Fixed (bridge, compile and unit test only):**
- The detail counts and the OPL log now run in both modes, and the shadow
  is kept with all writes on.
- **Exit key-off** (`sb_opl_silence`, from `isa8888_destroy` after
  `isa8888_quiesce`, so after the ring finish and never during a transfer):
  - every B0-B8 (and bank-2 B0-B8) the game left keyed on is written with
    bit 5 cleared;
  - the rhythm keys in BDh bits 4-0 are cleared too;
  - each write is followed by a read of base+0, and the last access is a
    read.
  - Log line: "SB OPL exit: key off on N channel(s) ...".
- **Mixer at start** (`sb mixer fm=N`, `sb mixer voice=N`, default -1 =
  leave): at the game's first SB access, while the ring is not on, write
  26h and/or 04h on the card, each followed by a read of base+0.
- **dev_sb.ps1:**
  - `-MusicVol` (Doom music_volume, default now 15, was 8);
  - `-SfxVol` (default 8);
  - `-MixerFm` and `-MixerVoice` (-1 = leave).
- **Unit test** test_sb_opl_exit_and_mixer: the mixer writes come once at
  the first access, each with a read; at exit, exactly B0 = 12, B3 = 0E and
  BD = 20, each followed by a read, the last access a read.
- **Builds:**
  - normal DOSBox-X 07:09:24, SimOnly 07:10:39;
  - the copies in dosbox-x are byte-identical;
  - the unit tests pass, with the usual print-only stall lines.

**PicoGUS v4.1.1 levels (web-fetch subagent, partly guesses):**
- Saved defaults (flash_settings.c): mainVol 100, oplVol 100, sbVol 90.
  pgusinit sets them with /mainvol, /oplvol and /sbvol (0-100) through the
  control port.
- Gain formula: with mainVol 100 the scale is percent minus 0, so OPL is
  100 % and SB 90 %.
- Firmware mixer reset: 26h (FM) = EEh, about 0.42 of full (an earlier
  read; not confirmed in this one). It may overwrite the saved oplVol at
  boot (a guess from the call order).
- The OPL output gets a fixed 1.5x boost in `audio_sample_handler`.
- **Doom's notes are much quieter than the test note:** average carrier
  level 26-31 against 0. At 0.75 dB a step that is about 20-23 dB.
- Doom music_volume 8 to 15 should be several dB louder (a guess at DMX's
  curve).
- FM EEh to FFh is one or two table steps (guess: +1 to +3 dB).
- sfx_volume 8 to 4 should be about -6 dB on the effects (a guess at
  DMX's scaling).

**Level runs (07:11-07:14):**

| Run | Music volume | Effects volume | Card FM (26h) | Card voice (04h) | Heard | Notes left playing, keyed off at exit |
|---|---|---|---|---|---|---|
| `-CardOpl` | 15 | 8 | - | - | louder intro music, but the game music is "still really low" | 4 |
| `-CardOpl -SfxVol 4 -MixerFm 255` | 15 | 4 | FFh | - | "still quiet" | 2 |
| `-CardOpl -SfxVol 4 -MixerFm 255 -MixerVoice 170` | 15 | 4 | FFh | AAh | **"works way better"** | 2 |

- No note was left playing after any of the three (the exit key-off
  worked).
- All three runs: 0 back-to-back writes and 0 slow accesses.
- `dev_sb.ps1 -CardOpl` now defaults to SfxVol 4, MixerFm 255 and
  MixerVoice 170. Each can still be set on the command line.
- The card keeps mixer values until power-off or a mixer reset (a guess
  from the firmware), so later runs on this boot keep voice AAh.

**Wrap-up:**
- dev_sb.ps1 `-OplLog N` (default 0) replaces the fixed 400.
- README.md has a new section, "OPL (AdLib) music on the card".
- SB_DDMA_PLAN.md has the same text as section 9.

**Speed and timed IRQs in the short runs:**

| Run | Speed | Guest IRQs from time | Merged block ends | OPL log |
|---|---|---|---|---|
| 06:32 Doom, 273 s | 99 % | 0 | 0 | none |
| 07:01 run A, 38 s, all writes (more card writes) | 96 % | 0 | 1 | none (the logging bug) |
| 07:11-07:14, 24-27 s | 88-89 % | 33-41 | 10-17 | 400 lines |

- Card port time stays at 0.7-0.8 % of real time in every run:
  - 200 ms in 29.8 s here;
  - 2.26 s in 275 s in the long run.
- The 400 log lines cost about 3.5 ms of real time each, and roughly 150 of
  them fall after the ring started (emulated 2124-2137 ms). That is about
  0.5 s of host stall during DMA, which matches the timed IRQs and merged
  block ends.
- Startup (bridge open, about 0.7 s) weighs heavily in a 27 s run.
- **Estimate:** the protective reads cost about 50 ms per 27 s (5 000 reads
  at about 10 us), which does not matter.

**Soak (07:28:22, `dev_sb.ps1 -CardOpl` with the new defaults, 1020 s):**

| Item | Value |
|---|---|
| Card writes during DMA | **264 272** |
| Back-to-back writes | **0** |
| Wedges | 0 |
| Slow accesses | none; slowest 3.8 ms |
| OPL writes from the game / reaching the card | 343 962 / 264 772 |
| Key-ons | 14 612 |
| Guest IRQs from the card | 88 303 |
| Guest IRQs from time | 0 |
| Merged block ends | 7 |
| Speed | **100 %** |
| Exit | DAh, then key off on 5 channels |

- With the logging off, the timed IRQs are gone. That confirms they came
  from the OPL log, not the reads.
- Read-after-write evidence so far: 0 wedges in about 600 000 tool writes,
  264 000 Doom writes in this run and the shorter Doom runs, all during
  DMA, against 3 in about 492 000 plain writes.
- **Level:** the person heard the first attract demo balanced. In the
  later demos the music was loud and the effects quiet. Doom's songs
  differ in level, so the balance is a middle-ground choice, not a fix.

**Levels settled for now (12:59):**
- With `-SfxVol 8`: `-playdemo demo2` had the best balance; `-warp 1 1`
  music was slightly too loud.
- The person decided to stop hand-levelling. A per-output volume tool is a
  later idea, and so is a measurement once the audio cable arrives.
- `-CardOpl` defaults are now music_volume 15, sfx_volume 8, FM FFh and
  voice AAh.
- `dev_sb.ps1 -DoomArgs "..."` adds Doom arguments, e.g. `-playdemo demo2`
  or `-warp 1 1`.

## 37. Duke Nukem 3D and Rise of the Triad on SB 2.0 with AdLib music on the card: static review (code only, 2026-12-13)

Both games use the Apogee Sound System (ROTT an older version). Its
behaviour below is from memory of its released source. It is labelled
**(guess)** where it matters, and the simulator run is the evidence.

**Launchers**
- `dev_sb.ps1 -Game duke3d|rott` and `sim\simrun.ps1 -Game duke3d|rott`
  turn on AdLib on the card automatically: guest 388h-38Bh go to real
  8220h-8223h. Both run with the same bridge options as Doom `-CardOpl`.
- `sb_games.ps1` writes the game configs:
  - **Duke3D** (`DUKE3D.CFG`): FXDevice 0 (Sound Blaster), MusicDevice 3
    (AdLib), BlasterType 3 (SB 2.0), 220h IRQ 5 DMA 1, mono, 8-bit,
    MixRate 11000, 8 voices.
  - **ROTT** (`SOUND.ROT`, from `SOUND.GUS`): FXMode 2 (Sound Blaster),
    MusicMode 10 (AdLib), mono, 8-bit, 8 voices. The card comes from
    `BLASTER=A220 I5 D1 T3`.
  - Copies are kept as `DUKE3D.SB` and `SOUND.SB`. The file as it was is
    put back after the run. Checked on scratch copies: put back
    byte-identical. The GUS setups are untouched.

**What the games do on an SB 2.0, and what the bridge does**

| Game does **(guess)** | Bridge today |
|---|---|
| Detection: DSP reset (226h 1/0, poll 22Eh, read 22Ah = AAh), E1h version | Passed to the card. The card is idle, before the arm (as Doom) |
| D1h speaker on; D3h off at stop | Passed to the card; counted |
| 40h A5h for 11000 Hz (10989 Hz), not Doom's A6h | Any time constant arms the ring once; a later 40h changes only the clock rate (rule iv) |
| 48h FF 00 (256-byte blocks), then 1Ch auto-init over a 4096-byte buffer (16 blocks) | Block size from 48h, auto-init feed. Unit test: 64 IRQs in 1.5 s, stream exact |
| High speed 90h/91h only above about 22 kHz | Not used at 11000. Handled (DSP parsing stops until a reset, like the card) but never run on the card |
| Stop = D0h, D3h, DSP reset (no DAh) | D0h freezes the clock (+1 byte: the request the live ring serves); the reset keeps the ring armed and silences around the position (rule vi) |
| Sound restart from the menu: stop, then reset, E1h, D1h, 40h, 48h, 1Ch again, maybe at a new rate | New transfer on the same ring, **no re-arm**. Unit test: 3 starts, 1 arm, 1 finish, 0 DDMA calls mid-session |
| 8237 programmed once per start (auto-init, 4096 bytes) | The 8237 state is read at each start; a mask feeds silence |
| Playback runs from FX_Init to FX_Shutdown; menus keep it going (it mixes silence) | One long transfer, like Doom |
| No mixer use (SB 2.0) | The bridge's own 26h/04h writes, once, before the arm |
| OPL: select, about 6 reads of 388h, data, about 35 reads of 388h | Reads answered by the bridge (timers off); the bridge's own read follows every card write |
| OPL2 only with AdLib; maybe a timer detect at start | Status reads go to the card while a timer runs |

**Against the proven rules**

| Rule | Status |
|---|---|
| No card write during a transfer without a read after it | Same code path for every SB and OPL write as Doom |
| No config or DDMA access during play | One arm at the first 40h; restarts reuse the ring |
| One arm, one finish | Unit-tested |
| No access between the block end and the finish | Exit after the game's own stop: card idle, read, finish. Window closed mid-game: DAh and wait for the block IRQ (Doom's path) |

**New compared with Doom, not yet run on the card**
- D0h + DSP reset while the ring is armed and the card was playing. The
  live ring serves the request a D0h leaves (PicoGUS source, read, not
  measured).
- A second 1Ch on the same armed ring.
- Time constant A5h.
- 256-byte blocks.

**Found by the new unit test:**
- After a D0h stop, the bridge's position trails the card by up to one
  tick: it sees a card block end only at the next 1 ms tick.
- So a restarted stream starts 8-16 bytes off (about 1 ms) and stays
  shifted for that transfer.
- No safety effect. At most the first ms of a restarted sound is lost.
  Left as it is.

**Exit report additions:**
- `SB DSP commands from the game: 40h xN, ...`: every command by its first
  byte, with `?` marking any the bridge does not know.
- `SB session: N transfers started, N time constant changes (no re-arm), N
  DSP resets by the game while the ring was armed`.
- `simrun.ps1` prints the ISA8888 summary lines at the end.

**Checks run:**
- Unit tests: all passed. New test: `test_sb_apogee`.
- Builds: normal DOSBox-X 08:16:51; SimOnly 08:17:16, which passes
  simrun's checks.

**Simulator results (2026-12-13, run by the person)**

The rott-sb3 and duke-sb3 runs ran with the ROTT SB keys and simrun's
clean close; each game was quit from its own menu.

| Run | Bytes compared | Wrong | Back-to-back | Arms / transfers | DSP commands | Exit |
|---|---|---|---|---|---|---|
| ROTT 76 s | 795,945 | 0 | 0 | 1 / 1 | 1Ch, 40h x3 (D2h then A5h), 48h, D0h x3, D1h, D3h x3, E1h x2; 0 unknown | card idle: read, finish |
| Duke 58 s | 499,727 | 0 | 0 | 1 / 1 | 1Ch, 40h x4, 48h, D0h x5, D1h, D3h x5, E1h x3; 0 unknown | card idle: read, finish |

- Both games arm at an init time constant, 40h D2h, then play at A5h.
- D0h/D3h/reset come in groups during init, and once at quit.
- Turning sound effects off and on in the menu did not start a second
  transfer: both runs logged only transfer 1.
- The earlier killed runs (rott-sb2, duke-sb2, 300 s) compared clean from
  their WAVs: 3,264,468 and 3,162,068 bytes, 0 wrong. The first Duke run:
  2,522,493 bytes, 0 wrong.
- OPL peaks: 66 data writes in 1 ms and 139 in 10 ms.

## 38. Apogee sequences on the card, and the tool stages that reproduce them (2026-12-13)

What the card sees from Duke3D / ROTT through the bridge. Counts are from the sim runs. Order inside the init groups is a guess from the Apogee Sound System; the next sim with `-DspLog 60` prints it exactly.

| Phase | Card traffic | Ring | Card asking? |
|---|---|---|---|
| (a) startup | DSP reset, E1h (2 reads), D1h, 40h D2 | armed after 40h D2 (ROTT: 1617.8 ms emu) | no |
| (a) init | 2x (D0h, D3h, DSP reset, E1h) | armed, live | no |
| (b) start | 40h A5, 48h FF 00, 1Ch (ROTT: 1678.3 ms emu) | no re-arm, clock only | yes, from 1Ch |
| (c) quit | D0h, D3h, DSP reset (8226 = 01 / 00, AAh) | armed, live | one raised DREQ after D0h, served by the live ring |
| bridge exit | card idle: read 022C, gate, FINISH | finished | no |

Is the "card idle" judgement at exit safe? PicoGUS v4.1.1 keeps a raised DREQ across D0h and a DSP reset until one more DACK. The ring stays armed and unmasked from D0h to the exit, so that DACK comes within microseconds. The FINISH comes much later: the game has to exit to DOS and DOSBox-X has to close (a guess: hundreds of ms at least; in a dev_sb run, until the person closes the window). The fake now reports, at every DDMA_FINISH, whether the card was still asking. It says "not asking" for all apogee stages, and "STILL ASKING" for the injected-slow stop path (that path is expected to strand a request).

Bridge change: with the ring armed, every card write is now followed by a read of base+0, also when the card is idle or paused. Before this change, that happened only during a transfer. So the D0h/D3h/reset writes of (a) and (c) now follow the tested pattern. The unit test checks it: 0 back-to-back writes from the arm on.

Tool: `sb-step-test 7 mode=autoinit apogee=start|stop|restart [apowait=300] [seconds=10] [opl=400 oplread=2]`
- start: (a), (b), 10 s with the session polling (256-byte blocks, 10989 Hz), DAh stop.
- stop: (a), (b), 10 s, (c) with the card asking, apowait ms off the bus, mixer 82h / 822C / 822E states, a read of 822C, gate, FINISH.
- restart: the stop up to the states, then 40h A5, 48h, 1Ch on the same ring for 5 s, DAh stop.
- From the arm on: a read of 8220 after every DSP, reset and mixer write. The log counts back-to-back writes (expected 0) and writes while the card was asking (start 1, stop 4, restart 5).

Fake dry-runs (seconds=3), all rc 0 and "no freeze": start, stop, restart, and stop with opl=400 oplread=2 (2420 writes while armed, 0 back to back). One more dry-run injected a slow access: it hit the stop path, rc 1.

### 38a. First card runs: Duke3D and ROTT through the bridge (dev_sb.ps1 -Game, 10:10:08 and 10:11:56)

Both games played music (the card's OPL) and sound effects (SB DMA) on the PicoGUS.

| | Duke3D | ROTT |
|---|---|---|
| Length, speed | 92.5 s emulated, 99% | 62.6 s emulated, 99% |
| Ring | armed once at 40h D2, 1 transfer (1Ch), no re-arm | same |
| Guest IRQs from the card | 3191 | 2535 (+5 timed: 5 block ends merged into one card IRQ; the game still got each one) |
| Card writes during the transfer | 57,253 (the game's; 0 by the bridge) | 22,033 (0 by the bridge) |
| Back-to-back card writes | 0 | 0 |
| Estimate minus block end | -19 to +19 bytes | -32 to +62 bytes |
| DSP commands | as in the sim (1Ch x1, 40h x4, D0h x5, D1h x1, D3h x5, E1h x3) | as in the sim (1Ch x1, 40h x3, D0h x3, D1h x1, D3h x3, E1h x2) |
| Exit | card idle: read 022C, finish; no freeze | same |

Levels, for later (with the audio cable and the level tool): in both games the music is low and the sound effects much too loud. This was with mixer FM = FFh and voice = AAh, the Doom defaults. It is the same kind of problem as Doom's, but stronger. A guess: the Apogee games mix 8 voices at full scale into 8-bit samples, so the voice level they need is lower than Doom's. Measure it before changing any default.

No "SB OPL exit: key off" line in either run: the games keyed their notes off themselves. `sb_opl_silence` runs in `isa8888_destroy` on every exit path, after the ring stops, the card-idle path included. It prints only when the bridge's register shadow still shows a channel keyed on (B0h-B8h bit 5, or the BDh drum bits), and it is skipped only if the bridge is dead or never wrote the OPL. Neither was the case here. Never kill DOSBox-X during a card run: then none of this exit code runs.

## 39. Scream Tracker 3.21 and Second Reality on SB 2.0: static review (code only, 2026-12-13)

Both are already in `dosbox-x\isa8888-test\apps`, downloaded on 2026-12-11 for the GUS work. Each `SOURCES.txt` gives the URL and SHA-256:
- ST3 3.21: files.scene.org `scrmt321.zip`, freeware (ST3.DOC 1.3).
- Second Reality: files.scene.org `2nd_real.zip`, freeware (README.1ST).

Labels: **doc** = read in the program's own files; **src** = PicoGUS v4.1.1 or bridge source; **guess** = my memory, to be checked by the first simulator run with `-DspLog`.

| Question | Scream Tracker 3.21 | Second Reality |
|---|---|---|
| SB types | doc: -s1 and -s5 are both listed as "Sound Blaster" (guess: SB and SB Pro); -s2 is GUS; autodetect by default | doc: chosen on its SETUP screen (SB, SB Pro, GUS, no sound) |
| Card settings | doc: -a port, -i IRQ, -c DMA; BLASTER is not needed when they are given (guess) | SETUP screen (guess: no BLASTER) |
| Mixing rate | doc: -m### (SB only); default and maximum not stated | doc: chosen on SETUP; offered values unknown (guess: up to about 44 kHz with SB Pro) |
| Above 22 kHz on SB 2.0 | guess: high-speed 90h/91h at some threshold | guess: same family (PSI wrote both players) |
| Auto-init or single-cycle | guess: 48h + 1Ch auto-init on DSP 2.xx | guess: the same |
| DMA buffer | doc: -b forces a 512/1024/2048-byte SB buffer | unknown |
| 8237 reprogrammed during play | guess: no (auto-init) | guess: no |
| OPL | doc: 9 AdLib channels (A1-A9) if a song uses FM instruments; guess: probes the OPL at startup | guess: none (module player) |
| EMS | doc: samples kept in EMS | doc: SB needs 1 MB of EMS |
| Stop | guess: F8 = D0h or a DSP reset; quit = DSP reset | guess: DSP reset at Esc |

What the pieces do today:

- **Bridge.** Already handled: 14h, 1Ch, 48h, 90h/91h, D0h/D4h/DAh and a DSP reset. On 90h/91h it sets "high speed" and stops parsing DSP writes until a DSP reset, as a real SB 2.0 does. The writes still reach the card (src). The session ring arms at the first 40h whatever the rate, and the bridge's refill and IRQ polling do not depend on the rate.
  - The bridge's exit during a high-speed transfer: DAh, then a DSP reset plus 2 ms if no block IRQ comes. A real SB would ignore that DAh; the PicoGUS honours it (src).
  - In high-speed mode the DSP command counts and the DSP log stop until the reset, so a high-speed program shows fewer commands than it sent.
- **PicoGUS v4.1.1 SB 2.0 (src).**
  - 90h starts like 1Ch, and 91h like 14h. Neither locks out later commands.
  - It takes any time constant (several map to exact 11025/22050/44100 Hz).
  - D1h/D3h/reset rule the speaker.
  - A real SB 2.0's normal mode tops out at about 22 kHz; the firmware has no such limit.
- **Sim card.** It models 90h/91h like 1Ch/14h (no lockout), the speaker rule, D0h/reset holding the request, and OPL.
- **What must come before a card run.** That depends on the simulator's DSP line. The pass checks print HOLD for any command outside the card profile's tested list (14h 1Ch 40h 48h D0h D1h D3h DAh E1h F2h):
  - **90h/91h:** add a high-speed tool stage to `it8888ctl sb-step-test 7` (ring armed, 48h, 90h at 44100 Hz, play, DSP reset stop, gate, finish), then add 90/91 to `TestedDsp`.
  - **14h chains at a high block rate:** a session stage with single-cycle blocks.
  - **ST3 FM channels:** the OPL is already proven (the opl= stages, Doom, Duke3D, ROTT).

Conservative first settings, in the profiles:
- ST3: `-s1 -a220 -i5 -c1 -m20000`. That is below 22222 Hz, so a normal-mode transfer if ST3 picks the mode by rate (guess).
- Second Reality: Sound Blaster (not Pro), 220h, IRQ 5, DMA 1, the lowest rate at or below 22 kHz.
- Both get `dos ems=true`.

## 40. ST3 / Second Reality first sim runs: E_Exit, and single cycle over a looping 8237 (2026-12-13)

### What the logs show

Both programs drive the card the same way:
- **Detection.** 40h 83 (8000 Hz), then 14h 04 00 (5 bytes), sent 3 to 7 times, over a 22-byte auto-init 8237 buffer (an IRQ probe).
- **Playback.** A DSP reset, D1h, 40h CE (20000 Hz), then 14h E8 FD: a single cycle of 65001 bytes. Meanwhile the guest's 8237 runs auto-init over a small buffer: ST3 uses 1024 bytes at 4D2D0h, Second Reality 4096 bytes at 12CC0h.
  - The 8237 loops that buffer by itself, and the DSP's IRQ comes once per 65001 bytes (3.25 s).
  - The program follows the 8237 position and mixes into the part it has just passed, for the next lap. Second Reality wrote offsets 2304..2495 while its 8237 was at 2591.
  - At each IRQ the program sends 14h E8 FD again.
  - The channel is sometimes still masked when the 14h lands.
- **ST3 play and stop.** ST3 resets mid-transfer, then sends D3h, reset, D3h, reset, D1h, 40h CE, 14h.

### A. ST3: "E_Exit: Ran out of CacheBlocks"

- This is a DOSBox-X dynamic-core error, not the bridge's.
- **Fix:** the ST3 program profile now sets `cpu core=normal`. It applies in both the sim and card runs: simrun writes it into the conf, and dev_sb passes it with -set.
- **Guess:** ST3 builds and rewrites its mixer code at run time, and the dynamic core recompiles that code each time. Doom, Duke3D, ROTT and Second Reality did not hit it.
- **The bridge on E_Exit (fixed).** DOSBox-X's E_Exit shows a message box and then calls `exit(1)` directly, which skips the exit functions. So `ISA8888_ShutDown` and `isa8888_destroy` were not run. On a card run, the ring would have stayed armed with the card in a transfer.
  - **Fix 1:** `isa8888.cpp` registers an atexit handler, which `exit()` does run. It does the bridge's normal stop: the exit report, the ring exit, the DDMA finish, the backend close and the trace. It touches no DOSBox-X structure.
  - While the message box is up, the emulator is stopped and the card plays on from the ring (old data) until OK is pressed.
  - **Fix 2:** a crash or kill runs no handler. So `dev_sb.ps1` now checks the log after the exit. If the ring was armed and there is no "SB ring exit" line, it writes the same card-state marker the tool uses (`sb-card-dirty.txt` next to `it8888ctl_dev.exe`).
  - `dev_sb.ps1` now refuses to start while that marker exists. The tool's stages and `dev_sb_setup.ps1` already honour it; the way back is `sb-step-test 2 warm=1` after a restart, or `cardoff=1` after a power-off.

### B. Why 530926 of 570813 bytes "differed" (Second Reality)

Mostly the simulator's reference was wrong, not the bridge:

1. **Wrong start offset.** The oracle took transfer byte k as guest RAM at `base + (k mod len)`. That holds only when a transfer starts at the buffer's base. Here each re-issued 14h starts wherever the looping 8237 is (+3561, +3026, ...). The bridge maps from the 8237's current address (`map_from_state`: start_addr = cur_addr), so it was right; from transfer 9 on, nearly every compared byte was "wrong".
2. **Read too late.** The oracle read guest RAM when the simulated card played the byte, and that card catches up lazily, at its next access. A program that writes the part its 8237 has just passed (the next lap) has already changed those bytes. Example from the log: the card played 80 (the buffer's first lap, never written yet) at transfer byte 2304. A real SB would have played 80 too; the oracle read 7F, which the guest wrote later for the next lap.

**The fix: the bridge's 8237 tap** (backend=sim only, `cfg.sb_tap`). When the guest's emulated 8237 moves past a byte (`ses_account`), the bridge records it from guest memory, using ses_fill's mapping. That is what a real SB plus 8237 fetches at that moment.
- The oracle compares each card byte with the tap. A byte not yet passed by the guest's view is not compared, and is counted.
- The position statistic uses the same view: card byte minus the guest's 8237 view, in transfer bytes.
- The segment (non-ring) path keeps the old oracle.
- New exit line: "SIM reference from the bridge's 8237 tap ...".

**What was really changed in the bridge for this mode:**
- **Feed.** This mode (single cycle, the 8237 auto-init over a buffer shorter than the DSP length, not masked) is fed like auto-init: 40 ms (at least one guest buffer) ahead, re-read every tick.
  - Before, a single cycle got half a ring once: up to 16 stale laps of a 1024-byte buffer, all rewritten at every guest mix.
  - The data was correct before too: the half ring was re-read every call.
- **Unmask.** When the guest unmasks mid-transfer, the guest's data is fed at once from the card's position.
  - Before, it waited for the next tick, so the card played 1 ms of silence in place of the stream's first bytes. The whole transfer was then 20 bytes off; the unit test found this.
- **Masked at the 14h.** The bridge cannot mask the real channel mid-session (rule 3), so the card is fed silence while the guest's channel is masked; a real card would simply wait on its DREQ.
  - The card's block end then comes early by the masked time: Second Reality and ST3 unmask within ms.
  - The guest's 8237 does not move while masked, as on a real 8237. The data starts at the stream's byte 0 at the unmask.
- **IRQ and re-issue.**
  - The DSP IRQ comes 65001 bytes after the 14h, whatever the 8237 wraps (`ses_card_end`/`ses_raise`, as before).
  - At the end the card stops (single cycle), and the bridge's clock stops with it (`clocking = 0`).
  - The guest's next 14h starts a new transfer at the card's ring position, `s0 = c_base`. So there is no gap in the ring and no gap in the data: the map comes from the 8237's position, which `ses_raise` advanced by exactly 65001.
  - PicoGUS v4.1.1 (src): at a single cycle's end it drops the request and raises the IRQ. It asks again only after the next 14h. That is the same gap a real SB has.
- **New counters on the "SB session" exit line:** single-cycle transfers longer than the guest's looping 8237 buffer, and starts with the channel masked.
- **The 35 speaker-off bytes are the detection probes:** 7 × 5 bytes before the first D1h. The sim now counts bytes played with the speaker off only after the first D1h, and reports the earlier ones separately.
- **Limit (unit test, measured):** the card's IRQ is the bridge's only clock anchor and comes once per 65001 bytes. At -932 ppm the guest's 8237 view drifts up to about 60 bytes (3 ms) from the card by the end of a transfer.
  - Second Reality mixes about 96 bytes behind its view, so it stays behind the card.
  - A program that mixes closer would overwrite bytes not yet played.
  - **Not done:** learning the card's clock rate from the IRQ anchors would remove this.

**Unit tests** (`test_sb_sc_loop`) use the test card model at -932 ppm.
- Three cases: ST3's 1024-byte buffer, Second Reality's 4096, and Second Reality masked at the 14h and unmasked 3 ms later.
- Each runs the detection probes (3 × 14h 04 00 over 22 bytes at 8000 Hz), then 7.4 s of 14h E8 FD at 20000 Hz.
- The guest in the test follows its 8237 and mixes the part just passed.
- Results:
  - the stream is exact across 3 transfers, 0 bytes off; masked: 60 bytes of silence first, then exact;
  - IRQs come 3254 ms after each 14h;
  - the tap matches the guest's stream;
  - one arm, one finish, no back-to-back writes;
  - the exit mid-transfer is one DSP reset on the live channel;
  - host-buffer writes stay within the bound.
- All unit tests pass.

### Before any card run (HOLD lines in the pass checks)

None of these is proven on the card yet:
- **20000 Hz**: per-byte DMA every 50 us instead of 90 us at 11 kHz. Also 8000 Hz for the probes.
- **Single cycle over a looping 8237 ("sc-loop")**: a 14h chain, re-issued at each IRQ.
- **The exit "single cycle still playing: DSP reset while the channel is live, 2 ms, read 22Ch, finish"**, and the program's own DSP resets in mid-transfer, which use the same sequence.

The card profile lists the proven rates (10989, 11111), modes (none), and exits (card idle, DAh + block-end IRQ). The pass checks print HOLD for anything else.

**Planned tool stage (not written yet):** `it8888ctl sb-step-test 7 mode=scloop`. All writes are read-after-write, as in apogee=.
1. Ring armed after 40h 83.
2. Three 14h 04 00 probes, each waiting for its block-end IRQ (mixer 82h) and acknowledging it (22Eh).
3. Reset, D1h, 40h CE.
4. 14h E8 FD at 20000 Hz over the ring, filled with a tone. Re-issue the 14h at each IRQ, two times.
5. Stop with a DSP reset while the single cycle is playing on the live channel. Wait 2 ms, read 22Ch, then check the gate and states, read, and finish.
- Expected: about 6.5 s of tone with no gap you can hear at the re-issue.
- Second variant (`scstop=reset2`): the program's mid-transfer reset, followed by D3h, reset, D3h, reset, D1h, 40h CE, 14h, then the stop as above.

## 41. Tool stage `sb-step-test 7 mode=scloop step=1..5` (built; fake only, 2026-12-13)

Each step adds one thing that is new for the card, with the session ring armed after the 40h and a read of 8220 after every card write. Every step stops at the first SLOW access, writes the card-state marker, and ends with the finish gate and the health check.

| step | what | new on the card | length |
|---|---|---|---|
| 1 | D1h, 40h CE (20000 Hz), ring armed, 48h FF 00, 1Ch: auto-init session with 256-byte blocks and mixer 82h polls, then the DAh stop | the rate only (a DMA byte every 50 us instead of 90 us) | seconds=10 |
| 2 | reset, 40h 83 (8000 Hz), ring armed, three 14h 04 00; each waits for its block-end IRQ (mixer 82h every 0.1 ms) and acknowledges it (822E); no D1h (silent) | 5-byte single cycles on the armed ring, 8000 Hz | < 1 s |
| 3 | reset, 40h CE, ring armed, D1h, 14h E8 FD (65001 bytes); at its IRQ 14h E8 FD again; that one ends by itself; states; read 822C; finish | the long single cycle, its end, the re-issue | about 6.5 s tone |
| 4 | as 3, but the second transfer is stopped 1 s in by the bridge's exit: 8226 = 01, read 8220, 10 us, 8226 = 00, read 8220, 2 ms; states; read 822C; finish | a DSP reset during a single cycle on the live channel | about 4.3 s |
| 5 | as 3, but the first transfer is stopped 1 s in by ST3's own reset (with the AAh read), then D3h, reset, D3h, reset, D1h, 40h CE, 14h E8 FD; that one ends by itself; states; read 822C; finish | the program's mid-transfer reset and restart | about 4.3 s |

How the steps work:
- The ring holds a steady tone of whole periods (440 Hz), so the card's laps over it are seamless; there is no refill.
- IRQ timing is printed against 65001 bytes at 20000 Hz (3250.1 ms), as card clock ppm.
- The states read before each finish are mixer 82h, 822C and 822E. The 822E read also acknowledges any pending 8-bit IRQ.
- A missing block-end IRQ (0.5 % + 100 ms late) leads to the bridge's stop: reset on the live channel, 2 ms, states, read, finish. The run then reports an error.

**Firmware (PicoGUS v4.1.1 `sbdsp.cpp`, read from the local copy in the scratchpad's `dl/picogus-v4.1.1-sb`):**
- **Single-cycle end** (lines 506-511): at the last byte the card raises the IRQ. Since autoinit is 0, it clears `dma_enabled` and returns before chaining a request, so DREQ is low.
- **DSP reset**, value 1 (`sbdsp_reset`, 1138-1148): it sets autoinit 0 and calls `sbdsp_dma_disable(false)` (307-314).
  - That clears `dma_enabled` and `rs.dma_pending`, but nothing cancels the request the PIO already holds.
  - So during a single cycle, as in auto-init, a raised DREQ stays until one more DACK, and the live ring gives it within microseconds.
  - The write of 0 brings AAh 100 us later (`DSP_Reset_EventHandler`), which also clears the sample ring and turns the speaker off.
- **The fake changed to match:** the sim card used to stop at the write of 0. It now stops at the write of 1 and keeps the raised request for one more byte.

**Fake dry runs** (`it8888ctl_fake.exe`, the sim card at -932 ppm):

| run | rc | result |
|---|---|---|
| step=1 | 0 | 10 s, 780 card IRQs, 0 timed; period 12.8129 ms against 12.8000 expected; DAh stop; live writes 1 (DAh); 0 back-to-back; finish: card not asking; health OK |
| step=2 | 0 | IRQs 0.701 ms after each length byte (0.625 ms expected); idle states 82h = 00, 822C = 7F, 822E = 7F; live writes 0; 0 back-to-back; finish: card not asking |
| step=3 | 0 | IRQs 3253.8 and 3253.4 ms after each 14h (3250.1 expected, about -1100 ppm in the fake); live writes 0; 0 back-to-back; finish: card not asking |
| step=4 | 0 | transfer 1's IRQ at 3253.9 ms; reset 1 s into transfer 2; states 82h = 00, 822C = 7F, 822E = FF (the reset's AAh waiting); live writes 2; 0 back-to-back; finish: card not asking |
| step=5 | 0 | ST3 restart, then transfer 2's IRQ at 3253.8 ms; live writes 2; 18 writes armed, 0 back-to-back; finish: card not asking |
| step=3, slow access injected at 2 s | 1 | SLOW at the IRQ poll; stop path: finish only; card-state marker left set |
| refusals | 2 | step=6; step=3 rate=; step= without mode=scloop; mode=scloop with opl= |

The apogee=stop and apogee=restart fake runs still pass after the fake's reset change. The real `it8888ctl_dev.exe` is built (compile only).

### 41a. Card results (2026-12-13, logs sb-step-7-20261213-105516 … 105558 in the tool folder)

All five steps passed: rc 0, health OK, 0 writes back to back, and live-write counts as expected (1, 0, 0, 2, 2).

| step | result |
|---|---|
| 1 | 780 card IRQs in 10 s, 0 timed; block period 12.8036 ms against 12.8000 expected; longest gap 15.25 ms; DAh stop clean |
| 2 | each probe IRQ 0.107 ms after its length byte, not 0.625 ms; idle states 82h = 70, 822C = 7F, 822E = 7F |
| 3 | IRQs 3250.9 and 3251.2 ms after each 14h, against 3250.1 expected (card clock -250 to -370 ppm); idle finish |
| 4 | transfer 1's IRQ at 3250.7 ms; reset 1 s into transfer 2; states 82h = 70, 822C = 7F, 822E = FF (the reset's unread AAh); finish clean |
| 5 | three resets, then the restart; transfer 2's IRQ at 3251.3 ms; idle finish; 18 writes while armed |

- **Step 2's early IRQ (guess):** the card takes the 5 bytes through DMA at once into its sample buffer and raises the IRQ at the last DMA byte, not when the sound is played.
- **Step 5's start:** 822E was FF at the check. That was step 4's AAh; the tool drained it before its reset.
- **Profile change:** the card profile now lists 8000 and 20000 Hz, sc-loop, and the "single cycle still playing" exit. The HOLD lines for ST3 and Second Reality are cleared.

**Step 2's IRQ at 0.107 ms, not 0.625 ms: the firmware's 8-sample buffer.** Read in `sbdsp.h` line 109 (`SB_RING_SIZE 8`) and `sbdsp.cpp` 495-520 and 338-345.
- The card asks for DMA whenever its sample ring has room. So it takes up to 8 bytes ahead of playback.
- The IRQ comes at the last byte it takes, not the last byte it plays.
- A 5-byte probe therefore fits whole and is taken at once. Longer transfers raise their IRQ up to 8 samples early: 0.4 ms at 20000 Hz, 1 ms at 8000 Hz.

What this means for the bridge:
- It reads mixer 82h from 3 ms before each expected end, so a probe (0.625 ms) and an early IRQ are both seen.
- An IRQ before the clock's end snaps the position to the block end (`ses_card_end`: never before b). That is right, since the card's DMA has taken every byte.
- The feed runs at least 64 bytes ahead, more than 8.
- After a reset, the card's position is up to 8 bytes off. Negligible.
- Doom, Duke3D and ROTT have run with this all along.
- The only guess here is the 0.107 ms itself: bus and DMA latency for 5 bytes.

## 42. ST3 / Second Reality byte compare: 70 % "differ" was a constant delay; cause and fix (2026-12-13)

**The person's sim reruns** (sim\runs\run-st3-sb20-picogus and run-secondreality-sb20-picogus, both run on the build with the sim reset at the write of 1):
- ST3: 614729 of 875265 bytes "differed".
- SR: 758598 of 1088030.

**The wav files** (sim-played.wav against sim-ideal.wav, a search over shifts of ±3000 bytes):
- ST3: played[i] = ideal[i - 243], from the first sound to the end. 1098 of 877974 bytes differ at that shift.
- SR: played[i] = ideal[i - 1], with 2187 of 1090272 differing.
- So the card played the guest's stream complete and in order, with no stale laps (a stale lap would be a 1024- or 4096-byte jump with errors where the mix changed). It was only late, by a constant amount: 12.2 ms in ST3, one byte in SR.
- The compare has no offset search, so a constant delay shows as "different". The coordinator's guess, that the bridge copies the next lap before the player has mixed it, is ruled out by this zero error at a constant shift.

**Cause: a bridge bug.** The delay is real. It is harmless at 12 ms but would not be harmless if larger.
- The firmware stops the DMA at the reset's write of 1 (`sbdsp.cpp` 1138-1148), and the sim card does too since today.
- `ses_reset` froze the bridge's clock at the write of 0. So the time between the guest's two writes counted as played.
- ST3's mid-transfer reset (trace: 226 = 01 logged at 1597.1 ms real, the reset at 1600.7 ms) put the card's ring position behind the bridge's estimate.
- Each later transfer starts from the last anchor plus n, so the offset stayed for the whole run.
- SR's one mid-transfer reset came during a probe, with almost no gap, which gave the 1 byte.
- On the real card the gap is DOSBox-X's own time between the two OUTs. A stall there longer than the program's lead (ST3: under one 1024-byte lap, 51 ms) would play old bytes.

**Fix:** `ses_reset` now freezes the clock at `t_reset_hi`, the host time when the write of 1 reached the card (taken after the raw write), whenever that time lies within the transfer.

**Unit test:** `sc_reset_gap_run(gap)`. It plays 14h E8 FD over a 1024-byte loop, with a guest that mixes just behind its read-back 8237 position. The reset comes 1 s in, with gap ms between the 1 and the 0, then D3h, D1h, 40h CE and 14h E8 FD. The test then checks the card's stream index against the guest's 8237 for 1.9 s.

| | before the fix | after |
|---|---|---|
| gap 0 | worst 57 bytes | worst 57 bytes |
| gap 15 ms | worst 357 bytes: FAIL | worst 57 bytes |

The whole suite passes (the stall limit cases print FAIL lines that are not counted, as before). Both DOSBox-X builds are rebuilt, and the copies in src\hardware are identical.

**Expected on the sim rerun (a guess):** both compares go from 70 % to a small count, about 0.1-0.2 % as at the best shift above, with the ST3 offset gone. The remaining few thousand bytes are not explained yet: probably the ends of transfers and resets.

### 42a. After the reset fix: 79 bytes left in ST3; the compare now goes by ring slot (2026-12-13)

**The person's rerun.** These used the fixed build: the sim exe was built at 11:05, ST3 started 11:07 and SR after it.
- ST3: 1105102 of 1300433 "differed".
- SR: 637950 of 963735.
- Shift search on the wavs:
  - ST3: played[i] = ideal[i-79] from the first sound to the end (it was 243 before the fix).
  - SR: still ideal[i-1].
  - Both exact or nearly so at that shift, and constant over the whole run.

**What the 79 bytes are.** The card's clock runs slower than the host: -932 ppm in the sim, -250 to -390 ppm measured on the PicoGUS.
- The bridge's clock assumes the nominal rate. At a mid-transfer reset it counts a few bytes more than the card took: about 19 bytes per second into a transfer in the sim.
- The new unit test shows exactly -19 after a reset 1 s in.
- ST3 resets mid-transfer three times. The offset stays because each later transfer starts from the last anchor plus n.
- On the real card it would be about 1/3 of that.

**Effect: latency only, never wrong data.** Every byte goes into the ring the last time before the bridge's view (the guest's 8237) passes it, which is when a real 8237 would have fetched it. The card then reads that slot d bytes later. It plays the right bytes with d bytes (4 ms) of extra delay, as long as:
- the card is behind by less than about 16 KB (the ring behind the card), or
- the card is ahead by less than the feed lead (at least 1 KB).

Measuring the card clock from the IRQ times to correct this is not worth it: each IRQ time is only known to about 1 ms, which is about 300 ppm per transfer.

**The compare is now honest.** The sim card passes the ring slot it took each byte from.
- `isa8888_sb_ring_tap_slot` gives the tap byte for the bridge's transfer byte that sits in that slot, so the data is compared exactly. A stale lap (an old copy in a slot) still differs.
- The card's offset is reported on its own line: "SIM ring offset: ... k-A..k+B ...; within one transfer it moved at most W bytes".
- The testkit passes the offset only within ±512 bytes and moving at most 4 bytes within a transfer, and prints the numbers either way.

**Checks:**
- The unit test (reset gap 0 and 15 ms) checks that the slot lookup gives the byte the card played: 0 of 54 wrong, offset -19..-19.
- The suite passes.
- Both DOSBox-X builds are rebuilt and the copies are identical; the fake still builds.

**Sim wav rate fix:** the header now uses the rate with the most bytes, not the first rate (that was the 8000 Hz probes, which made the music play 2.5 times too slow).

### 42b. ST3 sim: compare 0 differed; ring offset "-56..+64, moved 56 within a transfer" (2026-12-13)

**Result.** Second Reality passes every check: 0 differed, offset -1..0. ST3 also has 0 of 682882 bytes differing by slot. So every byte the card played was the guest's byte, as the 8237 passed it: nothing stale, nothing invented. Only the new offset check failed.

**Why the transfer grouping was wrong (an artefact of the offset line).** The per-transfer offset was grouped by "k went down = a new transfer". Bytes are not compared while the guest's channel is masked. ST3 starts transfers masked (4 of them) and resets one of them while it is still masked (transfer 7). So two transfers can merge into one group, and the reset between them changes the offset. That is how a "move within one transfer" appears.

**What the code says:**
- Within one transfer the offset cannot move. The sim card's ring slot advances one per byte with its k, and the bridge's s0 is fixed per transfer.
- The new unit test `test_sb_st3_sequence` replays ST3's logged sequence: masked 14h, reset 17 ms in, masked start unmasked 40 ms later, re-issue at the IRQ, reset 677 ms in, masked start reset at once, re-issues. Per transfer it gives 0, -1, -1, -14, -15, -15, -15: constant within each transfer, the card never ahead, and every sampled byte equals the tap's byte for its slot.

**The +64 is not explained yet.** The unit test never puts the card ahead.
- If it is real, it is inside the feed: for this mode the feed runs at least one guest buffer (1024 bytes) ahead of the clock, up to twice that. So a card 64 bytes ahead still reads the guest's bytes, as the 0-differed compare confirms.
- An audible effect could only come from the offset changing at a natural re-issue (14h at the IRQ, no reset between): that would skip or repeat that many bytes.

**Change:**
- The DOSBox-X glue now tells transfers apart by the bridge's transfer count (`isa8888_sb_ring_xfer_id`).
- It logs each transfer's offset for the first 40 transfers: "SIM ring offset, transfer N: card bytes a..b compared, offset X at the first, Y at the last".
- The check stays as it was: within ±512 bytes, moving at most 4 bytes within a transfer.
- The unit tests pass.
- DOSBox-X is not rebuilt yet: the coordinator asked me to wait, because of the Second Reality card run.

### 42c. ST3 sim: "+0 at the first, -72 at the last" in every transfer (2026-12-13)

**What the per-transfer lines showed:**
- Transfers 4-6: 0, -1, -1.
- Transfer 7: +0 at the first byte, -47 at the last.
- Transfers 8-31: +0 at the first, -72 at the last, every time.
- Compare: 0 differed.

**Cause (a bug in the measurement).** `isa8888_sb_ring_tap_slot` returned for "byte from before s0" before it set the offset, so those bytes reported the default 0. When a card is D bytes behind the bridge's clock, its first D bytes of a transfer come from slots before s0. So every transfer began with D bytes "at +0".

**The real offsets** were constant within each transfer: 0, -1, -1, -47, then -72 for every transfer from 8 on.

**Checked against the real sim backend:** a harness on `isa8888_backend_sim.c` alone, 3 full 65001-byte transfers at -932 ppm. The card's slot and k advance in lockstep (slot - k constant within each transfer). So within a transfer the offset cannot move: drift does not change which slot the card reads.

**What the card plays at a re-issue.** For a single cycle the bridge's clock stops at the transfer's end, so the next s0 is the old s0 + n.
- The D slots before s0 hold the previous transfer's last D bytes, which the card had not played yet.
- So the card plays the previous transfer's last D bytes, then the new transfer's bytes 0 .. n-1-D.
- The stream is continuous, D bytes late (72 bytes = 3.6 ms in the sim). Nothing is skipped or repeated.

**Where D changes:** only at a DSP reset mid-transfer or a masked start. There the bridge's frozen clock overcounts the slow card by about ppm × time into the transfer: up to 61 bytes per reset at -932 ppm, about 16-25 bytes on the real card (-250..-390 ppm). Nothing pulls D back. Over a long session it grows with each such reset; it stays safe while D is below the ring less two feed leads (about 30000 bytes).

**Fix:**
- The offset is now set before that return.
- The unit test checks the offset at each transfer's byte 0, from its slot. It fails on the old lookup (10956 differ) and passes now.
- The DOSBox-X glue lists only transfers whose offset differs from the one before (or that moved), and counts the rest.
- simrun prints the "SIM ring offset" lines to the console.
- The check stays: constant within a transfer (≤4), within ±512.

### 42d. ST3 sim after the lookup fix, and the first ST3 card run (2026-12-13)

**Sim (120 s):** offset PASS, every transfer constant.
- Transfers 1-4: 0.
- Transfers 5-7: -2.
- Transfers 8-21: +54.
- The +54 came in at DSP reset 21, while transfer 7 was playing: the frozen clock counted 56 bytes fewer than the card had played. That is the opposite sign to drift; my guess is a clock held after a stall ("16 seen after a stall or a held poll").
- The card being 54 bytes ahead stays well inside the feed (fed_to +1077 at the sample).

**Compare: 5 bytes differed, in 1 run, at transfer byte 52777, just before ST3's stop reset.**
- The card played 67h where the tap has 80h.
- This is consistent with a stale feed (a guess): the feed wrote that slot ahead of the guest's 8237, then ST3 overwrote its buffer with silence for the stop before its 8237 passed it.
- 5 bytes = 0.25 ms at a stop: not audible. Left as is, reported.

**Card run (12:23):**
- All 6 pass checks PASS.
- 18 transfers. 14 card IRQs, 3.26 s apart: 65001 bytes at 20 kHz, so the card took the DMA at the right rate for about 33 s of song.
- Ring exit "card idle", speed 99%, no errors.
- The person heard no sound.
- The person had just set up a cable. My unconfirmed guess is that the PicoGUS output no longer goes to the speakers. The bridge side matches the sim, which played music.

### 42e. ST3 card run with working speakers: music heard (2026-12-13 12:31)

**Result:** ST3 plays its music on the PicoGUS through the session ring. The person heard it.

**The run:**
- All 6 pass checks PASS.
- 35 transfers (14h E8 FD over the looping 1024-byte buffer). 31 guest IRQs, all from the card's block end, about 3.26 s apart. 10 resets, 4 masked starts.
- 0 back-to-back card writes. 0 bridge writes during a transfer.
- Speed 98%. Slowest access 4.5 ms.
- Ring exit "single cycle still playing": DSP reset on the live channel, 2 ms, finish.

**Post-run script:** dev_sb.ps1's post-run check ran with the -Path fix: no crash, the report was written, no marker.

**Earlier "no sound" runs** (the 12:23 ST3 run and the 12:28 step 5): the cause was the person's USB-powered speakers, which go silent when a splitter also feeds the PC's line-in. The card was never muted.

**Build note:** this run started at 12:31:27 with the build from before the mixer-write logging (rebuilt 12:33-12:34), so it has no "SB mixer write by the game" lines.

### 42f. Line-in levels: DOOM measured; one balance for every program (2026-12-13)

**Recordings** (tools\audiocap, at one fixed Windows Line In level): step1.wav, a full-scale PCM square at voice 04h = AAh, measures -25.1 dBFS RMS. doom-music.wav comes from the `-CardOpl -NoSfx` run; doom-sfx.wav from the `-CardOpl -MusicVol 0` run (music_volume 15, sfx_volume 8, FM FFh, voice AAh).

- DOOM, K-weighted gated loudness (BS.1770): music -38.5, effects -35.9 dBFS, so the effects are +2.6 dB louder. Plain RMS (loudest third): -35.9 and -34.6 dBFS.
- The music recording has no clicks and one 2-3 ms dip every few seconds, most likely note retriggers on the OPL (a guess). The effects recording has no clicks and one dip.

**One setting, not per game** (the person: a general application for everything):

- The card profile `testkit\cards\sb20-picogus.psd1` now holds `Levels = @{ MixerFm = 255; MixerVoice = 170 }`. These moved out of the `Bridge` block; the values are unchanged. dev_sb.ps1 applies them to every program; its `-MixerFm`/`-MixerVoice` switches override them for one run.
- The games' own volumes follow one convention: music at the game's maximum, effects at the game's shipped default.
  - DOOM: music_volume 15, sfx_volume 8.
  - Duke3D and ROTT: still their files' 200/220 until they're measured.
- The `-MusicVol`/`-SfxVol`/`-NoSfx` switches (dev_sb.ps1 and run_test.ps1; DOOM 0-15, Duke3D/ROTT 0-255, written by sb_games.ps1) exist only to make the music-only and effects-only recordings.

**tools\audiocap\levels.ps1:** takes every `<prog>-music.wav` + `<prog>-sfx.wav` pair in a folder and prints each program's K loudness and the difference. It then recommends ONE 04h value that minimises the worst |effects - music| across all the programs, and shows what each program is left with.

- Each 04h nibble step is 3.0 dB (v4.1.1 sbdsp.cpp: (n<<1)|(n>>3) into a 1.5 dB table).
- With DOOM alone it says 99h (-3 dB, leaving -0.4 dB). Not applied: this waits for the Duke3D and ROTT pairs.
- Its K figures match an independent Python check of the same files within 0.2 dB.

**Later, design notes only: a level control.** The person wants a general control, not values per game. An idea:

- A small tray/config tool (or a page in an existing one) with two sliders: FM (26h) and voice (04h), plus master 22h if the card build honours it. It saves to the card profile's Levels, so the next start uses them.
- What is safe to write, and when:
  - At start with the card idle: proven. That is what the bridge does now.
  - During play: a mixer write is a 224h index write plus a 225h data write. On the v4.1.1 firmware these are handled in the port handler with no DSP side effect, and reads have none either. The risks are elsewhere:
    - The bridge's rule against back-to-back card writes: a mixer write must be followed by a read, as the game's writes are.
    - The game's own 224h index: the bridge already tracks it (`sb_mix_idx`) and must restore it after its own write.
  - So a live write could go through the bridge itself, queued and sent between guest accesses, with index save and restore and a read after each write. It must never come from a second program opening the driver while DOSBox-X has it.
  - Until a tool stage proves a mid-transfer mixer write on the card, "live" means: apply at the next start, or with the card idle (no transfer, ring idle).
- Games that write the mixer themselves (SB Pro and later; none of the SB 2.0 set so far): the bridge already logs "SB mixer write by the game". A general control would apply its levels on top of these writes, as a scale, rather than fight them. To be decided once such a game is in the test set.

### 42g. Duke3D and ROTT measured; levels left at stock (2026-12-14)

**Recordings** (tools\audiocap; same Line In level; the runs were clean): duke-music/duke-sfx and rott-music/rott-sfx, made with run_test.ps1 -NoSfx and -MusicVol 0.

- `levels.ps1`, K-weighted, at FM FFh / voice AAh:

  | Program | Music | Effects | Effects minus music |
  |---|---|---|---|
  | DOOM | -38.5 | -35.9 | +2.6 |
  | Duke3D | -44.7 | -31.1 | +13.6 |
  | ROTT | -45.3 | -31.4 | +13.8 |

- So the card's FM music sits about 3-14 dB under the effects at these settings. One 04h value can't level all three: the best (77h) still leaves 6.4 dB.
- Most of the gap is the games' own levels:
  - DOOM's effects were at 8 of 15.
  - The Apogee music is at 200 of 255.
  - The Apogee AdLib driver plays quieter than DOOM's (6.2-6.8 dB under DOOM's music).
- `levels.ps1 -MusicGain/-SfxGain` predicts other game settings: with everything at its maximum, 66h would leave 3.9 dB. These predictions are guesses about each game's volume curve.

**Decision (the person):** "set it to what it should be default ... we shouldn't mess with this", with poor-quality speakers taken as part of what was heard. So everything is stock:

- **Card mixer:** nothing written. The card profile has `Levels = @{}`, and dev_sb.ps1 passes `isa8888 sb mixer fm/voice = -1`.
  - The bridge reads -1 as "do not write": isa8888.cpp maps it to cfg 0, and `sb_mixer_init` skips 0.
  - DOSBox-X's own default for both options is also -1.
- **Doom:** DEFAULT.ORG's music_volume 8 and sfx_volume 8 (dev_sb.ps1 -MusicVol default 15 -> 8).
- **Duke3D / ROTT:** their files' MusicVolume 200 / FXVolume 220, unchanged.
- Kept for later: -MusicVol / -SfxVol / -NoSfx / -MixerFm / -MixerVoice, levels.ps1, audiocap, the tool's mixdump stage, and the recordings.

**What "stock" sounds like:**

- PicoGUS v4.1.1 power-on (sbdsp.cpp `sbdsp_init` -> `sbmixer_reset`): voice 04h = EEh, FM 26h = EEh, master 22h = FFh.
  - Against today's FFh/AAh (the v4.1.1 table, (n<<1)|(n>>3) in 1.5 dB steps: FFh is 31, EEh is 29, AAh is 21): voice EEh is 8 steps above AAh, and FM EEh is 2 steps under FFh.
  - So stock voice is +12 dB over AAh, and FM is -3 dB from FFh.
- Doom's music at 8 instead of 15 is about -5.5 dB (inferred).
- So after a power cycle all PCM effects get much louder relative to the FM music than in today's runs. That is how the card and games ship.
- Until the card is powered off, it still holds today's 26h = FFh and 04h = AAh: nothing writes the mixer now, so the next runs sound like today's apart from Doom's quieter music.

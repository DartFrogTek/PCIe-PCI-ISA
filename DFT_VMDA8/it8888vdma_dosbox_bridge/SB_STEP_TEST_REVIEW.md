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

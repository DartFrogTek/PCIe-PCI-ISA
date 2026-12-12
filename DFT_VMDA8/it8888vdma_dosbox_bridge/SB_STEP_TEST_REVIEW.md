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

**Freeze rule for every step:** hold the power button, then power off at the
wall or PSU switch for 30 s. Boot, and send the newest log named in that step
(the last line names the step that hung). Do not repeat the step.

**Stop rule:** any line starting "STOP:", "FAIL", "SLOW" or "NOT RESPONDING",
or an end line other than the pass line. Send the log and go no further.

### Boot A: the card is in GUS mode now
Start from a fresh boot: no dev_gus_doom, no it8888ctl, nothing else first.

| # | Folder | Command | Pass line | On a stop |
|---|---|---|---|---|
| A1 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -CheckOnly -WhatIf` | lists init, 2x bridge-iowin, cfgwrite 0x60, pgus-check, then "end: check done" (nothing is run) | send the output |
| A2 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -CheckOnly` | "card: protocol 4, firmware 'picogus-gus v4.1.1', boot mode 1, SB port 220h ... IRQ 5 DMA 1", "check OK", "end: check done, nothing written to the card, no freeze" | send `pgus-mode-*.log` and `pgus-check-*.log`; nothing was written to the card. Then shut down (no write this boot) |
| A3 | | **Paste the A2 output and wait for the go-ahead.** Leave the PC on, in the same boot, with no other card commands. | | |
| A4 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -WriteOnly` | "step 1-2: skipped", "check OK", the two pgus-write8 lines, "end: boot mode SB saved, no freeze" | send both logs. A stop before step 4 means nothing was written |
| A5 | | Shut down Windows. Switch off at the wall or PSU switch, wait 30 s, then boot. | | |

If the PC was rebooted between A2 and A4, A4 refuses ("needs the -CheckOnly
run of this same boot first"). In that case start again at A2 on the fresh
boot.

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
| G1 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -BackToGus -CheckOnly` | "firmware 'picogus-sb-dbopl3 v4.1.1', boot mode 5", "check OK", "end: check done" | send both logs |
| G2 | | paste the output and wait for the go-ahead (same boot) | | |
| G3 | P | `powershell -ExecutionPolicy Bypass -File .\pgus_set_sb_mode_safe.ps1 -BackToGus -WriteOnly` | "end: boot mode GUS saved, no freeze" | send both logs |
| G4 | | Shut down, power off at the wall or PSU switch for 30 s, then boot. | | |
| G5 | B | `.\dev_gus_doom.ps1 -NoDoom` (or the usual GUS run) | the usual setup; GUS status port not FF | as usual |

`pgus_set_gus_mode_safe.ps1` is unproven (section 2) and is not part of
this sheet.

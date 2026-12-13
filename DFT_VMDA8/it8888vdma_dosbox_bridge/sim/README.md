# sim: the ISA8888 SB bridge without the card

Nothing in this folder can open the it8888vdma driver.

- `build_simonly_dosbox.cmd`: builds DOSBox-X with `ISA8888_NO_DRIVER` into
  `bin\x64\SimOnly`. That define compiles the win32 backend to stubs, so the
  exe has no device name and no driver code.
- `simrun.ps1`: runs Doom on the simulated card (`[isa8888] backend=sim`,
  `core\isa8888_backend_sim.c`), muted. Before every start it reads the
  SimOnly exe and refuses to run if the exe contains `\\.\IT8888` or
  `IT8888VDMA` (ASCII or UTF-16), or lacks the "simulator-only build" text.
  It starts only that exe, writes its own conf and stops only its own process.
  Output goes to `runs\run-<name>\`: dbx.log, WAV of what was played and what
  a real SB would have played, and screenshots. Options: `-Seconds`, `-Shots`,
  `-DoomArgs`, `-LagUs`, `-AckWait`, `-SelfAck`, `-Baseline` (DOSBox-X's own
  SB, bridge off).
- `build_fake_it8888ctl.cmd`: builds `fakectl\it8888ctl_fake.exe`, which is
  it8888ctl compiled with `IT8888CTL_FAKE` (`tools\it8888ctl\fake\`). Every
  IOCTL goes to the simulated card, and the build deletes the exe if a device
  name is found in it. For dry runs of `sb-step-test`. Environment:
  `IT8888_FAKE_SLOW_MS=N` (one 45 ms card access after N ms) and
  `IT8888_FAKE_ACKWAIT=1` (the card holds each block until its IRQ is
  acknowledged).

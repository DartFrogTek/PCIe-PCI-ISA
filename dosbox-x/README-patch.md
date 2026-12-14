# DOSBox-X with the ISA8888 bridge: how to rebuild it

The DOSBox-X used for the card runs is a local clone of the official project, with a few lines changed and the bridge files added. These files are kept here so that clone can be rebuilt from scratch.

## Upstream

- Repository: https://github.com/joncampbell123/dosbox-x
- Exact commit: `05b0cfa68f9a95aacc0d462e96e3911cd597c98d` (branch master, "Merge pull request #6952 from maron2000/fix_ne2000")

## Files here

- **`dosbox-x-hooks.patch`:** the exact `git diff` of the 4 changed upstream files, made 2026-12-14.
  - It is large because `vs/dosbox-x.vcxproj` was saved with different line endings, so the whole file shows as changed.
  - Checked with `git apply --check -R` against the working clone: OK.
- **`dosbox-x-hooks-readable.patch`:** the same changes with line-ending differences ignored, 79 lines. Use it with `git apply --ignore-whitespace`. It shows what really changed:
  - `src/dosbox.cpp`: declares and calls `ISA8888_AddConfigSection()` (the `[isa8888]` settings).
  - `src/gui/sdlmain.cpp`: declares and calls `ISA8888_Init()`.
  - `src/hardware/Makefile.am`: adds the four bridge sources to `libhardware_a_SOURCES`.
  - `vs/dosbox-x.vcxproj`: adds `isa8888.cpp` and the three `.c` files (compiled as C, no precompiled header) and their headers.
- **`dosbox-x-isa8888-full.patch`** (2026-12-14, NE2000 work): one patch with everything. It holds the same 4 hook changes as the readable patch, plus the 8 bridge files as new files in `src/hardware/`, which adds card = ne2k. Checks done:
  - `git apply --check --ignore-whitespace` on a clean checkout of the upstream commit: OK.
  - `git apply --check -R` against the working clone: OK.
  - With it, nothing needs copying by hand. Apply it, then build.
- **`isa8888-test/`:** the test folder used by the run scripts (configs, games, logs). It is not part of the patch.
  - `isa8888-test/ne2k.conf` is the NE2000 config used by `dev_ne2k.ps1`. It also turns off the DOS idle API (`[dos] dos idle api = false`). With that idle on, mTCP PING hung after its first reply.
  - `isa8888-test/net/MTCP.CFG` is the mTCP starting config. DHCP adds the lease to it. The `net` folder also needs `NE2000.COM` (Crynwr `pktd11.zip`) and the mTCP programs (`mTCP_2026-10-10.zip`). Those are third-party binaries, so they are not kept here.

## Bridge files to copy into `src\hardware`

| In the DOSBox-X clone (`src\hardware\`) | Copy from this repo |
|---|---|
| `isa8888.cpp` | `DFT_VMDA8\it8888vdma_dosbox_bridge\dosbox-x\isa8888.cpp` |
| `isa8888_bridge.c` | `DFT_VMDA8\it8888vdma_dosbox_bridge\core\isa8888_bridge.c` |
| `isa8888_bridge.h` | `DFT_VMDA8\it8888vdma_dosbox_bridge\core\isa8888_bridge.h` |
| `isa8888_backend_win32.c` | `DFT_VMDA8\it8888vdma_dosbox_bridge\core\isa8888_backend_win32.c` |
| `isa8888_backend_win32.h` | `DFT_VMDA8\it8888vdma_dosbox_bridge\core\isa8888_backend_win32.h` |
| `isa8888_backend_sim.c` | `DFT_VMDA8\it8888vdma_dosbox_bridge\core\isa8888_backend_sim.c` |
| `isa8888_backend_sim.h` | `DFT_VMDA8\it8888vdma_dosbox_bridge\core\isa8888_backend_sim.h` |
| `it8888_public.h` | `DFT_VMDA8\it8888vdma_win10_predosbox\driver\public.h` (the driver's header, copied whole; `core\it8888_public.h` only forwards to it with a relative path, so it does not work inside the DOSBox-X tree) |

**State on 2026-12-14 at 02:45:**
- Every copy in the working clone is byte-identical to the file named above, except `isa8888_bridge.c`.
- The repo's `isa8888_bridge.c` is newer: it has the arm-log text fix ("after the guest's SB16 rate (41h …)"), which is not built yet.
- Copy the repo's version.

## Rebuild from a fresh clone (Windows, Visual Studio 2022)

```powershell
cd C:\Users\Neptune\Documents\GitHub
git clone https://github.com/joncampbell123/dosbox-x.git
cd dosbox-x
git checkout 05b0cfa68f9a95aacc0d462e96e3911cd597c98d
git apply --ignore-whitespace ..\PCIe-PCI-ISA\dosbox-x\dosbox-x-hooks-readable.patch
```

Or apply everything in one step (hooks and bridge files) with `git apply --ignore-whitespace ..\PCIe-PCI-ISA\dosbox-x\dosbox-x-isa8888-full.patch`, and skip the copy step below. The full patch is a snapshot from 2026-12-14 12:4x: if the bridge files in this repo are newer, copy them over afterwards.

Then copy the 8 files in the table into `src\hardware\`. Then build from a Developer Command Prompt (or after `vcvars64.bat`):

```bat
cd C:\Users\Neptune\Documents\GitHub\dosbox-x\vs
msbuild dosbox-x.sln /m /nologo /v:m /p:Configuration="Release SDL2" /p:Platform=x64 /p:PlatformToolset=v143
```

This is the same build command used for every DOSBox-X build on 2026-12-13/14. The run scripts look for the result under `bin\x64\Release SDL2\dosbox-x.exe` in that clone.

**If the readable patch does not apply:**
- Try the exact one: `git apply ..\PCIe-PCI-ISA\dosbox-x\dosbox-x-hooks.patch`.
- Or make the four small changes by hand from the readable patch.

**Notes:**
- The checkout `C:\Users\Neptune\Documents\GitHub\dosbox-x` has no remote of the owner's own. Its `origin` is the official repo.
- To keep it on GitHub later, fork joncampbell123/dosbox-x and push a branch to the fork. These files make that optional.

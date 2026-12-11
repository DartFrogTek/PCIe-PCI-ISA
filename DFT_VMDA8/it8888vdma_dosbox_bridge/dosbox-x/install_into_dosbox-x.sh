#!/usr/bin/env bash
# Copy the ISA8888 bridge into a DOSBox-X source tree and wire it in.
#
#   ./install_into_dosbox-x.sh /path/to/dosbox-x
#
# Run it from MSYS2 / Git Bash on Windows (or any Linux shell).  It is safe to
# run again: files are re-copied and the three source edits are skipped when
# they are already there.  Tested against DOSBox-X v2024.03.01.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$here/.."
dbx="${1:?usage: $0 /path/to/dosbox-x}"
hw="$dbx/src/hardware"

for f in "$hw/Makefile.am" "$dbx/src/dosbox.cpp" "$dbx/src/gui/sdlmain.cpp"; do
  [ -f "$f" ] || { echo "not a DOSBox-X tree: missing $f" >&2; exit 1; }
done

cp "$here/isa8888.cpp" "$hw/"
cp "$root/core/isa8888_bridge.c" "$root/core/isa8888_bridge.h" \
   "$root/core/isa8888_backend_win32.c" "$root/core/isa8888_backend_win32.h" "$hw/"
# The driver's IOCTL contract, under the name the backend includes.
cp "$root/../it8888vdma_win10_predosbox/driver/public.h" "$hw/it8888_public.h"
echo "copied bridge sources into $hw"

# 1. build list (autotools / MinGW builds)
if ! grep -q 'isa8888\.cpp' "$hw/Makefile.am"; then
  sed -i 's/^libhardware_a_SOURCES = /libhardware_a_SOURCES = isa8888.cpp isa8888_bridge.c isa8888_backend_win32.c /' "$hw/Makefile.am"
  grep -q 'isa8888\.cpp' "$hw/Makefile.am" || { echo "could not edit Makefile.am" >&2; exit 1; }
  echo "edited src/hardware/Makefile.am"
fi

# 2. [isa8888] config section
f="$dbx/src/dosbox.cpp"
if ! grep -q 'ISA8888_AddConfigSection' "$f"; then
  sed -i '0,/^void DOSBOX_SetupConfigSections(void) {/s//void ISA8888_AddConfigSection(void);\n\n&/' "$f"
  sed -i '0,/^    control->AddSection_line("autoexec",&Null_Init);/s//    ISA8888_AddConfigSection();\n\n&/' "$f"
  [ "$(grep -c 'ISA8888_AddConfigSection' "$f")" = 2 ] || { echo "could not edit dosbox.cpp, see README (manual steps)" >&2; exit 1; }
  echo "edited src/dosbox.cpp"
fi

# 3. device init, after the emulated sound cards so our handlers win
f="$dbx/src/gui/sdlmain.cpp"
if ! grep -q 'ISA8888_Init' "$f"; then
  sed -i '0,/^void DONGLE_Init();/s//&\nvoid ISA8888_Init();/' "$f"
  sed -i '0,/^        DONGLE_Init();/s//&\n        ISA8888_Init();/' "$f"
  [ "$(grep -c 'ISA8888_Init' "$f")" = 2 ] || { echo "could not edit sdlmain.cpp, see README (manual steps)" >&2; exit 1; }
  echo "edited src/gui/sdlmain.cpp"
fi

echo "done. Rebuild DOSBox-X (rerun ./autogen.sh and configure for MinGW builds)."

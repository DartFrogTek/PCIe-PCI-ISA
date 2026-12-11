#!/usr/bin/env bash
# Build and run the bridge core tests against the simulated card (no hardware).
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
${CC:-cc} -std=c99 -g -Wall -Wextra -I../core test_bridge.c ../core/isa8888_bridge.c -o test_bridge
./test_bridge

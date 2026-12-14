#!/bin/sh
# Build and run the bench-01 simulation (no ESP-IDF needed). Prints tables in
# Markdown.
set -eu
cd "$(dirname "$0")/.."
out="../../.tools/bench-01-sim"
mkdir -p ../../.tools
cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -O2 \
   sim/sim.c main/aim.c main/follow.c main/official.c -lm -o "$out"
"$out"

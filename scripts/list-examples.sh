#!/bin/sh
# Print every evo folder: <device>/evo-NN-<function>/ with a sdkconfig.defaults.
# And every bench folder, <device>/bench-NN-<what>/: firmware that compares
# two ways of doing something. It is built and tested like an evo.
set -eu
cd "$(dirname "$0")/.."
find . -mindepth 3 -maxdepth 3 \( -path './*/evo-*/sdkconfig.defaults' -o -path './*/bench-*/sdkconfig.defaults' \) -not -path './.*' -exec dirname {} \; | sed 's|^\./||' | sort

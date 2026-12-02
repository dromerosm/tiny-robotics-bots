#!/bin/sh
# Print every evo folder: <device>/evo-NN-<function>/ with a sdkconfig.defaults.
set -eu
cd "$(dirname "$0")/.."
find . -mindepth 3 -maxdepth 3 -path './*/evo-*/sdkconfig.defaults' -not -path './.*' -exec dirname {} \; | sed 's|^\./||' | sort

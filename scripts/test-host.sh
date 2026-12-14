#!/bin/sh
# Build and run the host unit tests for the portable components (no ESP-IDF needed).
set -eu
cd "$(dirname "$0")/.."
mkdir -p .tools
for test in tests/host/test_*.c; do
  name="$(basename "$test" .c)"
  case "$name" in
    test_pid)  extra="components/tr_pid/tr_pid.c" ; libs="-lm" ;;
    test_aim)  extra="stackchan/evo-18-aim/main/aim.c" ; libs="-lm" ;;
    test_watch) extra="stackchan/evo-19-watch/main/watch.c" ; libs="-lm" ;;
    test_bench) extra="stackchan/bench-01-official/main/official.c stackchan/bench-01-official/main/follow.c" ; libs="-lm" ;;
    *)         extra="" ; libs="" ;;
  esac
  # shellcheck disable=SC2086
  cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -O2 \
     -Icomponents/tr_pid/include \
     "$test" $extra $libs -o ".tools/$name"
  ".tools/$name"
done

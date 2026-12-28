#!/bin/sh
# Coverage-guided fuzzing (libFuzzer) of evo-06-video's network parsers and evo-07-kitchen's HTTP/2
# client, and a differential test of evo-06's SRTP against libSRTP. Linux with clang and libsrtp2 (Debian/Ubuntu: clang libsrtp2-dev).
# Apple's clang has no libFuzzer: on a Mac, run it in a Linux container.
#   scripts/fuzz.sh [seconds per target, default 60]
set -eu
cd "$(dirname "$0")/.."
secs="${1:-60}"
cc="${CC:-clang}"
out=.tools/fuzz
mkdir -p "$out"
flags="-std=c11 -D_DEFAULT_SOURCE -g -O1 -fno-omit-frame-pointer -Itests/host/shim"
san="-fsanitize=address,undefined -fno-sanitize-recover=all"

# Differential test first: it checks that the code being fuzzed computes the right thing.
$cc $flags $san -Wall -Wextra -Werror tests/fuzz/diff_srtp.c -lsrtp2 -o "$out/diff_srtp"
"$out/diff_srtp"

# fuzz_h2 starts from the exchanges of its unit test, which writes them when given a folder.
mkdir -p "$out/corpus_h2"
$cc $flags $san tests/host/test_h2.c cores3-lite/evo-07-kitchen/main/h2core.c -o "$out/seed_h2"
"$out/seed_h2" "$out/corpus_h2" > /dev/null

for t in srtp sctp stun sdp h2; do
  $cc $flags $san -fsanitize=fuzzer -Wall -Wextra -Werror "tests/fuzz/fuzz_$t.c" -o "$out/fuzz_$t"
  mkdir -p "$out/corpus_$t"
  echo "fuzz_$t: ${secs} s"
  "$out/fuzz_$t" -max_total_time="$secs" -max_len=2048 -print_final_stats=1 "$out/corpus_$t" \
    2> "$out/fuzz_$t.log" || { tail -60 "$out/fuzz_$t.log"; exit 1; }
  grep -E "stat::number_of_executed_units|stat::peak_rss_mb" "$out/fuzz_$t.log" | tr '\n' ' '
  grep -E "cov: [0-9]+" "$out/fuzz_$t.log" | tail -1
done
echo "fuzz: no crash, no sanitizer report"

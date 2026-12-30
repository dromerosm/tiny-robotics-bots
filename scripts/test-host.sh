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
    test_timers) extra="cores3-lite/evo-07-kitchen/main/timers.c" ; libs="" ;;
    test_door) extra="cores3-lite/evo-07-kitchen/main/door.c" ; libs="-lm" ;;
    test_pcache) extra="cores3-lite/evo-07-kitchen/main/pcache.c" ; libs="" ;;
    # Its photo effects copy pixels between pictures: with the sanitizers.
    test_fx) extra="cores3-lite/evo-07-kitchen/main/fx.c -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all" ; libs="" ;;
    test_door_nn) extra="cores3-lite/evo-07-kitchen/main/door_nn.c" ; libs="-lm" ;;
    # evo-07-kitchen's parsers read text from the network: with the sanitizers too.
    test_kdata) extra="cores3-lite/evo-07-kitchen/main/kdata.c -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all" ; libs="" ;;
    # Its HTTP/2 client reads frames from the network: the same.
    test_h2) extra="cores3-lite/evo-07-kitchen/main/h2core.c -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all" ; libs="" ;;
    test_backlight) extra="stackchan/evo-21-live/main/backlight.c" ; libs="" ;;
    test_noise) extra="stackchan/evo-21-live/main/noise.c" ; libs="" ;;
    test_font) extra="components/tr_board/tr_font.c -Icomponents/tr_board" ; libs="" ;;
    # evo-06-video's network parsers: built with AddressSanitizer and UndefinedBehaviorSanitizer,
    # against test-only stand-ins for PSA Crypto and ESP-IDF (tests/host/shim).
    test_srtp|test_sctp|test_stun|test_sdp)
               extra="-Itests/host/shim -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all" ; libs="" ;;
    *)         extra="" ; libs="" ;;
  esac
  # shellcheck disable=SC2086
  cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror -O2 \
     -Icomponents/tr_pid/include \
     "$test" $extra $libs -o ".tools/$name"
  ".tools/$name"
done

# stackchan/evo-21-live holds copies. Its talk stack is cores3-lite/evo-06-video's, which is tested
# and fuzzed there, and its aim and watch maths are the files tested above. A copy that changes
# must change in both places, or leave this list.
same() {
  cmp -s "$1" "stackchan/evo-21-live/main/$(basename "$1")" ||
    { echo "error: stackchan/evo-21-live/main/$(basename "$1") differs from $1" >&2; exit 1; }
}
for f in audio.c audio.h cam.c cam.h codec.c codec.h crash.c crash.h crypto_check.c \
         crypto_check.h gc0308_init.h json_text.c json_text.h sctp.c sctp.h sdp.c sdp.h srtp.c \
         srtp.h stun.c stun.h voice.h; do
  same "cores3-lite/evo-06-video/main/$f"
done
diff -rq cores3-lite/evo-06-video/main/third_party stackchan/evo-21-live/main/third_party
same stackchan/evo-18-aim/main/aim.c
same stackchan/evo-18-aim/main/aim.h
same stackchan/evo-19-watch/main/watch.c
same stackchan/evo-19-watch/main/watch.h
echo "copies: ok (21-live)"

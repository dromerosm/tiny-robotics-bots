#!/bin/sh
# bench-01: run a test on the robot. It sets each pair of settings in turn,
# waits, and saves the record.
#
#   ROBOT=http://stackchan.local TOKEN=<token> ./run.sh follow   # 4 minutes
#   ROBOT=http://stackchan.local TOKEN=<token> ./run.sh search   # 6 minutes
#
# follow: one minute each of ours, official, official, ours. The same person
#   moves the same way in each minute.
# search: one minute each of watch, home, idle, idle, home, watch, all with
#   our follow rule. The same person walks past the same way in each minute.
# SECONDS_EACH=60 changes the length of each run. The computer beeps and says
# the name of each run when it starts (macOS "say", if it is there).
# The record goes to bench-<test>-<time>.csv, here. Then: analyze.py <file>.
set -eu
: "${ROBOT:?set ROBOT, for example http://stackchan.local}"
: "${TOKEN:?set TOKEN, the token of the robot}"
test="${1:?usage: run.sh follow|search}"
each="${SECONDS_EACH:-60}"

case "$test" in
  follow) runs="ours,watch official,home official,home ours,watch" ;;
  search) runs="ours,watch ours,home ours,idle ours,idle ours,home ours,watch" ;;
  *) echo "usage: run.sh follow|search" >&2; exit 1 ;;
esac

post() {
  curl -fsS -o /dev/null -X POST -H "X-Token: $TOKEN" "$ROBOT/face?$1"
}
tell() {
  echo "$1"
  if command -v say >/dev/null 2>&1; then say "$1" || true; fi
}

post "follow=1"
for run in $runs; do
  post "bench=$run"
  tell "$run"
  sleep "$each"
done
post "bench=ours,watch"
tell "done"
out="bench-$test-$(date +%Y%m%d-%H%M%S).csv"
curl -fsS -o "$out" "$ROBOT/track.csv"
echo "saved $out"

#!/bin/sh
# Print the evos that a change needs to build and test, one per line.
#
#   scripts/changed-evos.sh <base-commit>   evos touched since <base-commit>
#   scripts/changed-evos.sh                 every evo
#
# CI uses it so that a small change does not build all the evos:
#   - a file inside <device>/evo-*/ builds that evo only;
#   - text and pictures (*.md, *.png, *.jpg, *.svg), docs/, accessories/,
#     tools/, workers/, tests/, parts/, the QEMU build in bala2-fire/emulator/
#     and a few repo files build nothing (CI checks parts/ and QEMU in their
#     own steps, and tests/ in the host tests);
#   - anything else (components/, scripts/, tools.env, the workflows...) is
#     shared, so every evo is built.
# With no base, an unknown base or the all-zero base of a new branch, every
# evo is built.
set -eu
cd "$(dirname "$0")/.."

base="${1:-}"
case "$base" in
"" | 0000000000000000000000000000000000000000)
    exec scripts/list-examples.sh
    ;;
esac
git cat-file -e "$base^{commit}" 2>/dev/null || exec scripts/list-examples.sh

# Three dots: what this branch changed since it left base.
files="$(git diff --name-only "$base...HEAD")"

evos=""
for f in $files; do
    case "$f" in
    *.md | *.png | *.jpg | *.jpeg | *.svg | *.gif | *.mov | *.mp4) continue ;;
    docs/* | */docs/* | accessories/* | tools/* | workers/* | tests/* | parts/*) continue ;;
    bala2-fire/emulator/*) continue ;;
    LICENSE | .gitignore | .editorconfig | .github/dependabot.yml) continue ;;
    .github/ISSUE_TEMPLATE/* | .github/PULL_REQUEST_TEMPLATE*) continue ;;
    */evo-*/*)
        evo="$(echo "$f" | cut -d/ -f1-2)"
        [ -f "$evo/sdkconfig.defaults" ] && evos="$evos
$evo"
        ;;
    *)
        # A shared file: every evo.
        exec scripts/list-examples.sh
        ;;
    esac
done
printf '%s\n' "$evos" | sed '/^$/d' | sort -u

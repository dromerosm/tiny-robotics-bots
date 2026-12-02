#!/bin/sh
# Get the pinned QEMU source into .work/src/qemu.
set -eu
cd "$(dirname "$0")"
. ./versions.env

SRC=.work/src/qemu
# QEMU_LOCAL=1: build the tree in .work/src/qemu as it is (to work on the
# fork before its commit is pushed). Never for a build the site serves.
if [ "${QEMU_LOCAL:-}" = 1 ]; then
  git -C "$SRC" log -1 --format='QEMU_LOCAL: building the local tree at %H, as it is'
  exit 0
fi
if [ ! -d "$SRC/.git" ]; then
  mkdir -p "$SRC"
  git -C "$SRC" init -q
  git -C "$SRC" remote add origin "$QEMU_REPO"
fi
git -C "$SRC" remote set-url origin "$QEMU_REPO"
git -C "$SRC" fetch -q --depth 1 origin "$QEMU_COMMIT"
git -C "$SRC" checkout -q --force FETCH_HEAD
git -C "$SRC" log -1 --format='QEMU source at %H (%cd)'

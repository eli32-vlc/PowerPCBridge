#!/bin/sh
# Compares PowerPCBridge's replacement interpreter with the reference core on
# every freestanding PowerPC guest fixture. Output bytes and process status
# must both match; an optional extra accepted status is not enough here.

set -u

cocaine=$1
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
work=${TMPDIR:-/tmp}/powerpcbridge-core-test.$$
mkdir -p "$work"
trap 'rm -rf "$work"' EXIT

fail=0
count=0
for bin in "$root"/tests/bin/ppc/*; do
  [ -f "$bin" ] || continue
  name=$(basename "$bin")
  count=$((count + 1))

  COCAINE_JIT=0 COCAINE_NO_VIEWER=1 "$cocaine" "$bin" alpha 'two words' 3 \
    >"$work/$name.ref" 2>&1
  ref_status=$?

  POWERPCBRIDGE_PPC_CORE=bridge COCAINE_JIT=0 COCAINE_NO_VIEWER=1 "$cocaine" \
    "$bin" alpha 'two words' 3 >"$work/$name.bridge" 2>&1
  bridge_status=$?

  if [ "$ref_status" -ne "$bridge_status" ] || ! cmp -s "$work/$name.ref" "$work/$name.bridge"; then
    echo "bridge-interpreter mismatch: $name reference=$ref_status bridge=$bridge_status"
    diff -u "$work/$name.ref" "$work/$name.bridge" | sed -n '1,30p'
    fail=1
  fi

  POWERPCBRIDGE_PPC_CORE=bridge COCAINE_NO_VIEWER=1 "$cocaine" \
    "$bin" alpha 'two words' 3 >"$work/$name.jit" 2>&1
  jit_status=$?

  if [ "$ref_status" -ne "$jit_status" ] || ! cmp -s "$work/$name.ref" "$work/$name.jit"; then
    echo "bridge-jit mismatch: $name reference=$ref_status jit=$jit_status"
    diff -u "$work/$name.ref" "$work/$name.jit" | sed -n '1,30p'
    fail=1
  fi
done

if [ "$count" -eq 0 ]; then
  echo 'bridge-core: no PowerPC guest fixtures found'
  exit 1
fi

if [ "$fail" -eq 0 ]; then
  echo "bridge-core: $count PowerPC fixtures match the reference core"
fi
exit "$fail"

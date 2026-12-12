#!/bin/sh
# Runs the freestanding guest socket test both ways: isolated inside the
# system root by default, and connected to the host mDNSResponder when the
# Bonjour bridge is enabled. Exits 77 when no guest binary or host daemon
# socket is available.
set -eu

cocaine=${1:?usage: mdns-bridge.sh <path to cocaine>}
here=$(cd "$(dirname "$0")" && pwd)

if [ ! -S /var/run/mDNSResponder ]; then
  echo "mDNSResponder socket is unavailable"
  exit 77
fi

found=0
fail=0
for bin in "$here"/bin/*/t_mdns; do
  [ -f "$bin" ] || continue
  found=1
  arch=$(basename "$(dirname "$bin")")
  fixture=$(mktemp -d "/tmp/powerpcbridge-mdns-$arch.XXXXXX")
  mkdir -p "$fixture/var/run"

  positive=$fixture/positive.out
  if COCAINE_NO_VIEWER=1 COCAINE_HOST_BONJOUR=1 "$cocaine" --arch "$arch" --sysroot "$fixture" \
      "$bin" >"$positive" 2>&1 && grep -qx "mDNSResponder browse accepted" "$positive"; then
    echo "ok    $arch host mDNSResponder browse"
  else
    echo "FAIL  $arch host mDNSResponder browse"
    cat "$positive"
    fail=1
  fi

  negative=$fixture/negative.out
  set +e
  env -u COCAINE_HOST_BONJOUR COCAINE_NO_VIEWER=1 "$cocaine" --arch "$arch" --sysroot "$fixture" \
    "$bin" >"$negative" 2>&1
  status=$?
  set -e
  if [ "$status" -ne 0 ] && grep -q "connect error = -2" "$negative"; then
    echo "ok    $arch isolated mDNSResponder path"
  else
    echo "FAIL  $arch isolated mDNSResponder path: status $status"
    cat "$negative"
    fail=1
  fi
  rm -rf "$fixture"
done

if [ "$found" -eq 0 ]; then
  echo "no t_mdns guest binary is available"
  exit 77
fi
exit "$fail"

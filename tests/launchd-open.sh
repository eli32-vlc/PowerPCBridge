#!/bin/sh
# Verifies Leopard's /usr/bin/open through Launch Services: coreservicesd must
# reach launchd's spawn request and the requested application must become a
# real guest process. The test is skipped without an imported system root.
set -u

cocaine=$1
root=$2
open=$root/usr/bin/open
calculator=$root/Applications/Calculator.app/Contents/MacOS/Calculator
if [ ! -x "$open" ] || [ ! -x "$calculator" ]; then
  echo "no imported Leopard system root"
  exit 77
fi

work=$(mktemp -d /tmp/powerpcbridge-launchd-open.XXXXXX) || exit 1
trap 'kill "$app" 2>/dev/null; wait "$app" 2>/dev/null; rm -rf "$work"' EXIT

COCAINE_NO_VIEWER=1 COCAINE_DISPLAY=1280x1024 "$cocaine" --sysroot "$root" --prefer-arch ppc --windows \
  "$open" -W /Applications/Calculator.app >"$work/out" 2>"$work/err" &
app=$!
started=no
for second in $(seq 1 30); do
  sleep 1
  for pid in $(pgrep -x cocaine 2>/dev/null); do
    command=$(ps -p "$pid" -o command= 2>/dev/null)
    case "$command" in
      *"--session cocaine.session.$app."*"--argv0 /Applications/Calculator.app/Contents/MacOS/Calculator"*) started=yes; break ;;
    esac
  done
  [ "$started" = yes ] && break
  kill -0 "$app" 2>/dev/null || break
done
kill "$app" 2>/dev/null
wait "$app" 2>/dev/null

if [ "$started" != yes ]; then
  echo "Launch Services did not start Calculator"
  cat "$work/out" "$work/err" 2>/dev/null
  exit 1
fi
echo "Launch Services opened Calculator as a guest process"

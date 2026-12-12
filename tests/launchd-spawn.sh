#!/bin/sh
# Verifies launchd's MIG spawn request end to end through Leopard's own
# libSystem: the request must return a child pid, and the child must run.
set -u

cocaine=$1
root=$2
python=$root/usr/bin/python
libsystem=$root/usr/lib/libSystem.B.dylib
if [ ! -x "$python" ] || [ ! -f "$libsystem" ]; then
  echo "no imported Leopard system root"
  exit 77
fi

result=/tmp/powerpcbridge-launchd-spawn-result
err=/tmp/powerpcbridge-launchd-spawn-error
rm -f "$result" "$err"
trap 'rm -f "$result" "$err"' EXIT

script='import ctypes,time
lib=ctypes.CDLL("/usr/lib/libSystem.B.dylib")
f=lib._spawn_via_launchd
f.argtypes=[ctypes.c_char_p,ctypes.POINTER(ctypes.c_char_p),ctypes.c_void_p,ctypes.c_int]
f.restype=ctypes.c_int
a=(ctypes.c_char_p*4)()
a[0]="/bin/sh"
a[1]="-c"
a[2]="echo spawn-ok > /tmp/powerpcbridge-launchd-spawn-result"
p=f("dev.powerpcbridge.spawn-test",a,None,0)
print("pid %d" % p)
time.sleep(2)'

output=$("$cocaine" --sysroot "$root" --prefer-arch ppc "$python" -c "$script" 2>"$err")
status=$?
if [ $status -ne 0 ]; then
  echo "spawn test process failed: $status"
  cat "$err"
  exit 1
fi
case "$output" in
  "pid "[1-9]*) ;;
  *)
    echo "launchd spawn did not return a child pid: $output"
    cat "$err"
    exit 1
    ;;
esac
if [ "$(cat "$result" 2>/dev/null)" != "spawn-ok" ]; then
  echo "launchd-spawned shell did not run"
  cat "$err"
  exit 1
fi
echo "launchd spawn returned ${output#pid } and the child ran"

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

script='import ctypes,os,time
lib=ctypes.CDLL("/usr/lib/libSystem.B.dylib")
class Attr(ctypes.Structure):
    _fields_=[("spawn_flags",ctypes.c_uint64),("spawn_path",ctypes.c_char_p),
        ("spawn_chdir",ctypes.c_char_p),("spawn_env",ctypes.POINTER(ctypes.c_char_p)),
        ("spawn_umask",ctypes.c_void_p),("spawn_observer_port",ctypes.POINTER(ctypes.c_uint32)),
        ("spawn_binpref",ctypes.c_void_p),("spawn_binpref_cnt",ctypes.c_size_t),
        ("spawn_quarantine",ctypes.c_void_p),("spawn_seatbelt_profile",ctypes.c_char_p),
        ("spawn_seatbelt_flags",ctypes.c_void_p)]
f=lib._spawn_via_launchd
f.argtypes=[ctypes.c_char_p,ctypes.POINTER(ctypes.c_char_p),ctypes.POINTER(Attr),ctypes.c_int]
f.restype=ctypes.c_int
lib.mpm_wait.argtypes=[ctypes.c_uint32,ctypes.POINTER(ctypes.c_int)]
lib.mpm_wait.restype=ctypes.c_int
lib.mpm_uncork_fork.argtypes=[ctypes.c_uint32]
lib.mpm_uncork_fork.restype=ctypes.c_int
a=(ctypes.c_char_p*4)()
a[0]="/bin/sh"
a[1]="-c"
a[2]="sleep 1; echo spawn-ok > /tmp/powerpcbridge-launchd-spawn-result"
observer=ctypes.c_uint32()
attr=Attr()
attr.spawn_flags=1
attr.spawn_observer_port=ctypes.pointer(observer)
p=f("dev.powerpcbridge.spawn-test",a,ctypes.byref(attr),0)
print("pid %d observer %d" % (p,observer.value))
if p <= 0 or not observer.value:
    raise SystemExit(1)
time.sleep(2)
if os.path.exists("/tmp/powerpcbridge-launchd-spawn-result"):
    print("stopped child ran before uncork")
    raise SystemExit(1)
if lib.mpm_uncork_fork(observer.value) != 0:
    print("uncork failed")
    raise SystemExit(1)
status=ctypes.c_int()
if lib.mpm_wait(observer.value,ctypes.byref(status)) != 0:
    print("wait failed")
    raise SystemExit(1)
print("wait status %d" % status.value)'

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
case "$output" in
  *"wait status 0"*) ;;
  *)
    echo "launchd job wait did not report a clean exit: $output"
    exit 1
    ;;
esac
echo "launchd spawn returned a child pid, wait completed, and the child ran"

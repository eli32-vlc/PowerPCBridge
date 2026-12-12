#!/bin/sh
# Verifies SIOCGIFCONF translation in both guest byte orders.
set -eu
cocaine=${1:?usage: ifconf.sh <path to cocaine> [system root]}
root=${2:-$(cd "$(dirname "$0")/../sysroots/10.5" && pwd)}
[ -x "$root/usr/bin/python2.5" ] || exit 77
script='import ctypes,fcntl,socket,sys
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
data=ctypes.create_string_buffer(4096)
class IFC(ctypes.Structure):
    _fields_=[("len",ctypes.c_uint),("buf",ctypes.c_uint)]
conf=IFC(4096,ctypes.addressof(data))
if fcntl.ioctl(s.fileno(),0xc0086924,ctypes.addressof(conf)) or conf.len<=0:
    sys.exit(1)
if not data.raw.startswith("lo0"):
    sys.exit(1)
for request,want in ((0xc0206921,"127.0.0.1"),(0xc0206925,"255.0.0.0")):
    query=ctypes.create_string_buffer("lo0\0"+"\0"*28,32)
    if fcntl.ioctl(s.fileno(),request,query):
        sys.exit(1)
    raw=query.raw
    if ord(raw[17])!=2 or ".".join(str(ord(x)) for x in raw[20:24])!=want:
        sys.exit(1)
print "ifconf ok"'
for arch in ppc i386; do
  answer=$(PYTHONDONTWRITEBYTECODE=1 "$cocaine" --sysroot "$root" --arch "$arch" -- \
    "$root/usr/bin/python2.5" -c "$script" 2>/dev/null) || exit 1
  [ "$answer" = "ifconf ok" ] || exit 1
done

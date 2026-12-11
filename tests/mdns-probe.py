#!/usr/bin/env python3
# Verifies that the host mDNSResponder still speaks the versioned big-endian
# DNS-SD IPC protocol Leopard's clients use. Exits 77 when the daemon socket
# is unavailable, which CTest treats as a skip.

import os
import socket
import struct
import sys

PATH = "/var/run/mDNSResponder"
GETPROPERTY_REQUEST = 13
PROTOCOL_VERSION = 1

if not os.path.exists(PATH):
    print("mDNSResponder socket is unavailable")
    sys.exit(77)

try:
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.settimeout(3)
    sock.connect(PATH)
except OSError as error:
    print(f"could not connect to mDNSResponder: {error}")
    sys.exit(77)


def read_exact(count):
    data = b""
    while len(data) < count:
        chunk = sock.recv(count - len(data))
        if not chunk:
            raise OSError("socket closed")
        data += chunk
    return data


try:
    prop = b"DaemonVersion\0"
    # version, datalen, flags, operation, opaque 64-bit client context, record index.
    header = struct.pack("!IIIIQI", PROTOCOL_VERSION, len(prop), 0, GETPROPERTY_REQUEST, 0, 0)
    sock.sendall(header + prop)
    error = struct.unpack("!I", read_exact(4))[0]
    if error != 0:
        print(f"mDNSResponder rejected the versioned IPC request: error {error}")
        sys.exit(1)
    size = struct.unpack("!I", read_exact(4))[0]
    result = read_exact(size)
    if size != 4:
        print(f"unexpected DaemonVersion size {size}")
        sys.exit(1)
    print(f"mDNSResponder DaemonVersion 0x{struct.unpack('!I', result)[0]:08x}")
finally:
    sock.close()

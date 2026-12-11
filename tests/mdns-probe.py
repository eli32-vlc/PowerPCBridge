#!/usr/bin/env python3
# Verifies that the host mDNSResponder still speaks the versioned big-endian
# DNS-SD IPC protocol Leopard's clients use. Exits 77 when the daemon socket
# is unavailable, which CTest treats as a skip.

import os
import socket
import struct
import sys

PATH = "/var/run/mDNSResponder"
BROWSE_REQUEST = 6
GETPROPERTY_REQUEST = 13
BROWSE_REPLY = 66
REGISTER_REQUEST = 5
LOCAL_ONLY = 0xFFFFFFFF
PROTOCOL_VERSION = 1


def connect():
    if not os.path.exists(PATH):
        print("mDNSResponder socket is unavailable")
        sys.exit(77)
    try:
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        sock.settimeout(3)
        sock.connect(PATH)
        return sock
    except OSError as error:
        print(f"could not connect to mDNSResponder: {error}")
        sys.exit(77)


def read_exact(sock, count):
    data = b""
    while len(data) < count:
        chunk = sock.recv(count - len(data))
        if not chunk:
            raise OSError("socket closed")
        data += chunk
    return data


def ipc_header(operation, length):
    # version, datalen, flags, operation, opaque 64-bit client context, record index.
    return struct.pack("!IIIIQI", PROTOCOL_VERSION, length, 0, operation, 0, 0)


def check_daemon_version():
    sock = connect()
    try:
        prop = b"DaemonVersion\0"
        sock.sendall(ipc_header(GETPROPERTY_REQUEST, len(prop)) + prop)
        error = struct.unpack("!I", read_exact(sock, 4))[0]
        if error != 0:
            print(f"mDNSResponder rejected the versioned IPC request: error {error}")
            sys.exit(1)
        size = struct.unpack("!I", read_exact(sock, 4))[0]
        result = read_exact(sock, size)
        if size != 4:
            print(f"unexpected DaemonVersion size {size}")
            sys.exit(1)
        print(f"mDNSResponder DaemonVersion 0x{struct.unpack('!I', result)[0]:08x}")
    finally:
        sock.close()


def check_browse():
    sock = connect()
    try:
        # flags, interfaceIndex, service type, domain. This is the request a
        # Leopard DNSServiceBrowse client serializes for the meta-service list.
        regtype = b"_services._dns-sd._udp\0"
        domain = b"local\0"
        body = struct.pack("!II", 0, 0) + regtype + domain
        sock.sendall(ipc_header(BROWSE_REQUEST, len(body)) + body)
        error = struct.unpack("!I", read_exact(sock, 4))[0]
        if error != 0:
            print(f"mDNSResponder rejected a Leopard-shaped browse request: error {error}")
            sys.exit(1)

        # Acceptance of the request is the compatibility precondition. If a
        # service is visible on this machine, also verify that the asynchronous
        # reply keeps the Leopard header shape and operation number.
        replies = 0
        sock.settimeout(1)
        while replies < 1:
            try:
                header = read_exact(sock, 28)
            except socket.timeout:
                break
            version, datalen, _, operation, _, _ = struct.unpack("!IIIIQI", header)
            reply = read_exact(sock, datalen)
            if version != PROTOCOL_VERSION or operation != BROWSE_REPLY or datalen < 12:
                print("mDNSResponder browse reply does not match Leopard DNS-SD IPC")
                sys.exit(1)
            reply_error = struct.unpack("!I", reply[8:12])[0]
            if reply_error != 0:
                print(f"mDNSResponder browse failed asynchronously: error {reply_error}")
                sys.exit(1)
            replies += 1
        print(f"mDNSResponder browse accepted ({replies} reply observed)")
    finally:
        sock.close()


def check_register_and_browse():
    # Local-only registration exercises the stateful service path without
    # advertising the throwaway probe service to the rest of the network.
    service_type = b"_ppcbtest._tcp\0"
    domain = b"local\0"
    registration = connect()
    browser = None
    try:
        body = (struct.pack("!II", 0, LOCAL_ONLY) + b"PowerPCBridge Probe\0" + service_type +
                domain + b"\0" + struct.pack("!HH", 1, 0))
        registration.sendall(ipc_header(REGISTER_REQUEST, len(body)) + body)
        error = struct.unpack("!I", read_exact(registration, 4))[0]
        if error != 0:
            print(f"mDNSResponder rejected a Leopard-shaped register request: error {error}")
            sys.exit(1)

        browser = connect()
        body = struct.pack("!II", 0, 0) + service_type + domain
        browser.sendall(ipc_header(BROWSE_REQUEST, len(body)) + body)
        error = struct.unpack("!I", read_exact(browser, 4))[0]
        if error != 0:
            print(f"mDNSResponder rejected the probe service browse: error {error}")
            sys.exit(1)
        header = read_exact(browser, 28)
        version, datalen, _, operation, _, _ = struct.unpack("!IIIIQI", header)
        reply = read_exact(browser, datalen)
        if version != PROTOCOL_VERSION or operation != BROWSE_REPLY or datalen < 12:
            print("mDNSResponder registration browse reply does not match Leopard DNS-SD IPC")
            sys.exit(1)
        reply_error = struct.unpack("!I", reply[8:12])[0]
        if reply_error != 0:
            print(f"mDNSResponder probe service browse failed: error {reply_error}")
            sys.exit(1)
        print("mDNSResponder local service registration and discovery accepted")
    finally:
        if browser is not None:
            browser.close()
        registration.close()


check_daemon_version()
check_browse()
check_register_and_browse()

import base64
import ctypes
import fcntl
import os
import plistlib
import select
import sys
import time
import errno
import zlib
from ctypes import byref, c_float, c_int, c_longlong, c_uint, c_void_p, Structure

cg = ctypes.CDLL("/System/Library/Frameworks/ApplicationServices.framework/Frameworks/CoreGraphics.framework/CoreGraphics")
cf = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
ax = ctypes.CDLL("/System/Library/Frameworks/ApplicationServices.framework/Frameworks/HIServices.framework/HIServices")

class CGRect(Structure):
    _fields_ = [("x", c_float), ("y", c_float), ("w", c_float), ("h", c_float)]

cg.CGWindowListCreateImage.argtypes = [CGRect, c_uint, c_uint, c_uint]
cg.CGWindowListCreateImage.restype = c_void_p
cg.CGImageGetWidth.argtypes = [c_void_p]
cg.CGImageGetWidth.restype = ctypes.c_long
cg.CGImageGetHeight.argtypes = [c_void_p]
cg.CGImageGetHeight.restype = ctypes.c_long
cg.CGImageGetBytesPerRow.argtypes = [c_void_p]
cg.CGImageGetBytesPerRow.restype = ctypes.c_long
cg.CGImageGetDataProvider.argtypes = [c_void_p]
cg.CGImageGetDataProvider.restype = c_void_p
cg.CGDataProviderCopyData.argtypes = [c_void_p]
cg.CGDataProviderCopyData.restype = c_void_p
cf.CFDataGetLength.argtypes = [c_void_p]
cf.CFDataGetLength.restype = ctypes.c_long
cf.CFDataGetBytePtr.argtypes = [c_void_p]
cf.CFDataGetBytePtr.restype = c_void_p

cg.CGSCreateCString.argtypes = [ctypes.c_char_p]
cg.CGSCreateCString.restype = c_void_p
cg.CGSCStringValue.argtypes = [c_void_p]
cg.CGSCStringValue.restype = c_void_p
cf.CFRelease.argtypes = [c_void_p]
cf.CFRetain.argtypes = [c_void_p]
cf.CFRetain.restype = c_void_p
cf.CFStringCreateWithCString.argtypes = [c_void_p, ctypes.c_char_p, c_uint]
cf.CFStringCreateWithCString.restype = c_void_p
cf.CFStringGetLength.argtypes = [c_void_p]
cf.CFStringGetLength.restype = ctypes.c_long
cf.CFStringGetCString.argtypes = [c_void_p, ctypes.c_char_p, ctypes.c_long, c_uint]
cf.CFStringGetCString.restype = c_int
cf.CFArrayGetCount.argtypes = [c_void_p]
cf.CFArrayGetCount.restype = ctypes.c_long
cf.CFArrayGetValueAtIndex.argtypes = [c_void_p, ctypes.c_long]
cf.CFArrayGetValueAtIndex.restype = c_void_p
cf.CFBooleanGetValue.argtypes = [c_void_p]
cf.CFBooleanGetValue.restype = c_int
cf.CFGetTypeID.argtypes = [c_void_p]
cf.CFGetTypeID.restype = ctypes.c_ulong
cf.CFStringGetTypeID.restype = ctypes.c_ulong
cf.CFArrayGetTypeID.restype = ctypes.c_ulong
cf.CFBooleanGetTypeID.restype = ctypes.c_ulong
cf.CFNumberGetTypeID.restype = ctypes.c_ulong
cf.CFNumberGetValue.argtypes = [c_void_p, ctypes.c_long, c_void_p]
cf.CFNumberGetValue.restype = c_int
ax.AXUIElementCreateApplication.argtypes = [c_int]
ax.AXUIElementCreateApplication.restype = c_void_p
ax.AXUIElementCopyAttributeValue.argtypes = [c_void_p, c_void_p, ctypes.POINTER(c_void_p)]
ax.AXUIElementCopyAttributeValue.restype = c_int
ax.AXUIElementPerformAction.argtypes = [c_void_p, c_void_p]
ax.AXUIElementPerformAction.restype = c_int
ax.AXIsProcessTrusted.restype = c_int

UTF8 = 0x08000100

connection = c_int(0)
if cg.CGSNewConnection(0, byref(connection)) or not connection.value:
    connection.value = cg._CGSDefaultConnection()
if not connection.value:
    sys.exit(1)

title_key = cg.CGSCreateCString("kCGSWindowTitle")
if not title_key:
    sys.exit(1)

root_pid = 0
if len(sys.argv) > 1:
    try:
        root_pid = int(sys.argv[1])
    except Exception:
        root_pid = 0


def utf8(value):
    if not value:
        return u""
    raw = ctypes.string_at(value)
    try:
        return unicode(raw, "utf-8", "replace")
    except Exception:
        return raw


def cfs(text):
    if isinstance(text, unicode):
        text = text.encode("utf-8")
    return cf.CFStringCreateWithCString(None, text, UTF8)


def pystr(value):
    if not value:
        return u""
    size = cf.CFStringGetLength(value) * 4 + 1
    buf = ctypes.create_string_buffer(size)
    if not cf.CFStringGetCString(value, buf, size, UTF8):
        return u""
    return buf.value.decode("utf-8", "replace")


def axattr(element, name):
    key = cfs(name)
    value = c_void_p()
    error = ax.AXUIElementCopyAttributeValue(element, key, byref(value))
    cf.CFRelease(key)
    return error, value.value


def scalar(value):
    if not value:
        return None
    typeid = cf.CFGetTypeID(value)
    if typeid == cf.CFStringGetTypeID():
        return pystr(value)
    if typeid == cf.CFBooleanGetTypeID():
        return bool(cf.CFBooleanGetValue(value))
    if typeid == cf.CFNumberGetTypeID():
        number = c_longlong(0)
        if cf.CFNumberGetValue(value, 4, byref(number)):
            return int(number.value)
    return None


def string_attr(element, name):
    error, value = axattr(element, name)
    result = scalar(value)
    if value:
        cf.CFRelease(value)
    return u"" if result is None else result


def retained_array(array):
    result = []
    if not array or cf.CFGetTypeID(array) != cf.CFArrayGetTypeID():
        if array:
            cf.CFRelease(array)
        return result
    for index in range(cf.CFArrayGetCount(array)):
        value = cf.CFArrayGetValueAtIndex(array, index)
        if value:
            result.append(cf.CFRetain(value))
    cf.CFRelease(array)
    return result


def axchildren(element):
    error, value = axattr(element, "AXChildren")
    if error:
        if value:
            cf.CFRelease(value)
        return []
    return retained_array(value)


def axrole(element):
    return string_attr(element, "AXRole")


def read_menu(menu, prefix, refs, depth):
    result = []
    if depth > 6:
        return result
    for index, element in enumerate(axchildren(menu)):
        path = prefix + "/" + str(index)
        title = string_attr(element, "AXTitle")
        enabled = bool(string_attr(element, "AXEnabled"))
        key = string_attr(element, "AXMenuItemCmdChar")
        modifiers = string_attr(element, "AXMenuItemCmdModifiers")
        mark = string_attr(element, "AXMenuItemMarkChar")
        if not isinstance(enabled, bool):
            enabled = bool(enabled)
        entry = {
            "path": path,
            "title": title,
            "enabled": enabled,
            "separator": title == u"",
        }
        if key:
            entry["key"] = key
        if modifiers is not None and not isinstance(modifiers, unicode):
            entry["modifiers"] = modifiers
        if mark:
            entry["marked"] = True
        refs[path] = element
        children = axchildren(element)
        for child in children:
            if axrole(child) == u"AXMenu":
                entry["items"] = read_menu(child, path, refs, depth + 1)
            cf.CFRelease(child)
        result.append(entry)
    return result


def collect_menus(pid, refs):
    if not pid:
        return None
    app = ax.AXUIElementCreateApplication(pid)
    if not app:
        return None
    error, menubar = axattr(app, "AXMenuBar")
    if error or not menubar:
        if menubar:
            cf.CFRelease(menubar)
        cf.CFRelease(app)
        return None
    menus = []
    for index, bar_item in enumerate(axchildren(menubar)):
        title = string_attr(bar_item, "AXTitle")
        enabled = bool(string_attr(bar_item, "AXEnabled"))
        entry = {"title": title, "enabled": enabled, "items": []}
        children = axchildren(bar_item)
        for child in children:
            if axrole(child) == u"AXMenu":
                entry["items"] = read_menu(child, str(index), refs, 0)
            cf.CFRelease(child)
        menus.append(entry)
        cf.CFRelease(bar_item)
    cf.CFRelease(menubar)
    cf.CFRelease(app)
    return {"pid": pid, "menus": menus}


def window_state(wid):
    rect = CGRect()
    level = c_int()
    owner = c_int()
    pid = c_int()
    alpha = c_float()
    if cg.CGSGetScreenRectForWindow(connection.value, wid, byref(rect)):
        return None
    if cg.CGSGetWindowLevel(connection.value, wid, byref(level)):
        return None
    owner_error = cg.CGSGetWindowOwner(connection.value, wid, byref(owner))
    pid_error = -1
    if not owner_error and owner.value:
        pid_error = cg.CGSConnectionGetPID(owner.value, byref(pid))
    alpha_error = cg.CGSGetWindowAlpha(connection.value, wid, byref(alpha))
    title = u""
    value = c_void_p()
    if not cg.CGSGetWindowProperty(connection.value, wid, title_key, byref(value)) and value:
        title = utf8(cg.CGSCStringValue(value))
        cf.CFRelease(value)
    return {
        "id": int(wid),
        "x": float(rect.x),
        "y": float(rect.y),
        "w": float(rect.w),
        "h": float(rect.h),
        "level": int(level.value),
        "owner": int(owner.value) if not owner_error else 0,
        "pid": int(pid.value) if not pid_error else 0,
        "alpha": float(alpha.value) if not alpha_error else 1.0,
        "title": title,
    }


def collect_windows():
    count = c_int()
    if cg.CGSGetOnScreenWindowCount(connection.value, 0, byref(count)) or count.value < 0:
        return None
    ids = (c_uint * max(count.value, 1))()
    listed = c_int()
    if cg.CGSGetOnScreenWindowList(connection.value, 0, count.value, ids, byref(listed)):
        return None
    windows = []
    for index in range(min(count.value, listed.value)):
        state = window_state(ids[index])
        if state is not None:
            windows.append(state)
    return {"windows": windows}


def capture_window_image(wid):
    image = cg.CGWindowListCreateImage(CGRect(float("inf"), float("inf"), 0.0, 0.0), 8, wid, 0)
    if not image:
        return None
    width = cg.CGImageGetWidth(image)
    height = cg.CGImageGetHeight(image)
    rowbytes = cg.CGImageGetBytesPerRow(image)
    provider = cg.CGImageGetDataProvider(image)
    data = cg.CGDataProviderCopyData(provider) if provider else None
    length = cf.CFDataGetLength(data) if data else 0
    if not data or width <= 0 or height <= 0 or rowbytes < width * 4 or length < rowbytes * height:
        if data:
            cf.CFRelease(data)
        cf.CFRelease(image)
        return None
    raw = ctypes.string_at(cf.CFDataGetBytePtr(data), length)
    packed = "".join(raw[y * rowbytes:y * rowbytes + width * 4] for y in range(height))
    cf.CFRelease(data)
    cf.CFRelease(image)
    return {
        "id": int(wid),
        "w": int(width),
        "h": int(height),
        "pixels": base64.b64encode(zlib.compress(packed, 9)),
    }


def capture_candidate(window):
    title = window.get("title", u"")
    if title in (u"Desktop", u"Backstop Menubar", u"Shared Menubar"):
        return False
    if window.get("level", 0) < -1000000000:
        return False
    return True


def emit(prefix, state):
    payload = base64.b64encode(plistlib.writePlistToString(state))
    sys.stdout.write(prefix + payload + "\n")
    sys.stdout.flush()
    return payload


def press_path(path, refs):
    element = refs.get(path)
    if not element:
        return False
    action = cfs("AXPress")
    error = ax.AXUIElementPerformAction(element, action)
    cf.CFRelease(action)
    return error == 0


command_buffer = ""
fcntl.fcntl(0, fcntl.F_SETFL, os.O_NONBLOCK)


def drain_commands(refs):
    global command_buffer
    while select.select([0], [], [], 0)[0]:
        try:
            chunk = os.read(0, 4096)
        except OSError:
            error = sys.exc_info()[1]
            if error.errno in (errno.EAGAIN, errno.EWOULDBLOCK):
                break
            raise
        if not chunk:
            return
        command_buffer += chunk
        while "\n" in command_buffer:
            line, command_buffer = command_buffer.split("\n", 1)
            line = line.strip()
            if line.startswith("P"):
                sys.stdout.write("A" + ("1" if press_path(line[1:], refs) else "0") + "\n")
                sys.stdout.flush()


last_windows = None
last_menus = None
menu_refs = {}
capture_keys = set()
next_menu_scan = 0
application_window_seen = False
while True:
    drain_commands(menu_refs)
    now = time.time()
    state = collect_windows()
    if state is not None:
        for window in state.get("windows", []):
            if window.get("pid") == root_pid:
                application_window_seen = True
        payload = base64.b64encode(plistlib.writePlistToString(state))
        if payload != last_windows:
            sys.stdout.write("W" + payload + "\n")
            sys.stdout.flush()
            last_windows = payload
        for window in state.get("windows", []):
            key = (window.get("id", 0), int(window.get("w", 0)), int(window.get("h", 0)))
            if not key[0] or key in capture_keys or not capture_candidate(window):
                continue
            capture_keys.add(key)
            capture = capture_window_image(key[0])
            if capture is not None:
                emit("C", capture)
            break
    if application_window_seen and now >= next_menu_scan:
        old_refs = menu_refs
        menu_refs = {}
        menus = collect_menus(root_pid, menu_refs)
        for value in old_refs.values():
            cf.CFRelease(value)
        if menus is not None:
            payload = base64.b64encode(plistlib.writePlistToString(menus))
            if payload != last_menus:
                sys.stdout.write("M" + payload + "\n")
                sys.stdout.flush()
                last_menus = payload
        next_menu_scan = now + 0.45
    time.sleep(0.08)

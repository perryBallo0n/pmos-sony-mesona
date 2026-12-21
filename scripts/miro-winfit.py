#!/usr/bin/env python3
"""Lightweight X11 window fitter for Sony Xperia Miro (320x480).
Subscribes to _NET_CLIENT_LIST changes on the root window (zero polling overhead).
For each newly opened normal/dialog window:
  - Clamps oversized WM_NORMAL_HINTS min_width/min_height to fit 320x446 work area
  - Maximizes oversized resizable windows, or resizes/clamps dialogs inside screen
Never fights manual moves/resizes after initial fit.
"""
import ctypes
import fcntl
import os
import re
import select
import signal
import subprocess
import sys
import threading
import time

PID_FILE = "/tmp/miro-winfit.pid"
SCREEN_W = 320
WORK_H = 446       # 480 - 34px bottom panel
MAX_CLIENT_W = 314
MAX_CLIENT_H = 416 # leave room for titlebar (~24px)

x11 = ctypes.CDLL("libX11.so.6")

c_vp = ctypes.c_void_p
c_ul = ctypes.c_ulong
c_l = ctypes.c_long
c_i = ctypes.c_int
c_ui = ctypes.c_uint
c_cp = ctypes.c_char_p

XERR_FUNC = ctypes.CFUNCTYPE(c_i, c_vp, c_vp)

x11.XSetErrorHandler.argtypes = [XERR_FUNC]
x11.XSetErrorHandler.restype = c_vp
x11.XOpenDisplay.argtypes = [c_cp]
x11.XOpenDisplay.restype = c_vp
x11.XDefaultRootWindow.argtypes = [c_vp]
x11.XDefaultRootWindow.restype = c_ul
x11.XInternAtom.argtypes = [c_vp, c_cp, c_i]
x11.XInternAtom.restype = c_ul
x11.XSelectInput.argtypes = [c_vp, c_ul, c_l]
x11.XGetWindowProperty.argtypes = [
    c_vp, c_ul, c_ul, c_l, c_l, c_i, c_ul,
    ctypes.POINTER(c_ul), ctypes.POINTER(c_i),
    ctypes.POINTER(c_ul), ctypes.POINTER(c_ul),
    ctypes.POINTER(c_vp),
]
x11.XGetWindowProperty.restype = c_i
x11.XFree.argtypes = [c_vp]
x11.XGetGeometry.argtypes = [
    c_vp, c_ul, ctypes.POINTER(c_ul),
    ctypes.POINTER(c_i), ctypes.POINTER(c_i),
    ctypes.POINTER(c_ui), ctypes.POINTER(c_ui),
    ctypes.POINTER(c_ui), ctypes.POINTER(c_ui),
]
x11.XGetGeometry.restype = c_i
x11.XTranslateCoordinates.argtypes = [
    c_vp, c_ul, c_ul, c_i, c_i,
    ctypes.POINTER(c_i), ctypes.POINTER(c_i),
    ctypes.POINTER(c_ul),
]
x11.XTranslateCoordinates.restype = c_i
x11.XGetWMNormalHints.argtypes = [c_vp, c_ul, c_vp, ctypes.POINTER(c_l)]
x11.XGetWMNormalHints.restype = c_i
x11.XSetWMNormalHints.argtypes = [c_vp, c_ul, c_vp]
x11.XMoveWindow.argtypes = [c_vp, c_ul, c_i, c_i]
x11.XMoveResizeWindow.argtypes = [c_vp, c_ul, c_i, c_i, c_ui, c_ui]
x11.XSendEvent.argtypes = [c_vp, c_ul, c_i, c_l, c_vp]
x11.XSendEvent.restype = c_i
x11.XFlush.argtypes = [c_vp]
x11.XPending.argtypes = [c_vp]
x11.XPending.restype = c_i
x11.XNextEvent.argtypes = [c_vp, c_vp]
x11.XConnectionNumber.argtypes = [c_vp]
x11.XConnectionNumber.restype = c_i


class XSizeHints(ctypes.Structure):
    _fields_ = [
        ("flags", c_l),
        ("x", c_i), ("y", c_i),
        ("width", c_i), ("height", c_i),
        ("min_width", c_i), ("min_height", c_i),
        ("max_width", c_i), ("max_height", c_i),
        ("width_inc", c_i), ("height_inc", c_i),
        ("min_aspect_x", c_i), ("min_aspect_y", c_i),
        ("max_aspect_x", c_i), ("max_aspect_y", c_i),
        ("base_width", c_i), ("base_height", c_i),
        ("win_gravity", c_i),
    ]


class XClientMessageEvent(ctypes.Structure):
    _fields_ = [
        ("type", c_i), ("serial", c_ul), ("send_event", c_i),
        ("display", c_vp), ("window", c_ul), ("message_type", c_ul),
        ("format", c_i), ("data_l", c_l * 5),
    ]


class XPropertyEvent(ctypes.Structure):
    _fields_ = [
        ("type", c_i), ("serial", c_ul), ("send_event", c_i),
        ("display", c_vp), ("window", c_ul), ("atom", c_ul),
        ("time", c_ul), ("state", c_i),
    ]


class XEvent(ctypes.Union):
    _fields_ = [
        ("type", c_i),
        ("xproperty", XPropertyEvent),
        ("xclient", XClientMessageEvent),
        ("pad", c_l * 24),
    ]


PropertyChangeMask = 1 << 22
SubstructureRedirectMask = 1 << 20
SubstructureNotifyMask = 1 << 19
PropertyNotify = 28
ClientMessage = 33
PMinSize = 1 << 4
XA_ATOM = 4
XA_WINDOW = 33
_NET_WM_STATE_ADD = 1


def _ignore_xerr(_dpy, _err):
    return 0


_xerr_cb = XERR_FUNC(_ignore_xerr)


def get_atom_prop_list(dpy, win, prop, req_type):
    actual_type = c_ul(0)
    actual_fmt = c_i(0)
    nitems = c_ul(0)
    bytes_after = c_ul(0)
    data = c_vp(0)
    r = x11.XGetWindowProperty(
        dpy, win, prop, 0, 1024, 0, req_type,
        ctypes.byref(actual_type), ctypes.byref(actual_fmt),
        ctypes.byref(nitems), ctypes.byref(bytes_after),
        ctypes.byref(data),
    )
    res = []
    if r == 0 and data.value and nitems.value > 0 and actual_fmt.value == 32:
        arr = ctypes.cast(data.value, ctypes.POINTER(c_ul))
        res = [arr[i] for i in range(nitems.value)]
    if data.value:
        x11.XFree(data)
    return res


def main():
    x11.XSetErrorHandler(_xerr_cb)
    dpy = x11.XOpenDisplay(None)
    if not dpy:
        print("[miro-winfit] ERROR: cannot open X display", flush=True)
        sys.exit(1)

    with open(PID_FILE, "w") as f:
        f.write(f"{os.getpid()}\n")

    root = x11.XDefaultRootWindow(dpy)
    a_client_list = x11.XInternAtom(dpy, b"_NET_CLIENT_LIST", 0)
    a_win_type = x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE", 0)
    a_wm_state = x11.XInternAtom(dpy, b"_NET_WM_STATE", 0)
    a_max_h = x11.XInternAtom(dpy, b"_NET_WM_STATE_MAXIMIZED_HORZ", 0)
    a_max_v = x11.XInternAtom(dpy, b"_NET_WM_STATE_MAXIMIZED_VERT", 0)
    a_dialog = x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE_DIALOG", 0)

    skip_types = {
        x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE_DOCK", 0),
        x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE_DESKTOP", 0),
        x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE_SPLASH", 0),
        x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE_POPUP_MENU", 0),
        x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE_DROPDOWN_MENU", 0),
        x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE_TOOLTIP", 0),
        x11.XInternAtom(dpy, b"_NET_WM_WINDOW_TYPE_NOTIFICATION", 0),
    }

    x11.XSelectInput(dpy, root, PropertyChangeMask)
    fitted = set()

    def fit_window(w):
        wtypes = set(get_atom_prop_list(dpy, w, a_win_type, XA_ATOM))
        if wtypes & skip_types:
            return
        is_dialog = (a_dialog in wtypes)

        # Clamp oversized min size hints so xfwm4 can shrink/maximize stubborn dialogs
        hints = XSizeHints()
        supplied = c_l(0)
        if x11.XGetWMNormalHints(dpy, w, ctypes.byref(hints), ctypes.byref(supplied)) != 0:
            if (hints.flags & PMinSize) and (hints.min_width > MAX_CLIENT_W or hints.min_height > MAX_CLIENT_H):
                hints.min_width = min(hints.min_width, MAX_CLIENT_W)
                hints.min_height = min(hints.min_height, MAX_CLIENT_H)
                x11.XSetWMNormalHints(dpy, w, ctypes.byref(hints))

        g_root = c_ul(0)
        gx, gy = c_i(0), c_i(0)
        gw, gh = c_ui(0), c_ui(0)
        gbw, gdepth = c_ui(0), c_ui(0)
        if x11.XGetGeometry(dpy, w, ctypes.byref(g_root), ctypes.byref(gx), ctypes.byref(gy),
                            ctypes.byref(gw), ctypes.byref(gh), ctypes.byref(gbw), ctypes.byref(gdepth)) == 0:
            return

        rx, ry = c_i(0), c_i(0)
        child = c_ul(0)
        x11.XTranslateCoordinates(dpy, w, root, 0, 0, ctypes.byref(rx), ctypes.byref(ry), ctypes.byref(child))

        width, height = int(gw.value), int(gh.value)
        abs_x, abs_y = int(rx.value), int(ry.value)

        if width > SCREEN_W or height > (WORK_H - 20):
            if not is_dialog:
                ev = XEvent()
                ev.xclient.type = ClientMessage
                ev.xclient.send_event = 1
                ev.xclient.display = dpy
                ev.xclient.window = w
                ev.xclient.message_type = a_wm_state
                ev.xclient.format = 32
                ev.xclient.data_l[0] = _NET_WM_STATE_ADD
                ev.xclient.data_l[1] = a_max_h
                ev.xclient.data_l[2] = a_max_v
                ev.xclient.data_l[3] = 1
                ev.xclient.data_l[4] = 0
                x11.XSendEvent(dpy, root, 0, SubstructureRedirectMask | SubstructureNotifyMask, ctypes.byref(ev))
            nw = min(width, MAX_CLIENT_W)
            nh = min(height, MAX_CLIENT_H)
            x11.XMoveResizeWindow(dpy, w, 0, 0, nw, nh)
            print(f"[miro-winfit] fit 0x{w:x} {width}x{height} -> {nw}x{nh}", flush=True)
        elif abs_x < 0 or abs_y < 0 or (abs_x + width) > SCREEN_W or (abs_y + height) > WORK_H:
            nx = max(0, min(abs_x, SCREEN_W - width))
            ny = max(0, min(abs_y, WORK_H - height))
            x11.XMoveWindow(dpy, w, nx, ny)
            print(f"[miro-winfit] move 0x{w:x} ({abs_x},{abs_y}) -> ({nx},{ny})", flush=True)
        x11.XFlush(dpy)

    def scan_clients():
        clients = get_atom_prop_list(dpy, root, a_client_list, XA_WINDOW)
        alive = set(clients)
        fitted.intersection_update(alive)
        for w in clients:
            if w not in fitted:
                fitted.add(w)
                fit_window(w)

    sig_r, sig_w = os.pipe()
    for fd in (sig_r, sig_w):
        fl = fcntl.fcntl(fd, fcntl.F_GETFL)
        fcntl.fcntl(fd, fcntl.F_SETFL, fl | os.O_NONBLOCK)

    def stop_handler(_sig, _frame):
        try:
            os.write(sig_w, b"Q")
        except OSError:
            pass

    signal.signal(signal.SIGTERM, stop_handler)
    signal.signal(signal.SIGINT, stop_handler)

    print(f"[miro-winfit] started pid={os.getpid()}", flush=True)
    scan_clients()

    def start_desktop_mirror():
        src_prefix = "/backdrop/screen0/monitor0/workspace0/"
        dst_prefixes = (
            "/backdrop/screen0/monitordefault/workspace0/",
            "/backdrop/screen0/monitordefault/workspace1/",
        )
        mirrored_keys = {
            "last-image",
            "image-style",
            "color-style",
            "backdrop-cycle-enable",
            "backdrop-cycle-period",
        }
        key_types = {
            "last-image": "string",
            "image-style": "int",
            "color-style": "int",
            "backdrop-cycle-enable": "bool",
            "backdrop-cycle-period": "int",
        }

        def apply_prop(prop, val):
            ptype = key_types.get(prop)
            if not ptype:
                return
            for dp in dst_prefixes:
                subprocess.run(
                    ["xfconf-query", "-c", "xfce4-desktop", "-p", dp + prop, "-n", "-t", ptype, "-s", val],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
                )
            if prop == "last-image":
                subprocess.run(
                    ["xfconf-query", "-c", "xfce4-desktop", "-p", "/backdrop/screen0/monitordefault/image-path", "-n", "-t", "string", "-s", val],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
                )
            elif prop == "image-style":
                subprocess.run(
                    ["xfconf-query", "-c", "xfce4-desktop", "-p", "/backdrop/screen0/monitordefault/image-style", "-n", "-t", "int", "-s", val],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
                )

        def sync_once():
            try:
                subprocess.run(
                    ["xfconf-query", "-c", "xfce4-desktop", "-p", "/backdrop/single-workspace-mode", "-n", "-t", "bool", "-s", "true"],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
                )
                subprocess.run(
                    ["xfconf-query", "-c", "xfce4-desktop", "-p", "/backdrop/single-workspace-number", "-n", "-t", "int", "-s", "0"],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
                )
                subprocess.run(
                    ["xfconf-query", "-c", "xfce4-desktop", "-p", "/backdrop/screen0/monitordefault/image-show", "-n", "-t", "bool", "-s", "true"],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3,
                )
                out = subprocess.check_output(
                    ["xfconf-query", "-c", "xfce4-desktop", "-l", "-v"],
                    text=True, stderr=subprocess.DEVNULL, timeout=3,
                )
                for line in out.splitlines():
                    if line.startswith(src_prefix):
                        m = re.match(r"^(\S+)\s+(.*)$", line)
                        if not m:
                            continue
                        path, val = m.group(1), m.group(2).strip()
                        prop = path[len(src_prefix):]
                        if prop in mirrored_keys and val:
                            apply_prop(prop, val)
            except (OSError, subprocess.SubprocessError):
                pass

        def watcher():
            sync_once()
            while True:
                try:
                    proc = subprocess.Popen(
                        ["xfconf-query", "-c", "xfce4-desktop", "-m"],
                        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                        text=True, bufsize=1,
                    )
                    for line in proc.stdout:
                        line = line.strip()
                        if src_prefix in line:
                            m = re.search(r"(/backdrop/screen0/monitor0/workspace0/[a-zA-Z0-9_-]+)", line)
                            if m:
                                path = m.group(1)
                                prop = path[len(src_prefix):]
                                if prop in mirrored_keys:
                                    try:
                                        val = subprocess.check_output(
                                            ["xfconf-query", "-c", "xfce4-desktop", "-p", path],
                                            text=True, stderr=subprocess.DEVNULL, timeout=3,
                                        ).strip()
                                        if val:
                                            apply_prop(prop, val)
                                            print(f"[miro-winfit] mirror {prop}={val}", flush=True)
                                    except (OSError, subprocess.SubprocessError):
                                        pass
                    proc.wait()
                except (OSError, subprocess.SubprocessError):
                    pass
                time.sleep(2.0)

        t = threading.Thread(target=watcher, daemon=True)
        t.start()

    start_desktop_mirror()

    xfd = x11.XConnectionNumber(dpy)
    ev = XEvent()
    running = True
    try:
        while running:
            try:
                readable, _, _ = select.select([sig_r, xfd], [], [], 10.0)
            except InterruptedError:
                continue
            if sig_r in readable:
                running = False
                break
            need_scan = False
            while x11.XPending(dpy) > 0:
                x11.XNextEvent(dpy, ctypes.byref(ev))
                if ev.type == PropertyNotify and ev.xproperty.atom == a_client_list:
                    need_scan = True
            if need_scan:
                scan_clients()
    finally:
        for fd in (sig_r, sig_w):
            try:
                os.close(fd)
            except OSError:
                pass
        try:
            if os.path.exists(PID_FILE):
                with open(PID_FILE, "r") as f:
                    if f.read().strip() == str(os.getpid()):
                        os.remove(PID_FILE)
        except OSError:
            pass
        print("[miro-winfit] exited", flush=True)


if __name__ == "__main__":
    main()

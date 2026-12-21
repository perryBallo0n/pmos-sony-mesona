#!/usr/bin/env python3
"""Lightweight touch-friendly X11 login & lock screen for Sony Xperia Miro (320x480).
Uses libX11 + software cairo_image_surface + XPutImage (no GTK/PAM/elogind).
Verifies password via setuid-root /usr/local/bin/miro-checkpw.

Signals:
  SIGUSR1: enter LOCKED state (map, raise, grab pointer/keyboard, redraw)
  SIGHUP:  enter SLEEPING state (solid black curtain, grab held, ignore input)
  SIGUSR2: wake from SLEEPING -> LOCKED (redraw clock/battery/PIN UI)
  SIGTERM/SIGINT: clean ungrab, unmap, remove PID file, exit 0
"""
import ctypes
import datetime
import fcntl
import math
import os
import select
import signal
import subprocess
import sys
import time

PID_FILE = "/tmp/miro-lock.pid"
STATE_FILE = "/tmp/miro-lock.state"
POWERD_PID_FILE = "/tmp/miro-powerd.pid"
CHECKPW = "/usr/local/bin/miro-checkpw"
USERNAME = "user"

W, H = 320, 480

x11 = ctypes.CDLL("libX11.so.6")
cairo = ctypes.CDLL("libcairo.so.2")

c_vp = ctypes.c_void_p
c_ul = ctypes.c_ulong
c_l = ctypes.c_long
c_i = ctypes.c_int
c_ui = ctypes.c_uint
c_d = ctypes.c_double
c_cp = ctypes.c_char_p

x11.XOpenDisplay.argtypes = [c_cp]
x11.XOpenDisplay.restype = c_vp
x11.XDefaultScreen.argtypes = [c_vp]
x11.XDefaultScreen.restype = c_i
x11.XDefaultRootWindow.argtypes = [c_vp]
x11.XDefaultRootWindow.restype = c_ul
x11.XDefaultVisual.argtypes = [c_vp, c_i]
x11.XDefaultVisual.restype = c_vp
x11.XDefaultDepth.argtypes = [c_vp, c_i]
x11.XDefaultDepth.restype = c_i
x11.XCreateWindow.argtypes = [c_vp, c_ul, c_i, c_i, c_ui, c_ui, c_ui, c_i, c_ui, c_vp, c_ul, c_vp]
x11.XCreateWindow.restype = c_ul
x11.XCreateGC.argtypes = [c_vp, c_ul, c_ul, c_vp]
x11.XCreateGC.restype = c_vp
x11.XCreateImage.argtypes = [c_vp, c_vp, c_ui, c_i, c_i, c_vp, c_ui, c_ui, c_i, c_i]
x11.XCreateImage.restype = c_vp
x11.XPutImage.argtypes = [c_vp, c_ul, c_vp, c_vp, c_i, c_i, c_i, c_i, c_ui, c_ui]
x11.XPutImage.restype = c_i
x11.XMapRaised.argtypes = [c_vp, c_ul]
x11.XRaiseWindow.argtypes = [c_vp, c_ul]
x11.XUnmapWindow.argtypes = [c_vp, c_ul]
x11.XFlush.argtypes = [c_vp]
x11.XPending.argtypes = [c_vp]
x11.XPending.restype = c_i
x11.XNextEvent.argtypes = [c_vp, c_vp]
x11.XConnectionNumber.argtypes = [c_vp]
x11.XConnectionNumber.restype = c_i
x11.XGrabPointer.argtypes = [c_vp, c_ul, c_i, c_ui, c_i, c_i, c_ul, c_ul, c_ul]
x11.XGrabPointer.restype = c_i
x11.XUngrabPointer.argtypes = [c_vp, c_ul]
x11.XGrabKeyboard.argtypes = [c_vp, c_ul, c_i, c_i, c_i, c_ul]
x11.XGrabKeyboard.restype = c_i
x11.XUngrabKeyboard.argtypes = [c_vp, c_ul]
x11.XLookupString.argtypes = [c_vp, c_cp, c_i, ctypes.POINTER(c_ul), c_vp]
x11.XLookupString.restype = c_i

cairo.cairo_image_surface_create.argtypes = [c_i, c_i, c_i]
cairo.cairo_image_surface_create.restype = c_vp
cairo.cairo_image_surface_get_data.argtypes = [c_vp]
cairo.cairo_image_surface_get_data.restype = c_vp
cairo.cairo_image_surface_get_stride.argtypes = [c_vp]
cairo.cairo_image_surface_get_stride.restype = c_i
cairo.cairo_create.argtypes = [c_vp]
cairo.cairo_create.restype = c_vp
cairo.cairo_destroy.argtypes = [c_vp]
cairo.cairo_surface_flush.argtypes = [c_vp]
cairo.cairo_set_source_rgb.argtypes = [c_vp, c_d, c_d, c_d]
cairo.cairo_set_line_width.argtypes = [c_vp, c_d]
cairo.cairo_rectangle.argtypes = [c_vp, c_d, c_d, c_d, c_d]
cairo.cairo_new_sub_path.argtypes = [c_vp]
cairo.cairo_arc.argtypes = [c_vp, c_d, c_d, c_d, c_d, c_d]
cairo.cairo_close_path.argtypes = [c_vp]
cairo.cairo_fill.argtypes = [c_vp]
cairo.cairo_stroke.argtypes = [c_vp]
cairo.cairo_move_to.argtypes = [c_vp, c_d, c_d]
cairo.cairo_select_font_face.argtypes = [c_vp, c_cp, c_i, c_i]
cairo.cairo_set_font_size.argtypes = [c_vp, c_d]
cairo.cairo_show_text.argtypes = [c_vp, c_cp]


class XTextExtents(ctypes.Structure):
    _fields_ = [
        ("x_bearing", c_d), ("y_bearing", c_d),
        ("width", c_d), ("height", c_d),
        ("x_advance", c_d), ("y_advance", c_d),
    ]


cairo.cairo_text_extents.argtypes = [c_vp, c_cp, ctypes.POINTER(XTextExtents)]


class XSetWindowAttributes(ctypes.Structure):
    _fields_ = [
        ("background_pixmap", c_ul),
        ("background_pixel", c_ul),
        ("border_pixmap", c_ul),
        ("border_pixel", c_ul),
        ("bit_gravity", c_i),
        ("win_gravity", c_i),
        ("backing_store", c_i),
        ("backing_planes", c_ul),
        ("backing_pixel", c_ul),
        ("save_under", c_i),
        ("event_mask", c_l),
        ("do_not_propagate_mask", c_l),
        ("override_redirect", c_i),
        ("colormap", c_ul),
        ("cursor", c_ul),
    ]


class XButtonEvent(ctypes.Structure):
    _fields_ = [
        ("type", c_i), ("serial", c_ul), ("send_event", c_i), ("display", c_vp),
        ("window", c_ul), ("root", c_ul), ("subwindow", c_ul), ("time", c_ul),
        ("x", c_i), ("y", c_i), ("x_root", c_i), ("y_root", c_i),
        ("state", c_ui), ("button", c_ui), ("same_screen", c_i),
    ]


class XEvent(ctypes.Union):
    _fields_ = [("type", c_i), ("xbutton", XButtonEvent), ("pad", c_l * 24)]


# X11 constants
KeyPress = 2
ButtonPress = 4
ButtonRelease = 5
Expose = 12
VisibilityNotify = 15

KeyPressMask = 1 << 0
ButtonPressMask = 1 << 2
ButtonReleaseMask = 1 << 3
ExposureMask = 1 << 15
VisibilityChangeMask = 1 << 16

CWBackPixel = 1 << 1
CWOverrideRedirect = 1 << 9
CWEventMask = 1 << 11

GrabModeAsync = 1
CurrentTime = 0
InputOutput = 1

CAIRO_FORMAT_ARGB32 = 0
CAIRO_FONT_WEIGHT_NORMAL = 0
CAIRO_FONT_WEIGHT_BOLD = 1

STATE_UNLOCKED = 0
STATE_LOCKED = 1
STATE_SLEEPING = 2


def read_sysfs_str(path, default=""):
    try:
        with open(path, "r") as f:
            return f.read().strip()
    except OSError:
        return default


def get_wifi_label():
    carrier = read_sysfs_str("/sys/class/net/wlan0/carrier", "0")
    return "Wi-Fi" if carrier == "1" else "Offline"


def get_battery_label():
    cap = read_sysfs_str("/sys/class/power_supply/battery/capacity", "")
    st = read_sysfs_str("/sys/class/power_supply/battery/status", "")
    if not cap:
        return ""
    suffix = "+" if st == "Charging" else ""
    return f"{cap}%{suffix}"


def round_rect(cr, x, y, w, h, r):
    cairo.cairo_new_sub_path(cr)
    cairo.cairo_arc(cr, x + w - r, y + r, r, -math.pi / 2.0, 0.0)
    cairo.cairo_arc(cr, x + w - r, y + h - r, r, 0.0, math.pi / 2.0)
    cairo.cairo_arc(cr, x + r, y + h - r, r, math.pi / 2.0, math.pi)
    cairo.cairo_arc(cr, x + r, y + r, r, math.pi, 3.0 * math.pi / 2.0)
    cairo.cairo_close_path(cr)


def draw_centered_text(cr, text, cx, cy, size, color, bold=False):
    cairo.cairo_select_font_face(cr, b"Sans", 0, CAIRO_FONT_WEIGHT_BOLD if bold else CAIRO_FONT_WEIGHT_NORMAL)
    cairo.cairo_set_font_size(cr, float(size))
    ext = XTextExtents()
    tb = text.encode("utf-8")
    cairo.cairo_text_extents(cr, tb, ctypes.byref(ext))
    x = cx - (ext.width / 2.0 + ext.x_bearing)
    y = cy - (ext.height / 2.0 + ext.y_bearing)
    cairo.cairo_set_source_rgb(cr, *color)
    cairo.cairo_move_to(cr, x, y)
    cairo.cairo_show_text(cr, tb)


def draw_left_text(cr, text, x, baseline_y, size, color, bold=False):
    cairo.cairo_select_font_face(cr, b"Sans", 0, CAIRO_FONT_WEIGHT_BOLD if bold else CAIRO_FONT_WEIGHT_NORMAL)
    cairo.cairo_set_font_size(cr, float(size))
    cairo.cairo_set_source_rgb(cr, *color)
    cairo.cairo_move_to(cr, float(x), float(baseline_y))
    cairo.cairo_show_text(cr, text.encode("utf-8"))


def draw_right_text(cr, text, right_x, baseline_y, size, color, bold=False):
    cairo.cairo_select_font_face(cr, b"Sans", 0, CAIRO_FONT_WEIGHT_BOLD if bold else CAIRO_FONT_WEIGHT_NORMAL)
    cairo.cairo_set_font_size(cr, float(size))
    ext = XTextExtents()
    tb = text.encode("utf-8")
    cairo.cairo_text_extents(cr, tb, ctypes.byref(ext))
    cairo.cairo_set_source_rgb(cr, *color)
    cairo.cairo_move_to(cr, float(right_x) - ext.x_advance, float(baseline_y))
    cairo.cairo_show_text(cr, tb)


class MiroLock:
    def __init__(self, start_locked=False):
        self.dpy = None
        for _ in range(25):
            self.dpy = x11.XOpenDisplay(None)
            if self.dpy:
                break
            time.sleep(0.25)
        if not self.dpy:
            print("[miro-lock] ERROR: cannot open X display", flush=True)
            sys.exit(1)

        self.screen = x11.XDefaultScreen(self.dpy)
        self.root = x11.XDefaultRootWindow(self.dpy)
        self.visual = x11.XDefaultVisual(self.dpy, self.screen)
        self.depth = x11.XDefaultDepth(self.dpy, self.screen)

        attrs = XSetWindowAttributes()
        attrs.background_pixel = 0x000000
        attrs.override_redirect = 1
        attrs.event_mask = (
            ExposureMask | VisibilityChangeMask |
            ButtonPressMask | ButtonReleaseMask | KeyPressMask
        )
        mask = CWBackPixel | CWOverrideRedirect | CWEventMask
        self.win = x11.XCreateWindow(
            self.dpy, self.root, 0, 0, W, H, 0,
            self.depth, InputOutput, self.visual, mask, ctypes.byref(attrs)
        )
        self.gc = x11.XCreateGC(self.dpy, self.win, 0, None)
        self.surf = cairo.cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H)
        self.data = cairo.cairo_image_surface_get_data(self.surf)
        self.stride = cairo.cairo_image_surface_get_stride(self.surf)
        self.cr = cairo.cairo_create(self.surf)
        self.ximg = x11.XCreateImage(
            self.dpy, self.visual, self.depth, 2, 0, self.data, W, H, 32, self.stride
        )

        self.state = STATE_UNLOCKED
        self.pw = ""
        self.err_until = 0.0
        self.pressed_key = None
        self.pressed_until = 0.0
        self.raise_until = 0.0
        self.grabbed = False
        self.buttons = self._build_buttons()

        with open(PID_FILE, "w") as f:
            f.write(f"{os.getpid()}\n")

        self.sig_r, self.sig_w = os.pipe()
        for fd in (self.sig_r, self.sig_w):
            fl = fcntl.fcntl(fd, fcntl.F_GETFL)
            fcntl.fcntl(fd, fcntl.F_SETFL, fl | os.O_NONBLOCK)

        signal.signal(signal.SIGUSR1, self._make_sig(b"L"))
        signal.signal(signal.SIGHUP, self._make_sig(b"S"))
        signal.signal(signal.SIGUSR2, self._make_sig(b"W"))
        signal.signal(signal.SIGTERM, self._make_sig(b"Q"))
        signal.signal(signal.SIGINT, self._make_sig(b"Q"))

        print(f"[miro-lock] started pid={os.getpid()} start_locked={start_locked}", flush=True)
        if start_locked:
            self.enter_locked()
        else:
            self._write_state("unlocked")

    def _make_sig(self, byte):
        def handler(_signum, _frame):
            try:
                os.write(self.sig_w, byte)
            except OSError:
                pass
        return handler

    def _build_buttons(self):
        btns = []
        rows = [
            ["1", "2", "3"],
            ["4", "5", "6"],
            ["7", "8", "9"],
            ["DEL", "0", "OK"],
        ]
        x0, y0 = 24, 184
        bw, bh = 86, 52
        gx, gy = 7, 8
        for r, row in enumerate(rows):
            for c, label in enumerate(row):
                bx = x0 + c * (bw + gx)
                by = y0 + r * (bh + gy)
                btns.append((label, bx, by, bw, bh))
        btns.append(("CLEAR", 24, 434, 132, 36))
        btns.append(("SLEEP", 164, 434, 132, 36))
        return btns

    def _grab(self):
        if self.grabbed:
            return
        pmask = ButtonPressMask | ButtonReleaseMask
        p_ok = False
        k_ok = False
        for _ in range(10):
            if not p_ok:
                r = x11.XGrabPointer(
                    self.dpy, self.win, 0, pmask, GrabModeAsync, GrabModeAsync,
                    self.win, 0, CurrentTime
                )
                p_ok = (r == 0)
            if not k_ok:
                r = x11.XGrabKeyboard(
                    self.dpy, self.win, 0, GrabModeAsync, GrabModeAsync, CurrentTime
                )
                k_ok = (r == 0)
            if p_ok and k_ok:
                break
            time.sleep(0.05)
        self.grabbed = p_ok or k_ok

    def _ungrab(self):
        x11.XUngrabPointer(self.dpy, CurrentTime)
        x11.XUngrabKeyboard(self.dpy, CurrentTime)
        self.grabbed = False

    def _write_state(self, label):
        try:
            with open(STATE_FILE, "w") as f:
                f.write(label + "\n")
        except OSError:
            pass

    def enter_locked(self):
        self.state = STATE_LOCKED
        self._write_state("locked")
        self.pw = ""
        self.err_until = 0.0
        self.pressed_key = None
        self.raise_until = time.monotonic() + 15.0
        x11.XMapRaised(self.dpy, self.win)
        x11.XFlush(self.dpy)
        self._grab()
        self.render()

    def enter_sleeping(self):
        self.state = STATE_SLEEPING
        self._write_state("locked")
        self.pw = ""
        self.err_until = 0.0
        self.pressed_key = None
        x11.XMapRaised(self.dpy, self.win)
        self._grab()
        self.render()

    def wake_to_locked(self):
        if self.state == STATE_UNLOCKED:
            return
        self.enter_locked()

    def unlock(self):
        self.pw = ""
        self.err_until = 0.0
        self.pressed_key = None
        self.state = STATE_UNLOCKED
        self._write_state("unlocked")
        self._ungrab()
        x11.XUnmapWindow(self.dpy, self.win)
        x11.XFlush(self.dpy)

    def render(self):
        cr = self.cr
        if self.state == STATE_SLEEPING:
            cairo.cairo_set_source_rgb(cr, 0.0, 0.0, 0.0)
            cairo.cairo_rectangle(cr, 0, 0, W, H)
            cairo.cairo_fill(cr)
            self._blit()
            return

        # Background gradient-like layered dark theme
        cairo.cairo_set_source_rgb(cr, 0.07, 0.09, 0.13)
        cairo.cairo_rectangle(cr, 0, 0, W, H)
        cairo.cairo_fill(cr)

        # Top status bar
        cairo.cairo_set_source_rgb(cr, 0.04, 0.06, 0.09)
        cairo.cairo_rectangle(cr, 0, 0, W, 26)
        cairo.cairo_fill(cr)
        wifi = get_wifi_label()
        wcol = (0.35, 0.85, 0.55) if wifi == "Wi-Fi" else (0.55, 0.58, 0.65)
        draw_left_text(cr, wifi, 10, 17, 11, wcol, bold=True)
        bat = get_battery_label()
        if bat:
            draw_right_text(cr, bat, W - 10, 17, 11, (0.85, 0.88, 0.92), bold=False)

        # Clock, date, user
        now = datetime.datetime.now()
        draw_centered_text(cr, now.strftime("%H:%M"), W / 2.0, 62, 42, (0.95, 0.97, 1.0), bold=True)
        draw_centered_text(cr, now.strftime("%a, %d %b"), W / 2.0, 96, 13, (0.64, 0.70, 0.78))
        draw_centered_text(cr, f"{USERNAME} @ xperia-miro", W / 2.0, 118, 12, (0.38, 0.68, 0.96), bold=True)

        # Password display box
        show_err = time.monotonic() < self.err_until
        round_rect(cr, 24, 134, 272, 38, 8)
        cairo.cairo_set_source_rgb(cr, 0.11, 0.14, 0.20)
        cairo.cairo_fill(cr)
        round_rect(cr, 24, 134, 272, 38, 8)
        cairo.cairo_set_line_width(cr, 1.5)
        if show_err:
            cairo.cairo_set_source_rgb(cr, 0.92, 0.30, 0.30)
        else:
            cairo.cairo_set_source_rgb(cr, 0.24, 0.31, 0.42)
        cairo.cairo_stroke(cr)

        if show_err:
            draw_centered_text(cr, "Wrong password", W / 2.0, 153, 13, (0.96, 0.42, 0.42), bold=True)
        elif not self.pw:
            draw_centered_text(cr, "Enter PIN", W / 2.0, 153, 13, (0.48, 0.54, 0.63))
        else:
            count = min(len(self.pw), 14)
            step = 16.0
            start_x = (W / 2.0) - ((count - 1) * step) / 2.0
            cairo.cairo_set_source_rgb(cr, 0.90, 0.95, 1.0)
            for i in range(count):
                cairo.cairo_new_sub_path(cr)
                cairo.cairo_arc(cr, start_x + i * step, 153.0, 4.8, 0.0, 2.0 * math.pi)
                cairo.cairo_fill(cr)

        # Keypad buttons
        highlight = self.pressed_key if time.monotonic() < self.pressed_until else None
        for label, bx, by, bw, bh in self.buttons:
            is_hl = (highlight == label)
            round_rect(cr, bx, by, bw, bh, 9)
            if label == "OK":
                cairo.cairo_set_source_rgb(cr, *( (0.28, 0.72, 0.46) if is_hl else (0.16, 0.56, 0.34) ))
                tcol = (0.96, 0.99, 0.97)
                fsize = 16
            elif label == "DEL":
                cairo.cairo_set_source_rgb(cr, *( (0.34, 0.22, 0.24) if is_hl else (0.22, 0.16, 0.19) ))
                tcol = (0.95, 0.78, 0.78)
                fsize = 14
            elif label in ("CLEAR", "SLEEP"):
                cairo.cairo_set_source_rgb(cr, *( (0.25, 0.31, 0.41) if is_hl else (0.13, 0.17, 0.24) ))
                tcol = (0.82, 0.87, 0.94) if label == "CLEAR" else (0.95, 0.82, 0.50)
                fsize = 13
            else:
                cairo.cairo_set_source_rgb(cr, *( (0.28, 0.36, 0.49) if is_hl else (0.14, 0.18, 0.26) ))
                tcol = (0.94, 0.96, 1.0)
                fsize = 20
            cairo.cairo_fill(cr)

            round_rect(cr, bx, by, bw, bh, 9)
            cairo.cairo_set_line_width(cr, 1.0)
            cairo.cairo_set_source_rgb(cr, 0.25, 0.32, 0.44)
            cairo.cairo_stroke(cr)

            txt = "Clear" if label == "CLEAR" else ("Sleep" if label == "SLEEP" else label)
            draw_centered_text(cr, txt, bx + bw / 2.0, by + bh / 2.0, fsize, tcol, bold=True)

        self._blit()

    def _blit(self):
        cairo.cairo_surface_flush(self.surf)
        x11.XPutImage(self.dpy, self.win, self.gc, self.ximg, 0, 0, 0, 0, W, H)
        x11.XFlush(self.dpy)

    def _try_unlock(self):
        if not self.pw:
            return
        try:
            res = subprocess.run(
                [CHECKPW, USERNAME],
                input=(self.pw + "\n").encode("utf-8"),
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=5,
            )
            ok = (res.returncode == 0)
        except (OSError, subprocess.SubprocessError):
            ok = False

        if ok:
            self.unlock()
        else:
            self.pw = ""
            self.err_until = time.monotonic() + 1.5
            self.render()

    def _trigger_sleep(self):
        try:
            with open(POWERD_PID_FILE, "r") as f:
                pid = int(f.read().strip())
            os.kill(pid, signal.SIGUSR1)
        except (OSError, ValueError):
            pass

    def _handle_tap(self, x, y):
        if self.state != STATE_LOCKED:
            return
        for label, bx, by, bw, bh in self.buttons:
            if bx <= x <= bx + bw and by <= y <= by + bh:
                self.pressed_key = label
                self.pressed_until = time.monotonic() + 0.14
                if label == "OK":
                    self._try_unlock()
                    return
                elif label == "DEL":
                    self.pw = self.pw[:-1]
                    self.err_until = 0.0
                elif label == "CLEAR":
                    self.pw = ""
                    self.err_until = 0.0
                elif label == "SLEEP":
                    self.pressed_key = None
                    self._trigger_sleep()
                    return
                else:
                    if len(self.pw) < 32:
                        self.pw += label
                    self.err_until = 0.0
                self.render()
                return

    def _handle_key(self, ev):
        if self.state != STATE_LOCKED:
            return
        buf = ctypes.create_string_buffer(16)
        ks = c_ul(0)
        n = x11.XLookupString(ctypes.byref(ev), buf, 16, ctypes.byref(ks), None)
        sym = ks.value
        if sym in (0xFF0D, 0xFF8D):  # Return / KP_Enter
            self._try_unlock()
        elif sym == 0xFF08:  # BackSpace
            self.pw = self.pw[:-1]
            self.err_until = 0.0
            self.render()
        elif sym == 0xFF1B:  # Escape
            self.pw = ""
            self.err_until = 0.0
            self.render()
        elif n > 0:
            ch = buf.value.decode("ascii", errors="ignore")
            if ch and 32 <= ord(ch[0]) <= 126 and len(self.pw) < 32:
                self.pw += ch[0]
                self.err_until = 0.0
                self.render()

    def run(self):
        xfd = x11.XConnectionNumber(self.dpy)
        ev = XEvent()
        last_refresh = time.monotonic()
        last_raise = 0.0
        running = True
        try:
            while running:
                now = time.monotonic()
                timeout = 5.0
                if self.state == STATE_LOCKED:
                    if now < self.err_until or now < self.pressed_until:
                        timeout = 0.16
                    elif now < self.raise_until:
                        timeout = 1.0
                    else:
                        timeout = 15.0

                try:
                    readable, _, _ = select.select([self.sig_r, xfd], [], [], timeout)
                except InterruptedError:
                    continue

                if self.sig_r in readable:
                    try:
                        data = os.read(self.sig_r, 64)
                    except OSError:
                        data = b""
                    for b in data:
                        if b == ord("L"):
                            self.enter_locked()
                        elif b == ord("S"):
                            self.enter_sleeping()
                        elif b == ord("W"):
                            self.wake_to_locked()
                        elif b == ord("Q"):
                            running = False
                            break

                while x11.XPending(self.dpy) > 0:
                    x11.XNextEvent(self.dpy, ctypes.byref(ev))
                    t = ev.type
                    if t == ButtonPress:
                        self._handle_tap(ev.xbutton.x, ev.xbutton.y)
                    elif t == KeyPress:
                        self._handle_key(ev)
                    elif t == Expose:
                        if self.state != STATE_UNLOCKED:
                            self.render()
                    elif t == VisibilityNotify:
                        if self.state != STATE_UNLOCKED:
                            x11.XRaiseWindow(self.dpy, self.win)
                            x11.XFlush(self.dpy)

                now = time.monotonic()
                if self.state == STATE_LOCKED:
                    if now < self.raise_until and (now - last_raise) >= 1.0:
                        x11.XRaiseWindow(self.dpy, self.win)
                        x11.XFlush(self.dpy)
                        last_raise = now
                    need_redraw = False
                    if self.err_until > 0.0 and now >= self.err_until:
                        self.err_until = 0.0
                        need_redraw = True
                    if self.pressed_key is not None and now >= self.pressed_until:
                        self.pressed_key = None
                        need_redraw = True
                    if (now - last_refresh) >= 15.0:
                        need_redraw = True
                    if need_redraw:
                        last_refresh = now
                        self.render()
        finally:
            self._ungrab()
            x11.XUnmapWindow(self.dpy, self.win)
            x11.XFlush(self.dpy)
            for fd in (self.sig_r, self.sig_w):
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
            print("[miro-lock] exited cleanly", flush=True)


if __name__ == "__main__":
    start_locked = ("--start-locked" in sys.argv[1:])
    MiroLock(start_locked=start_locked).run()

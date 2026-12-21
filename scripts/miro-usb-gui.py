#!/usr/bin/env python3
"""Touch-friendly USB Mode switcher GUI for Sony Xperia Miro (300x340).
Uses libX11 + software cairo_image_surface + XPutImage.
Switches between USB Network (RNDIS SSH/SFTP) and USB Flash Drive (2 GB UMS).
"""
import ctypes
import math
import select
import subprocess
import sys
import time

HELPER = "/usr/local/bin/miro-usb-mode"
W, H = 300, 340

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
x11.XStoreName.argtypes = [c_vp, c_ul, c_cp]
x11.XInternAtom.argtypes = [c_vp, c_cp, c_i]
x11.XInternAtom.restype = c_ul
x11.XSetWMProtocols.argtypes = [c_vp, c_ul, ctypes.POINTER(c_ul), c_i]
x11.XCreateGC.argtypes = [c_vp, c_ul, c_ul, c_vp]
x11.XCreateGC.restype = c_vp
x11.XCreateImage.argtypes = [c_vp, c_vp, c_ui, c_i, c_i, c_vp, c_ui, c_ui, c_i, c_i]
x11.XCreateImage.restype = c_vp
x11.XPutImage.argtypes = [c_vp, c_ul, c_vp, c_vp, c_i, c_i, c_i, c_i, c_ui, c_ui]
x11.XMapWindow.argtypes = [c_vp, c_ul]
x11.XFlush.argtypes = [c_vp]
x11.XPending.argtypes = [c_vp]
x11.XPending.restype = c_i
x11.XNextEvent.argtypes = [c_vp, c_vp]
x11.XConnectionNumber.argtypes = [c_vp]
x11.XConnectionNumber.restype = c_i

cairo.cairo_image_surface_create.argtypes = [c_i, c_i, c_i]
cairo.cairo_image_surface_create.restype = c_vp
cairo.cairo_image_surface_get_data.argtypes = [c_vp]
cairo.cairo_image_surface_get_data.restype = c_vp
cairo.cairo_image_surface_get_stride.argtypes = [c_vp]
cairo.cairo_image_surface_get_stride.restype = c_i
cairo.cairo_create.argtypes = [c_vp]
cairo.cairo_create.restype = c_vp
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


ButtonPress = 4
Expose = 12
ClientMessage = 33
ButtonPressMask = 1 << 2
ExposureMask = 1 << 15
CWBackPixel = 1 << 1
CWEventMask = 1 << 11


def round_rect(cr, x, y, w, h, r):
    cairo.cairo_new_sub_path(cr)
    cairo.cairo_arc(cr, x + w - r, y + r, r, -math.pi / 2.0, 0.0)
    cairo.cairo_arc(cr, x + w - r, y + h - r, r, 0.0, math.pi / 2.0)
    cairo.cairo_arc(cr, x + r, y + h - r, r, math.pi / 2.0, math.pi)
    cairo.cairo_arc(cr, x + r, y + r, r, math.pi, 3.0 * math.pi / 2.0)
    cairo.cairo_close_path(cr)


def draw_centered(cr, text, cx, cy, size, color, bold=False):
    cairo.cairo_select_font_face(cr, b"Sans", 0, 1 if bold else 0)
    cairo.cairo_set_font_size(cr, float(size))
    ext = XTextExtents()
    tb = text.encode("utf-8")
    cairo.cairo_text_extents(cr, tb, ctypes.byref(ext))
    x = cx - (ext.width / 2.0 + ext.x_bearing)
    y = cy - (ext.height / 2.0 + ext.y_bearing)
    cairo.cairo_set_source_rgb(cr, *color)
    cairo.cairo_move_to(cr, x, y)
    cairo.cairo_show_text(cr, tb)


def draw_left(cr, text, x, y, size, color, bold=False):
    cairo.cairo_select_font_face(cr, b"Sans", 0, 1 if bold else 0)
    cairo.cairo_set_font_size(cr, float(size))
    cairo.cairo_set_source_rgb(cr, *color)
    cairo.cairo_move_to(cr, float(x), float(y))
    cairo.cairo_show_text(cr, text.encode("utf-8"))


def get_status():
    st = {"MODE": "unknown", "STATE": "unknown", "MOUNTED": "no"}
    try:
        r = subprocess.run(["doas", HELPER, "status"], capture_output=True, text=True, timeout=5)
        for line in r.stdout.splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                st[k.strip()] = v.strip()
    except (OSError, subprocess.SubprocessError):
        pass
    return st


def switch_mode(arg):
    try:
        r = subprocess.run(["doas", HELPER, arg], capture_output=True, text=True, timeout=10)
        msg = (r.stdout.strip() + " " + r.stderr.strip()).strip()
        return r.returncode == 0, msg
    except (OSError, subprocess.SubprocessError) as e:
        return False, str(e)


class UsbGui:
    def __init__(self):
        self.dpy = x11.XOpenDisplay(None)
        if not self.dpy:
            print("ERROR: cannot open X display", flush=True)
            sys.exit(1)
        screen = x11.XDefaultScreen(self.dpy)
        root = x11.XDefaultRootWindow(self.dpy)
        visual = x11.XDefaultVisual(self.dpy, screen)
        depth = x11.XDefaultDepth(self.dpy, screen)

        attrs = XSetWindowAttributes()
        attrs.background_pixel = 0x121721
        attrs.event_mask = ExposureMask | ButtonPressMask
        self.win = x11.XCreateWindow(
            self.dpy, root, 10, 50, W, H, 0, depth, 1, visual,
            CWBackPixel | CWEventMask, ctypes.byref(attrs),
        )
        x11.XStoreName(self.dpy, self.win, b"USB Mode")
        wm_delete = x11.XInternAtom(self.dpy, b"WM_DELETE_WINDOW", 0)
        proto_arr = (c_ul * 1)(wm_delete)
        x11.XSetWMProtocols(self.dpy, self.win, proto_arr, 1)

        self.gc = x11.XCreateGC(self.dpy, self.win, 0, None)
        self.surf = cairo.cairo_image_surface_create(0, W, H)
        data = cairo.cairo_image_surface_get_data(self.surf)
        stride = cairo.cairo_image_surface_get_stride(self.surf)
        self.cr = cairo.cairo_create(self.surf)
        self.ximg = x11.XCreateImage(self.dpy, visual, depth, 2, 0, data, W, H, 32, stride)

        self.buttons = [
            ("RNDIS", 18, 148, 264, 52),
            ("UMS",   18, 210, 264, 52),
            ("CLOSE", 85, 278, 130, 44),
        ]
        self.status = get_status()
        self.msg = ""
        self.msg_err = False

        x11.XMapWindow(self.dpy, self.win)
        self.render()

    def render(self):
        cr = self.cr
        cairo.cairo_set_source_rgb(cr, 0.07, 0.09, 0.13)
        cairo.cairo_rectangle(cr, 0, 0, W, H)
        cairo.cairo_fill(cr)

        draw_centered(cr, "USB Connection Mode", W / 2.0, 24, 15, (0.95, 0.97, 1.0), bold=True)

        # Status card
        round_rect(cr, 18, 46, 264, 78, 8)
        cairo.cairo_set_source_rgb(cr, 0.11, 0.14, 0.20)
        cairo.cairo_fill(cr)
        round_rect(cr, 18, 46, 264, 78, 8)
        cairo.cairo_set_line_width(cr, 1.0)
        cairo.cairo_set_source_rgb(cr, 0.24, 0.31, 0.42)
        cairo.cairo_stroke(cr)

        mode_raw = self.status.get("MODE", "unknown")
        is_ums = "mass_storage" in mode_raw
        is_rndis = "rndis" in mode_raw
        mode_txt = "Flash Drive (2 GB)" if is_ums else ("Network (SSH/SFTP)" if is_rndis else mode_raw)
        cable = self.status.get("STATE", "unknown")
        mounted = "mounted" if self.status.get("MOUNTED") == "yes" else "unmounted"

        draw_left(cr, f"Mode: {mode_txt}", 30, 68, 12, (0.45, 0.85, 0.62) if is_rndis else (0.96, 0.78, 0.42), bold=True)
        draw_left(cr, f"USB: {cable}  |  Storage: {mounted}", 30, 90, 11, (0.76, 0.81, 0.88))
        draw_left(cr, "SFTP: sftp://user@172.16.42.1", 30, 110, 11, (0.52, 0.68, 0.90))

        # Status message / error
        if self.msg:
            mcol = (0.96, 0.42, 0.42) if self.msg_err else (0.45, 0.88, 0.60)
            draw_centered(cr, self.msg[:38], W / 2.0, 136, 11, mcol, bold=True)

        # Buttons
        for key, bx, by, bw, bh in self.buttons:
            round_rect(cr, bx, by, bw, bh, 9)
            if key == "RNDIS":
                active = is_rndis
                bg = (0.16, 0.46, 0.32) if active else (0.14, 0.19, 0.27)
                txt = "USB Network (SSH / SFTP)"
                tc = (0.95, 1.0, 0.97)
                fs = 13
            elif key == "UMS":
                active = is_ums
                bg = (0.52, 0.36, 0.14) if active else (0.14, 0.19, 0.27)
                txt = "USB Flash Drive (2 GB)"
                tc = (1.0, 0.95, 0.86)
                fs = 13
            else:
                bg = (0.18, 0.22, 0.30)
                txt = "Close"
                tc = (0.86, 0.90, 0.95)
                fs = 13
            cairo.cairo_set_source_rgb(cr, *bg)
            cairo.cairo_fill(cr)
            round_rect(cr, bx, by, bw, bh, 9)
            cairo.cairo_set_line_width(cr, 1.2)
            cairo.cairo_set_source_rgb(cr, 0.30, 0.39, 0.52)
            cairo.cairo_stroke(cr)
            draw_centered(cr, txt, bx + bw / 2.0, by + bh / 2.0, fs, tc, bold=True)

        cairo.cairo_surface_flush(self.surf)
        x11.XPutImage(self.dpy, self.win, self.gc, self.ximg, 0, 0, 0, 0, W, H)
        x11.XFlush(self.dpy)

    def run(self):
        xfd = x11.XConnectionNumber(self.dpy)
        ev = XEvent()
        last_poll = time.monotonic()
        running = True
        while running:
            try:
                select.select([xfd], [], [], 2.0)
            except InterruptedError:
                continue
            while x11.XPending(self.dpy) > 0:
                x11.XNextEvent(self.dpy, ctypes.byref(ev))
                if ev.type == ClientMessage:
                    running = False
                    break
                elif ev.type == Expose:
                    self.render()
                elif ev.type == ButtonPress:
                    x, y = ev.xbutton.x, ev.xbutton.y
                    for key, bx, by, bw, bh in self.buttons:
                        if bx <= x <= bx + bw and by <= y <= by + bh:
                            if key == "CLOSE":
                                running = False
                            elif key == "RNDIS":
                                ok, msg = switch_mode("rndis")
                                self.msg_err = not ok
                                self.msg = "Switched to USB Network" if ok else msg
                                self.status = get_status()
                                self.render()
                            elif key == "UMS":
                                ok, msg = switch_mode("ums")
                                self.msg_err = not ok
                                self.msg = "Switched to Flash Drive" if ok else msg
                                self.status = get_status()
                                self.render()
                            break
            now = time.monotonic()
            if (now - last_poll) >= 2.0:
                last_poll = now
                new_st = get_status()
                if new_st != self.status:
                    self.status = new_st
                    self.render()


if __name__ == "__main__":
    UsbGui().run()

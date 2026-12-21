#!/usr/bin/env python3
"""Lightweight touch-friendly X11 on-screen keyboard for Sony Xperia Miro (320x480).
Uses libX11 + libXtst (XTestFakeKeyEvent) + software cairo_image_surface + XPutImage.
Never steals focus (override_redirect=True). Toggle visibility with SIGUSR1.
"""
import ctypes
import os
import select
import signal
import sys
import time

x11 = ctypes.CDLL("libX11.so.6")
xtst = ctypes.CDLL("libXtst.so.6")
cairo = ctypes.CDLL("libcairo.so.2")

c_vp = ctypes.c_void_p
c_ul = ctypes.c_ulong
c_l = ctypes.c_long
c_i = ctypes.c_int
c_ui = ctypes.c_uint
c_ub = ctypes.c_ubyte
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
x11.XDisplayWidth.argtypes = [c_vp, c_i]
x11.XDisplayWidth.restype = c_i
x11.XDisplayHeight.argtypes = [c_vp, c_i]
x11.XDisplayHeight.restype = c_i
x11.XCreateWindow.argtypes = [c_vp, c_ul, c_i, c_i, c_ui, c_ui, c_ui, c_i, c_ui, c_vp, c_ul, c_vp]
x11.XCreateWindow.restype = c_ul
x11.XCreateGC.argtypes = [c_vp, c_ul, c_ul, c_vp]
x11.XCreateGC.restype = c_vp
x11.XCreateImage.argtypes = [c_vp, c_vp, c_ui, c_i, c_i, c_vp, c_ui, c_ui, c_i, c_i]
x11.XCreateImage.restype = c_vp
x11.XPutImage.argtypes = [c_vp, c_ul, c_vp, c_vp, c_i, c_i, c_i, c_i, c_ui, c_ui]
x11.XPutImage.restype = c_i
x11.XMapRaised.argtypes = [c_vp, c_ul]
x11.XUnmapWindow.argtypes = [c_vp, c_ul]
x11.XMoveWindow.argtypes = [c_vp, c_ul, c_i, c_i]
x11.XFlush.argtypes = [c_vp]
x11.XPending.argtypes = [c_vp]
x11.XPending.restype = c_i
x11.XNextEvent.argtypes = [c_vp, c_vp]
x11.XConnectionNumber.argtypes = [c_vp]
x11.XConnectionNumber.restype = c_i
x11.XStringToKeysym.argtypes = [c_cp]
x11.XStringToKeysym.restype = c_ul
x11.XKeysymToKeycode.argtypes = [c_vp, c_ul]
x11.XKeysymToKeycode.restype = c_ub

xtst.XTestFakeKeyEvent.argtypes = [c_vp, c_ui, c_i, c_ul]
xtst.XTestFakeKeyEvent.restype = c_i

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


# Key tuple format: (label, sym_or_action, weight, is_shift_sym, is_special)
def k(label, sym=None, w=1.0, need_shift=False, special=False):
    return (label, sym if sym is not None else label, float(w), need_shift, special)


ALPHA_ROWS = [
    [k(c) for c in "qwertyuiop"],
    [k(c) for c in "asdfghjkl"],
    [k("Shf", "SHIFT", 1.5, special=True)] + [k(c) for c in "zxcvbnm"] + [k("Del", "BackSpace", 1.5, special=True)],
    [
        k("123", "SYM", 1.5, special=True),
        k("Ctrl", "CTRL", 1.4, special=True),
        k("Space", "space", 3.4),
        k("Tab", "Tab", 1.3, special=True),
        k("Enter", "Return", 2.0, special=True),
    ],
    [
        k("Esc", "Escape", 1.3, special=True),
        k("/", "slash", 1.0),
        k("-", "minus", 1.0),
        k(".", "period", 1.0),
        k("Up", "Up", 1.1, special=True),
        k("Dn", "Down", 1.1, special=True),
        k("Lt", "Left", 1.1, special=True),
        k("Rt", "Right", 1.1, special=True),
        k("v", "HIDE", 1.3, special=True),
    ],
]

SYM_ROWS = [
    [k(c) for c in "1234567890"],
    [
        k("!", "exclam", 1.0, True),
        k("@", "at", 1.0, True),
        k("#", "numbersign", 1.0, True),
        k("$", "dollar", 1.0, True),
        k("%", "percent", 1.0, True),
        k("^", "asciicircum", 1.0, True),
        k("&", "ampersand", 1.0, True),
        k("*", "asterisk", 1.0, True),
        k("(", "parenleft", 1.0, True),
        k(")", "parenright", 1.0, True),
    ],
    [
        k("_", "underscore", 1.0, True),
        k("+", "plus", 1.0, True),
        k("=", "equal", 1.0, False),
        k("[", "bracketleft", 1.0, False),
        k("]", "bracketright", 1.0, False),
        k("{", "braceleft", 1.0, True),
        k("}", "braceright", 1.0, True),
        k("|", "bar", 1.0, True),
        k("\\", "backslash", 1.0, False),
        k("Del", "BackSpace", 1.3, False, True),
    ],
    [
        k("abc", "ABC", 1.5, special=True),
        k("Ctrl", "CTRL", 1.4, special=True),
        k("Space", "space", 3.4),
        k("?", "question", 1.3, True),
        k("Enter", "Return", 2.0, special=True),
    ],
    [
        k(":", "colon", 1.0, True),
        k(";", "semicolon", 1.0, False),
        k("'", "apostrophe", 1.0, False),
        k('"', "quotedbl", 1.0, True),
        k("~", "asciitilde", 1.0, True),
        k("<", "less", 1.0, True),
        k(">", "greater", 1.0, True),
        k(",", "comma", 1.0, False),
        k("v", "HIDE", 1.3, special=True),
    ],
]

PID_PATH = "/tmp/miro-kbd.pid"
PANEL_H = 36
H = 172


def main():
    dpy = x11.XOpenDisplay(os.environ.get("DISPLAY", ":0").encode())
    if not dpy:
        raise SystemExit("Cannot open DISPLAY")

    scr = x11.XDefaultScreen(dpy)
    root = x11.XDefaultRootWindow(dpy)
    vis = x11.XDefaultVisual(dpy, scr)
    depth = x11.XDefaultDepth(dpy, scr)
    W = x11.XDisplayWidth(dpy, scr)
    H_SCR = x11.XDisplayHeight(dpy, scr)
    win_y = max(0, H_SCR - PANEL_H - H)

    attrs = XSetWindowAttributes()
    attrs.background_pixel = 0x181c22
    # ButtonPress (1<<2) | ButtonRelease (1<<3) | Exposure (1<<15)
    attrs.event_mask = (1 << 2) | (1 << 3) | (1 << 15)
    attrs.override_redirect = 1

    CWBackPixel = 1 << 1
    CWOverrideRedirect = 1 << 9
    CWEventMask = 1 << 11
    mask = CWBackPixel | CWOverrideRedirect | CWEventMask

    # InputOutput = 1
    win = x11.XCreateWindow(dpy, root, 0, win_y, W, H, 0, depth, 1, vis, mask, ctypes.byref(attrs))
    gc = x11.XCreateGC(dpy, win, 0, None)

    surf = cairo.cairo_image_surface_create(1, W, H)  # CAIRO_FORMAT_RGB24
    data_ptr = cairo.cairo_image_surface_get_data(surf)
    stride = cairo.cairo_image_surface_get_stride(surf)
    ximg = x11.XCreateImage(dpy, vis, depth, 2, 0, data_ptr, W, H, 32, stride)

    kc_shift = x11.XKeysymToKeycode(dpy, x11.XStringToKeysym(b"Shift_L"))
    kc_ctrl = x11.XKeysymToKeycode(dpy, x11.XStringToKeysym(b"Control_L"))

    # Write PID file
    with open(PID_PATH, "w") as f:
        f.write(f"{os.getpid()}\n")

    # Self-pipe for instant SIGUSR1 toggle wake-up
    r_pipe, w_pipe = os.pipe()
    os.set_blocking(r_pipe, False)
    os.set_blocking(w_pipe, False)

    def on_usr1(_sig, _frame):
        try:
            os.write(w_pipe, b"T")
        except OSError:
            pass

    signal.signal(signal.SIGUSR1, on_usr1)

    layer = "abc"
    shift_armed = False
    ctrl_armed = False
    visible = "--show" in sys.argv
    pressed_idx = -1
    pressed_at = 0.0
    key_rects = []

    def build_rects():
        rows = ALPHA_ROWS if layer == "abc" else SYM_ROWS
        rects = []
        pad_x = 2.0
        pad_y = 2.0
        top_y = 4.0
        row_h = (H - top_y - 2.0) / len(rows)
        for ri, row in enumerate(rows):
            total_w = sum(item[2] for item in row)
            # Slightly center row 1 of alpha layout (9 keys) for comfortable thumbs
            avail = W - 2.0 * pad_x
            if layer == "abc" and ri == 1:
                avail = W * 0.92
            x0 = (W - avail) / 2.0
            y0 = top_y + ri * row_h + pad_y * 0.5
            kh = row_h - pad_y
            cx = x0
            for item in row:
                label, sym, wt, need_shift, special = item
                kw = avail * (wt / total_w)
                rects.append((cx + 1.0, y0, kw - 2.0, kh, label, sym, need_shift, special))
                cx += kw
        return rects

    def draw():
        nonlocal key_rects
        key_rects = build_rects()
        cr = cairo.cairo_create(surf)

        # Panel background + top separator
        cairo.cairo_set_source_rgb(cr, 0.094, 0.110, 0.133)  # #181c22
        cairo.cairo_rectangle(cr, 0.0, 0.0, float(W), float(H))
        cairo.cairo_fill(cr)
        cairo.cairo_set_source_rgb(cr, 0.30, 0.36, 0.45)
        cairo.cairo_rectangle(cr, 0.0, 0.0, float(W), 1.5)
        cairo.cairo_fill(cr)

        ext = XTextExtents()
        cairo.cairo_select_font_face(cr, b"Sans", 0, 1)
        cairo.cairo_set_line_width(cr, 1.0)

        for idx, (rx, ry, rw, rh, label, sym, _ns, special) in enumerate(key_rects):
            active = (
                idx == pressed_idx
                or (sym == "SHIFT" and shift_armed)
                or (sym == "CTRL" and ctrl_armed)
            )
            if active:
                cairo.cairo_set_source_rgb(cr, 0.176, 0.424, 0.875)  # #2d6cdf
            elif special:
                cairo.cairo_set_source_rgb(cr, 0.141, 0.165, 0.204)  # #242a34
            else:
                cairo.cairo_set_source_rgb(cr, 0.173, 0.196, 0.235)  # #2c323c
            cairo.cairo_rectangle(cr, rx, ry, rw, rh)
            cairo.cairo_fill(cr)

            if active:
                cairo.cairo_set_source_rgb(cr, 0.45, 0.68, 1.0)
            else:
                cairo.cairo_set_source_rgb(cr, 0.290, 0.325, 0.384)  # #4a5362
            cairo.cairo_rectangle(cr, rx + 0.5, ry + 0.5, rw - 1.0, rh - 1.0)
            cairo.cairo_stroke(cr)

            disp_label = label.upper() if (layer == "abc" and len(label) == 1 and label.isalpha() and shift_armed) else label
            fsize = 13.0 if len(disp_label) == 1 else 10.5
            cairo.cairo_set_font_size(cr, fsize)
            b = disp_label.encode("utf-8")
            cairo.cairo_text_extents(cr, b, ctypes.byref(ext))
            tx = rx + (rw - ext.width) / 2.0 - ext.x_bearing
            ty = ry + (rh - ext.height) / 2.0 - ext.y_bearing
            cairo.cairo_set_source_rgb(cr, 0.96, 0.97, 0.99)
            cairo.cairo_move_to(cr, tx, ty)
            cairo.cairo_show_text(cr, b)

        cairo.cairo_destroy(cr)
        cairo.cairo_surface_flush(surf)
        x11.XPutImage(dpy, win, gc, ximg, 0, 0, 0, 0, W, H)
        x11.XFlush(dpy)

    def send_key(sym, need_shift):
        nonlocal shift_armed, ctrl_armed
        ks = x11.XStringToKeysym(sym.encode("ascii"))
        if not ks:
            return
        kc = x11.XKeysymToKeycode(dpy, ks)
        if not kc:
            return
        use_shift = bool(need_shift or shift_armed)
        use_ctrl = bool(ctrl_armed)
        if use_ctrl and kc_ctrl:
            xtst.XTestFakeKeyEvent(dpy, kc_ctrl, 1, 0)
        if use_shift and kc_shift:
            xtst.XTestFakeKeyEvent(dpy, kc_shift, 1, 0)
        xtst.XTestFakeKeyEvent(dpy, kc, 1, 0)
        xtst.XTestFakeKeyEvent(dpy, kc, 0, 0)
        if use_shift and kc_shift:
            xtst.XTestFakeKeyEvent(dpy, kc_shift, 0, 0)
        if use_ctrl and kc_ctrl:
            xtst.XTestFakeKeyEvent(dpy, kc_ctrl, 0, 0)
        x11.XFlush(dpy)
        shift_armed = False
        ctrl_armed = False

    def set_visible(show):
        nonlocal visible, pressed_idx
        visible = show
        pressed_idx = -1
        if visible:
            x11.XMoveWindow(dpy, win, 0, win_y)
            x11.XMapRaised(dpy, win)
            draw()
        else:
            x11.XUnmapWindow(dpy, win)
            x11.XFlush(dpy)

    if visible:
        set_visible(True)

    xfd = x11.XConnectionNumber(dpy)
    ev = XEvent()
    try:
        while True:
            timeout = 0.12 if pressed_idx >= 0 else 5.0
            rlist, _, _ = select.select([xfd, r_pipe], [], [], timeout)
            dirty = False

            if r_pipe in rlist:
                try:
                    data = os.read(r_pipe, 64)
                except OSError:
                    data = b""
                if data:
                    set_visible(not visible)

            while x11.XPending(dpy) > 0:
                x11.XNextEvent(dpy, ctypes.byref(ev))
                if ev.type == 12:  # Expose
                    if visible:
                        dirty = True
                elif ev.type == 4:  # ButtonPress
                    bx, by = ev.xbutton.x, ev.xbutton.y
                    for idx, (rx, ry, rw, rh, _lbl, sym, ns, _sp) in enumerate(key_rects):
                        if rx <= bx <= rx + rw and ry <= by <= ry + rh:
                            pressed_idx = idx
                            pressed_at = time.time()
                            if sym == "SHIFT":
                                shift_armed = not shift_armed
                            elif sym == "CTRL":
                                ctrl_armed = not ctrl_armed
                            elif sym == "SYM":
                                layer = "sym"
                                shift_armed = False
                            elif sym == "ABC":
                                layer = "abc"
                                shift_armed = False
                            elif sym == "HIDE":
                                set_visible(False)
                                break
                            else:
                                send_key(sym, ns)
                            dirty = True
                            break
                elif ev.type == 5:  # ButtonRelease
                    if pressed_idx >= 0:
                        pressed_idx = -1
                        dirty = True

            if pressed_idx >= 0 and (time.time() - pressed_at >= 0.12):
                pressed_idx = -1
                dirty = True

            if dirty and visible:
                draw()
    finally:
        try:
            if os.path.exists(PID_PATH):
                os.remove(PID_PATH)
        except OSError:
            pass


if __name__ == "__main__":
    main()

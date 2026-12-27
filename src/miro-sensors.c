#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cairo.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "miro-ximage.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define EV_SYN 0
#define EV_ABS 3
#define ABS_X  0
#define ABS_Y  1
#define ABS_Z  2

#define BMA_DEV     "/dev/input/event5"
#define BMA_EN      "/sys/class/input/event5/device/enable"
#define BMA_DELAY   "/sys/class/input/event5/device/delay"
#define PROX_DEV    "/dev/input/event6"
#define PROX_EN     "/sys/class/input/event6/device/enable"
#define AKM_MODE    "/sys/class/compass/akm8975/mode"
#define AKM_BDATA   "/sys/class/compass/akm8975/bdata"
#define AKM_ASA     "/sys/class/compass/akm8975/asa"

#define BAT_CAP     "/sys/class/power_supply/battery/capacity"
#define BAT_VOLT    "/sys/class/power_supply/battery/voltage_now"
#define BAT_TEMP    "/sys/class/power_supply/battery/temp"
#define BAT_STAT    "/sys/class/power_supply/battery/status"
#define CPU_FREQ    "/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq"
#define CPU_GOV     "/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"

struct evdev_ev {
    uint32_t sec, usec;
    uint16_t type, code;
    int32_t value;
};

static volatile sig_atomic_t g_quit = 0;
static void on_sig(int s) { (void)s; g_quit = 1; }

static int write_str(const char *path, const char *s) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    ssize_t w = write(fd, s, strlen(s));
    close(fd);
    return w > 0 ? 0 : -1;
}

static int read_str(const char *path, char *buf, size_t sz) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { buf[0] = '\0'; return -1; }
    ssize_t r = read(fd, buf, sz - 1);
    close(fd);
    if (r <= 0) { buf[0] = '\0'; return -1; }
    buf[r] = '\0';
    while (r > 0 && (buf[r - 1] == '\n' || buf[r - 1] == '\r' || buf[r - 1] == ' '))
        buf[--r] = '\0';
    return 0;
}

static int read_torch_on(void) {
    char buf[8] = {0};
    return (read_str("/tmp/miro-torch.state", buf, sizeof(buf)) == 0 && buf[0] == '1');
}

static void toggle_torch(void) {
    if (fork() == 0) {
        execl("/usr/local/bin/miro-torch", "miro-torch", "toggle", NULL);
        _exit(127);
    }
}

static void round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void draw_txt(cairo_t *cr, double x, double y, double sz, const char *s,
                     double r, double g, double b, bool bold, int align) {
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, sz);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, s, &ext);
    double dx = x;
    if (align == 1) dx -= ext.width / 2.0 + ext.x_bearing;
    else if (align == 2) dx -= ext.width + ext.x_bearing;
    cairo_set_source_rgb(cr, r, g, b);
    cairo_move_to(cr, dx, y);
    cairo_show_text(cr, s);
}

struct state {
    int ax, ay, az;
    bool have_accel;
    int prox;
    bool have_prox;
    int mx, my, mz;
    int asa[3];
    bool have_mag;
    int bat_pct, bat_mv, bat_temp;
    char bat_stat[24];
    int cpu_mhz;
    char cpu_gov[24];
    int torch_on;
};

static void poll_sysfs(struct state *st) {
    char buf[128];
    if (read_str(BAT_CAP, buf, sizeof(buf)) == 0) st->bat_pct = atoi(buf);
    if (read_str(BAT_VOLT, buf, sizeof(buf)) == 0) st->bat_mv = atoi(buf) / 1000;
    if (read_str(BAT_TEMP, buf, sizeof(buf)) == 0) st->bat_temp = atoi(buf);
    read_str(BAT_STAT, st->bat_stat, sizeof(st->bat_stat));
    if (read_str(CPU_FREQ, buf, sizeof(buf)) == 0) st->cpu_mhz = atoi(buf) / 1000;
    read_str(CPU_GOV, st->cpu_gov, sizeof(st->cpu_gov));
    st->torch_on = read_torch_on();

    /* Trigger single-shot AKM8975 measurement (must write "1" without newline!) */
    write_str(AKM_MODE, "1");
    if (read_str(AKM_BDATA, buf, sizeof(buf)) == 0) {
        unsigned int b[8] = {0};
        if (sscanf(buf, "0x%x,0x%x,0x%x,0x%x,0x%x,0x%x,0x%x,0x%x",
                   &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7]) == 8) {
            int16_t rx = (int16_t)((b[2] << 8) | b[1]);
            int16_t ry = (int16_t)((b[4] << 8) | b[3]);
            int16_t rz = (int16_t)((b[6] << 8) | b[5]);
            st->mx = (int)((rx * (st->asa[0] + 128)) / 256);
            st->my = (int)((ry * (st->asa[1] + 128)) / 256);
            st->mz = (int)((rz * (st->asa[2] + 128)) / 256);
            st->have_mag = true;
        }
    }
}

struct btn { int x, y, w, h; };

static void render(cairo_t *cr, int W, int H, const struct state *st,
                   struct btn *torch_btn, struct btn *close_btn) {
    bool land = (W > H);
    cairo_set_source_rgb(cr, 0.06, 0.08, 0.11);
    cairo_paint(cr);

    /* Header */
    cairo_set_source_rgb(cr, 0.10, 0.13, 0.18);
    cairo_rectangle(cr, 0, 0, W, 32);
    cairo_fill(cr);
    draw_txt(cr, 12, 21, 13, "Miro Sensors", 0.35, 0.72, 1.0, true, 0);

    *close_btn = (struct btn){ W - 58, 5, 50, 22 };
    round_rect(cr, close_btn->x, close_btn->y, close_btn->w, close_btn->h, 5);
    cairo_set_source_rgb(cr, 0.25, 0.28, 0.35);
    cairo_fill(cr);
    draw_txt(cr, close_btn->x + close_btn->w / 2.0, close_btn->y + 15, 11, "Close", 0.92, 0.95, 1.0, true, 1);

    /* Layout coordinates */
    double lvl_cx, lvl_cy, lvl_r;
    double cmp_cx, cmp_cy, cmp_r;
    double info_x, info_y, info_w;

    if (land) {
        lvl_cx = W * 0.20; lvl_cy = 102; lvl_r = 46;
        cmp_cx = W * 0.50; cmp_cy = 102; cmp_r = 46;
        info_x = W * 0.67; info_y = 42; info_w = W * 0.31;
    } else {
        lvl_cx = W * 0.27; lvl_cy = 112; lvl_r = 52;
        cmp_cx = W * 0.73; cmp_cy = 112; cmp_r = 52;
        info_x = 12; info_y = 205; info_w = W - 24;
    }

    /* Accelerometer bubble level */
    draw_txt(cr, lvl_cx, lvl_cy - lvl_r - 8, 11, "LEVEL (bma250)", 0.70, 0.76, 0.85, true, 1);
    cairo_set_source_rgb(cr, 0.11, 0.15, 0.21);
    cairo_arc(cr, lvl_cx, lvl_cy, lvl_r, 0, 2 * M_PI);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.25, 0.35, 0.48);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, 0.35, 0.72, 1.0, 0.35);
    cairo_set_line_width(cr, 1);
    cairo_arc(cr, lvl_cx, lvl_cy, lvl_r * 0.35, 0, 2 * M_PI);
    cairo_stroke(cr);
    cairo_move_to(cr, lvl_cx - lvl_r, lvl_cy);
    cairo_line_to(cr, lvl_cx + lvl_r, lvl_cy);
    cairo_move_to(cr, lvl_cx, lvl_cy - lvl_r);
    cairo_line_to(cr, lvl_cx, lvl_cy + lvl_r);
    cairo_stroke(cr);

    double nx = st->have_accel ? (st->ax / 256.0) : 0.0;
    double ny = st->have_accel ? (st->ay / 256.0) : 0.0;
    double mag = sqrt(nx * nx + ny * ny);
    if (mag > 1.0) { nx /= mag; ny /= mag; }
    double bx = lvl_cx + nx * (lvl_r - 10);
    double by = lvl_cy - ny * (lvl_r - 10);
    cairo_set_source_rgb(cr, mag < 0.08 ? 0.25 : 0.22, mag < 0.08 ? 0.92 : 0.70, mag < 0.08 ? 0.45 : 1.0);
    cairo_arc(cr, bx, by, 8, 0, 2 * M_PI);
    cairo_fill(cr);

    char line[96];
    snprintf(line, sizeof(line), "X:%4d Y:%4d Z:%4d", st->ax, st->ay, st->az);
    draw_txt(cr, lvl_cx, lvl_cy + lvl_r + 16, 10, line, 0.80, 0.86, 0.94, false, 1);

    /* Compass */
    draw_txt(cr, cmp_cx, cmp_cy - cmp_r - 8, 11, "COMPASS (akm8975)", 0.70, 0.76, 0.85, true, 1);
    cairo_set_source_rgb(cr, 0.11, 0.15, 0.21);
    cairo_arc(cr, cmp_cx, cmp_cy, cmp_r, 0, 2 * M_PI);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.25, 0.35, 0.48);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
    draw_txt(cr, cmp_cx, cmp_cy - cmp_r + 12, 9, "N", 0.98, 0.40, 0.35, true, 1);
    draw_txt(cr, cmp_cx, cmp_cy + cmp_r - 5, 9, "S", 0.65, 0.70, 0.78, false, 1);
    draw_txt(cr, cmp_cx - cmp_r + 9, cmp_cy + 3, 9, "W", 0.65, 0.70, 0.78, false, 1);
    draw_txt(cr, cmp_cx + cmp_r - 9, cmp_cy + 3, 9, "E", 0.65, 0.70, 0.78, false, 1);

    double heading = st->have_mag ? atan2((double)st->my, (double)st->mx) : -M_PI / 2;
    double deg = heading * 180.0 / M_PI;
    if (deg < 0) deg += 360.0;
    double nlen = cmp_r - 14;
    double hx = cmp_cx + cos(heading) * nlen;
    double hy = cmp_cy + sin(heading) * nlen;
    double tx = cmp_cx - cos(heading) * (nlen * 0.55);
    double ty = cmp_cy - sin(heading) * (nlen * 0.55);
    cairo_set_line_width(cr, 3);
    cairo_set_source_rgb(cr, 0.96, 0.34, 0.30);
    cairo_move_to(cr, cmp_cx, cmp_cy);
    cairo_line_to(cr, hx, hy);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.75, 0.80, 0.88);
    cairo_move_to(cr, cmp_cx, cmp_cy);
    cairo_line_to(cr, tx, ty);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.95, 0.97, 1.0);
    cairo_arc(cr, cmp_cx, cmp_cy, 3.5, 0, 2 * M_PI);
    cairo_fill(cr);

    snprintf(line, sizeof(line), "%3.0f deg  (%d,%d,%d)", deg, st->mx, st->my, st->mz);
    draw_txt(cr, cmp_cx, cmp_cy + cmp_r + 16, 10, line, 0.80, 0.86, 0.94, false, 1);

    /* Info card */
    double card_h = land ? 148 : 118;
    round_rect(cr, info_x, info_y, info_w, card_h, 8);
    cairo_set_source_rgb(cr, 0.11, 0.14, 0.19);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.22, 0.28, 0.36);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    double iy = info_y + 22;
    bool near = st->have_prox && (st->prox == 0);
    draw_txt(cr, info_x + 10, iy, 11, "PROXIMITY:", 0.65, 0.72, 0.82, true, 0);
    draw_txt(cr, info_x + info_w - 10, iy, 11, near ? "NEAR" : "FAR",
             near ? 0.98 : 0.30, near ? 0.45 : 0.90, near ? 0.25 : 0.48, true, 2);

    iy += 24;
    snprintf(line, sizeof(line), "%d%%  %s", st->bat_pct, st->bat_stat);
    draw_txt(cr, info_x + 10, iy, 11, "BATTERY:", 0.65, 0.72, 0.82, true, 0);
    draw_txt(cr, info_x + info_w - 10, iy, 11, line, 0.92, 0.95, 1.0, false, 2);

    iy += 22;
    snprintf(line, sizeof(line), "%d mV   %.1f C", st->bat_mv, st->bat_temp / 10.0);
    draw_txt(cr, info_x + 10, iy, 11, "VOLT/TEMP:", 0.65, 0.72, 0.82, true, 0);
    draw_txt(cr, info_x + info_w - 10, iy, 11, line, 0.92, 0.95, 1.0, false, 2);

    iy += 22;
    snprintf(line, sizeof(line), "%d MHz", st->cpu_mhz);
    draw_txt(cr, info_x + 10, iy, 11, "CPU:", 0.65, 0.72, 0.82, true, 0);
    draw_txt(cr, info_x + info_w - 10, iy, 11, line, 0.45, 0.82, 1.0, false, 2);

    iy += 22;
    draw_txt(cr, info_x + 10, iy, 11, "GOVERNOR:", 0.65, 0.72, 0.82, true, 0);
    draw_txt(cr, info_x + info_w - 10, iy, 11, st->cpu_gov[0] ? st->cpu_gov : "?", 0.95, 0.82, 0.35, true, 2);

    /* Flashlight toggle button */
    double btn_x = land ? 14 : 12;
    double btn_y = land ? 202 : (info_y + card_h + 14);
    double btn_w = land ? (W - 28) : (W - 24);
    double btn_h = 38;
    *torch_btn = (struct btn){ (int)btn_x, (int)btn_y, (int)btn_w, (int)btn_h };
    round_rect(cr, btn_x, btn_y, btn_w, btn_h, 8);
    if (st->torch_on)
        cairo_set_source_rgb(cr, 0.95, 0.75, 0.16);
    else
        cairo_set_source_rgb(cr, 0.17, 0.22, 0.30);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, st->torch_on ? 1.0 : 0.30, st->torch_on ? 0.88 : 0.38, st->torch_on ? 0.35 : 0.48);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
    draw_txt(cr, btn_x + btn_w / 2.0, btn_y + 24, 13,
             st->torch_on ? "FLASHLIGHT: ON  (Tap to turn off)" : "FLASHLIGHT: OFF  (Tap to turn on)",
             st->torch_on ? 0.08 : 0.92, st->torch_on ? 0.08 : 0.95, st->torch_on ? 0.08 : 1.0, true, 1);

    draw_txt(cr, W / 2.0, H - 10, 9, "Sensors auto-disable when this window closes", 0.45, 0.52, 0.62, false, 1);
}

static bool hit(struct btn b, int x, int y) {
    return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

int main(void) {
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "[miro-sensors] cannot open X display\n");
        return 1;
    }
    int scr = DefaultScreen(dpy);
    int sw = DisplayWidth(dpy, scr);
    int sh = DisplayHeight(dpy, scr);
    int W = (sw > 320) ? (sw - 8) : 314;
    int H = (sh > 360) ? (sh - 70) : (sh - 56);
    if (W > 472) W = 472;
    if (H > 400) H = 400;

    Visual *vis = DefaultVisual(dpy, scr);
    int depth = DefaultDepth(dpy, scr);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0, (unsigned)W, (unsigned)H,
                                     0, BlackPixel(dpy, scr), BlackPixel(dpy, scr));
    XStoreName(dpy, win, "Miro Sensors");
    XSelectInput(dpy, win, ExposureMask | ButtonPressMask | KeyPressMask | StructureNotifyMask);
    Atom wm_del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_del, 1);
    XMapWindow(dpy, win);

    GC gc = XCreateGC(dpy, win, 0, NULL);
    struct miro_ximage buf = {0};
    if (!miro_ximage_init(&buf, dpy, vis, depth, (unsigned)W, (unsigned)H)) {
        fprintf(stderr, "[miro-sensors] miro_ximage_init failed\n");
        XCloseDisplay(dpy);
        return 1;
    }
    cairo_t *cr = cairo_create(buf.surface);

    /* Enable sensors while dashboard is open */
    write_str(BMA_DELAY, "100");
    write_str(BMA_EN, "1");
    write_str(PROX_EN, "1");
    int fd_bma = open(BMA_DEV, O_RDONLY | O_NONBLOCK);
    int fd_prox = open(PROX_DEV, O_RDONLY | O_NONBLOCK);

    struct state st = {0};
    st.asa[0] = st.asa[1] = st.asa[2] = 128;
    char asa_buf[64];
    if (read_str(AKM_ASA, asa_buf, sizeof(asa_buf)) == 0) {
        unsigned int a0, a1, a2;
        if (sscanf(asa_buf, "0x%x,0x%x,0x%x", &a0, &a1, &a2) == 3) {
            st.asa[0] = (int)a0; st.asa[1] = (int)a1; st.asa[2] = (int)a2;
        }
    }
    poll_sysfs(&st);

    struct btn torch_btn = {0}, close_btn = {0};
    struct pollfd pfds[3];
    pfds[0].fd = ConnectionNumber(dpy); pfds[0].events = POLLIN;
    pfds[1].fd = fd_bma; pfds[1].events = POLLIN;
    pfds[2].fd = fd_prox; pfds[2].events = POLLIN;

    int tick = 0;
    while (!g_quit) {
        render(cr, W, H, &st, &torch_btn, &close_btn);
        miro_ximage_present(&buf, dpy, win, gc);
        XFlush(dpy);

        poll(pfds, 3, 120);

        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == wm_del) {
                g_quit = 1;
            } else if (ev.type == ButtonPress && ev.xbutton.button == 1) {
                if (hit(close_btn, ev.xbutton.x, ev.xbutton.y)) {
                    g_quit = 1;
                } else if (hit(torch_btn, ev.xbutton.x, ev.xbutton.y)) {
                    toggle_torch();
                    usleep(120000);
                    st.torch_on = read_torch_on();
                }
            } else if (ev.type == KeyPress) {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                if (ks == XK_Escape || ks == XK_q) g_quit = 1;
            }
        }

        struct evdev_ev evs[16];
        if (fd_bma >= 0 && (pfds[1].revents & POLLIN)) {
            ssize_t n = read(fd_bma, evs, sizeof(evs));
            for (ssize_t i = 0; i < n / (ssize_t)sizeof(evs[0]); i++) {
                if (evs[i].type == EV_ABS) {
                    if (evs[i].code == ABS_X) st.ax = evs[i].value;
                    else if (evs[i].code == ABS_Y) st.ay = evs[i].value;
                    else if (evs[i].code == ABS_Z) st.az = evs[i].value;
                    st.have_accel = true;
                }
            }
        }
        if (fd_prox >= 0 && (pfds[2].revents & POLLIN)) {
            ssize_t n = read(fd_prox, evs, sizeof(evs));
            for (ssize_t i = 0; i < n / (ssize_t)sizeof(evs[0]); i++) {
                if (evs[i].type == EV_ABS && evs[i].code == ABS_X) {
                    st.prox = evs[i].value;
                    st.have_prox = true;
                }
            }
        }

        if (++tick % 4 == 0)
            poll_sysfs(&st);
    }

    /* Always disable sensors on exit to save battery */
    write_str(BMA_EN, "0");
    write_str(PROX_EN, "0");
    if (fd_bma >= 0) close(fd_bma);
    if (fd_prox >= 0) close(fd_prox);
    cairo_destroy(cr);
    miro_ximage_destroy(&buf);
    XFreeGC(dpy, gc);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define FBIOGET_VSCREENINFO 0x4600
#define FBIOPUT_VSCREENINFO 0x4601

#define EV_SYN 0
#define SYN_REPORT 0
#define EV_ABS 3
#define ABS_MT_POSITION_Y 0x36
#define BEZEL_Y_THRESHOLD 1030

struct fb_bitfield { uint32_t offset, length, msb_right; };
struct fb_var_screeninfo {
    uint32_t xres, yres, xres_virtual, yres_virtual;
    uint32_t xoffset, yoffset;
    uint32_t bits_per_pixel, grayscale;
    struct fb_bitfield red, green, blue, transp;
    uint32_t nonstd, activate, height, width, accel_flags;
    uint32_t pixclock, left_margin, right_margin, upper_margin, lower_margin;
    uint32_t hsync_len, vsync_len, sync, vmode, rotate, colorspace;
    uint32_t reserved[4];
};

struct miro_ev {
    uint32_t sec;
    uint32_t usec;
    uint16_t type;
    uint16_t code;
    int32_t value;
};

typedef int (*ioctl_fn)(int, int, ...);
typedef ssize_t (*read_fn)(int, void *, size_t);
typedef int (*close_fn)(int);

static int g_touch_fd = -1;
static struct miro_ev g_frame_buf[64];
static size_t g_frame_len = 0;
static struct miro_ev g_out_buf[256];
static size_t g_out_head = 0;
static size_t g_out_tail = 0;
static int g_suppressed = 0;

static void reset_touch_state(void) {
    g_frame_len = 0;
    g_out_head = 0;
    g_out_tail = 0;
    g_suppressed = 0;
}

static void flush_frame(void) {
    int has_y = 0;
    int any_bezel_y = 0;
    int any_screen_y = 0;

    if (g_frame_len == 0)
        return;

    for (size_t i = 0; i < g_frame_len; i++) {
        if (g_frame_buf[i].type == EV_ABS && g_frame_buf[i].code == ABS_MT_POSITION_Y) {
            has_y = 1;
            if (g_frame_buf[i].value > BEZEL_Y_THRESHOLD)
                any_bezel_y = 1;
            else
                any_screen_y = 1;
        }
    }

    if (any_bezel_y && !any_screen_y) {
        g_suppressed = 1;
        g_frame_len = 0;
        return;
    }

    if (!has_y && g_suppressed) {
        g_suppressed = 0;
        g_frame_len = 0;
        return;
    }

    g_suppressed = 0;
    if (g_out_head == g_out_tail) {
        g_out_head = 0;
        g_out_tail = 0;
    }
    if (g_out_tail + g_frame_len <= (sizeof(g_out_buf) / sizeof(g_out_buf[0]))) {
        memcpy(&g_out_buf[g_out_tail], g_frame_buf, g_frame_len * sizeof(struct miro_ev));
        g_out_tail += g_frame_len;
    }
    g_frame_len = 0;
}

int ioctl(int fd, int req, ...) {
    static ioctl_fn real_ioctl = NULL;
    if (!real_ioctl)
        real_ioctl = (ioctl_fn)dlsym(RTLD_NEXT, "ioctl");

    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);

    if ((unsigned long)req == FBIOGET_VSCREENINFO && arg) {
        int rc = real_ioctl(fd, req, arg);
        if (rc == 0) {
            struct fb_var_screeninfo *v = (struct fb_var_screeninfo *)arg;
            if (v->bits_per_pixel == 32 &&
                v->red.offset == 24 && v->green.offset == 16 && v->blue.offset == 8) {
                v->red.offset = 0;
                v->green.offset = 8;
                v->blue.offset = 16;
                v->transp.offset = 24;
            }
        }
        return rc;
    }

    if ((unsigned long)req == FBIOPUT_VSCREENINFO && arg) {
        struct fb_var_screeninfo *v = (struct fb_var_screeninfo *)arg;
        if (v->bits_per_pixel == 32 &&
            v->red.offset == 0 && v->green.offset == 8 && v->blue.offset == 16) {
            struct fb_var_screeninfo tmp;
            memcpy(&tmp, v, sizeof(tmp));
            tmp.red.offset = 24;
            tmp.green.offset = 16;
            tmp.blue.offset = 8;
            tmp.transp.offset = 0;
            int rc = real_ioctl(fd, req, &tmp);
            if (rc == 0) {
                tmp.red.offset = 0;
                tmp.green.offset = 8;
                tmp.blue.offset = 16;
                tmp.transp.offset = 24;
                memcpy(v, &tmp, sizeof(tmp));
            }
            return rc;
        }
    }

    int rc = real_ioctl(fd, req, arg);
    if (rc >= 0 && arg && (((unsigned long)req >> 8) & 0xFFUL) == 'E' && ((unsigned long)req & 0xFFUL) == 0x06UL) {
        if (strstr((const char *)arg, "cyttsp") != NULL) {
            g_touch_fd = fd;
            reset_touch_state();
        }
    }
    return rc;
}

int close(int fd) {
    static close_fn real_close = NULL;
    if (!real_close)
        real_close = (close_fn)dlsym(RTLD_NEXT, "close");

    if (fd >= 0 && fd == g_touch_fd) {
        g_touch_fd = -1;
        reset_touch_state();
    }
    return real_close(fd);
}

ssize_t read(int fd, void *buf, size_t count) {
    static read_fn real_read = NULL;
    if (!real_read)
        real_read = (read_fn)dlsym(RTLD_NEXT, "read");

    if (g_touch_fd < 0 || fd != g_touch_fd || count < sizeof(struct miro_ev) || !buf) {
        return real_read(fd, buf, count);
    }

    if (g_out_head == g_out_tail) {
        struct miro_ev in_buf[64];
        ssize_t r = real_read(fd, in_buf, sizeof(in_buf));
        if (r <= 0)
            return r;

        size_t n_ev = (size_t)r / sizeof(struct miro_ev);
        for (size_t i = 0; i < n_ev; i++) {
            if (g_frame_len < (sizeof(g_frame_buf) / sizeof(g_frame_buf[0]))) {
                g_frame_buf[g_frame_len++] = in_buf[i];
            }
            if ((in_buf[i].type == EV_SYN && in_buf[i].code == SYN_REPORT) ||
                g_frame_len == (sizeof(g_frame_buf) / sizeof(g_frame_buf[0]))) {
                flush_frame();
            }
        }
        if (g_out_head == g_out_tail) {
            errno = EAGAIN;
            return -1;
        }
    }

    size_t avail_ev = g_out_tail - g_out_head;
    size_t max_ev = count / sizeof(struct miro_ev);
    size_t copy_ev = avail_ev < max_ev ? avail_ev : max_ev;
    size_t copy_bytes = copy_ev * sizeof(struct miro_ev);
    memcpy(buf, &g_out_buf[g_out_head], copy_bytes);
    g_out_head += copy_ev;
    if (g_out_head == g_out_tail) {
        g_out_head = 0;
        g_out_tail = 0;
    }
    return (ssize_t)copy_bytes;
}

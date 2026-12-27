#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define W 320
#define H 480
#define NUM_ITEMS 3

/* Clean minimal 5x7 font for ASCII 32..126 */
static const uint8_t FONT5X7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
    {0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
    {0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},{0x7F,0x10,0x28,0x44,0x00},
    {0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
    {0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
    {0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x10,0x08,0x08,0x10,0x08}
};

static const char *ITEMS[NUM_ITEMS] = {
    "postmarketOS (XFCE)",
    "Recovery",
    "Fastboot (Bootloader)"
};

static uint32_t *g_fb = NULL;
static int g_stride_px = W;
static struct fb_var_screeninfo g_vi;
static int g_fb_fd = -1;

static uint32_t pack_rgba(uint8_t r, uint8_t g, uint8_t b) {
    /* msm_fb physical memory is RGBA_8888 (R byte 0, G byte 1, B byte 2, A byte 3) */
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | 0xFF000000U;
}

static void fill_rect(int x, int y, int w, int h, uint32_t col) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int row = y; row < y + h; row++) {
        uint32_t *p = g_fb + row * g_stride_px + x;
        for (int i = 0; i < w; i++) p[i] = col;
    }
}

static void draw_text(int x, int y, const char *s, int scale, uint32_t col) {
    int cx = x;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 32 && c <= 126) {
            const uint8_t *g = FONT5X7[c - 32];
            for (int col_i = 0; col_i < 5; col_i++) {
                uint8_t bits = g[col_i];
                for (int row_i = 0; row_i < 7; row_i++) {
                    if (bits & (1 << row_i)) {
                        fill_rect(cx + col_i * scale, y + row_i * scale, scale, scale, col);
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

static void draw_centered(int y, const char *s, int scale, uint32_t col) {
    int len = (int)strlen(s);
    int tw = len * 6 * scale - scale;
    draw_text((W - tw) / 2, y, s, scale, col);
}

static int item_y(int idx) {
    return 140 + idx * 66;
}

static void render(int sel, int secs_left, int auto_active) {
    uint32_t bg = pack_rgba(14, 17, 23);
    uint32_t hdr = pack_rgba(22, 27, 34);
    uint32_t card = pack_rgba(30, 36, 46);
    uint32_t card_sel = pack_rgba(31, 111, 235);
    uint32_t border = pack_rgba(56, 68, 84);
    uint32_t fg = pack_rgba(235, 240, 246);
    uint32_t muted = pack_rgba(145, 158, 176);
    uint32_t accent = pack_rgba(88, 166, 255);
    uint32_t yellow = pack_rgba(255, 216, 74);

    fill_rect(0, 0, W, H, bg);
    fill_rect(0, 0, W, 92, hdr);
    fill_rect(0, 92, W, 2, yellow);

    draw_centered(22, "XPERIA", 2, yellow);
    draw_centered(52, "BOOT MENU", 2, fg);

    for (int i = 0; i < NUM_ITEMS; i++) {
        int y = item_y(i);
        uint32_t c = (i == sel) ? card_sel : card;
        fill_rect(18, y, W - 36, 48, border);
        fill_rect(20, y + 2, W - 40, 44, c);
        draw_text(32, y + 17, ITEMS[i], 2, fg);
    }

    char footer[40];
    if (auto_active) {
        snprintf(footer, sizeof(footer), "Auto-boot in %d s", secs_left);
        draw_centered(392, footer, 2, accent);
    } else {
        draw_centered(392, "Manual selection", 2, muted);
    }
    draw_centered(432, "Vol+/-: Move  Power: OK", 1, muted);
    draw_centered(448, "Or tap an option above", 1, muted);

    g_vi.yoffset = 0;
    g_vi.activate = FB_ACTIVATE_NOW;
    (void)ioctl(g_fb_fd, FBIOPAN_DISPLAY, &g_vi);
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

int main(void) {
    g_fb_fd = open("/dev/fb0", O_RDWR);
    if (g_fb_fd < 0)
        return 1; /* fallback to postmarketOS */

    struct fb_fix_screeninfo fi;
    if (ioctl(g_fb_fd, FBIOGET_FSCREENINFO, &fi) < 0 ||
        ioctl(g_fb_fd, FBIOGET_VSCREENINFO, &g_vi) < 0) {
        close(g_fb_fd);
        return 1;
    }

    size_t map_len = fi.smem_len;
    uint8_t *base = mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_SHARED, g_fb_fd, 0);
    if (base == MAP_FAILED) {
        close(g_fb_fd);
        return 1;
    }
    g_fb = (uint32_t *)base;
    g_stride_px = (int)(fi.line_length / 4);

    /* Ensure backlight is visible */
    int bl = open("/sys/class/backlight/msmfb_bl0/brightness", O_WRONLY);
    if (bl >= 0) { (void)write(bl, "127\n", 4); close(bl); }

    const char *devs[3] = { "/dev/input/event2", "/dev/input/event7", "/dev/input/event3" };
    struct pollfd pfds[3];
    for (int i = 0; i < 3; i++) {
        pfds[i].fd = open(devs[i], O_RDONLY | O_NONBLOCK);
        pfds[i].events = POLLIN;
    }

    int sel = 0;
    int auto_active = 1;
    long deadline = now_ms() + 5000;
    int last_secs = -1;
    int tx = -1, ty = -1, tp = -1;

    render(sel, 5, auto_active);
    last_secs = 5;

    int choice = 1;
    for (;;) {
        long t = now_ms();
        if (auto_active) {
            if (t >= deadline) {
                choice = sel + 1;
                break;
            }
            int secs = (int)((deadline - t + 999) / 1000);
            if (secs != last_secs) {
                last_secs = secs;
                render(sel, secs, 1);
            }
        }

        int wait_ms = auto_active ? 200 : 1000;
        int r = poll(pfds, 3, wait_ms);
        if (r <= 0) continue;

        for (int i = 0; i < 3; i++) {
            if (pfds[i].fd < 0 || !(pfds[i].revents & POLLIN)) continue;
            struct input_event evs[16];
            ssize_t n = read(pfds[i].fd, evs, sizeof(evs));
            if (n <= 0) continue;
            int cnt = (int)(n / (ssize_t)sizeof(struct input_event));
            for (int j = 0; j < cnt; j++) {
                struct input_event *e = &evs[j];
                if (e->type == EV_KEY && e->value == 1) {
                    if (e->code == KEY_VOLUMEDOWN) {
                        auto_active = 0;
                        sel = (sel + 1) % NUM_ITEMS;
                        render(sel, 0, 0);
                    } else if (e->code == KEY_VOLUMEUP) {
                        auto_active = 0;
                        sel = (sel + NUM_ITEMS - 1) % NUM_ITEMS;
                        render(sel, 0, 0);
                    } else if (e->code == KEY_POWER) {
                        choice = sel + 1;
                        goto done;
                    }
                } else if (e->type == EV_ABS) {
                    if (e->code == ABS_MT_POSITION_X) tx = e->value;
                    else if (e->code == ABS_MT_POSITION_Y) ty = e->value;
                    else if (e->code == ABS_MT_PRESSURE) tp = e->value;
                } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
                    if (tx >= 0 && ty >= 0 && (tp < 0 || tp > 0) && ty <= 1030) {
                        int py = (ty * H) / 1024;
                        for (int k = 0; k < NUM_ITEMS; k++) {
                            int y0 = item_y(k);
                            if (py >= y0 && py <= y0 + 48) {
                                choice = k + 1;
                                render(k, 0, 0);
                                usleep(150000);
                                goto done;
                            }
                        }
                    }
                    tx = ty = tp = -1;
                }
            }
        }
    }

done:
    for (int i = 0; i < 3; i++)
        if (pfds[i].fd >= 0) close(pfds[i].fd);
    munmap(base, map_len);
    close(g_fb_fd);
    return choice;
}

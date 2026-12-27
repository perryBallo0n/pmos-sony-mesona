#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <linux/fb.h>

/* Classic 5x7 ASCII bitmap font (chars 32..126), 5 column bytes per glyph,
 * bit 0 = top row, bit 6 = bottom row. */
static const uint8_t font5x7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /* 32 ' ' */
    {0x00,0x00,0x5F,0x00,0x00}, /* 33 '!' */
    {0x00,0x07,0x00,0x07,0x00}, /* 34 '"' */
    {0x14,0x7F,0x14,0x7F,0x14}, /* 35 '#' */
    {0x24,0x2A,0x7F,0x2A,0x12}, /* 36 '$' */
    {0x23,0x13,0x08,0x64,0x62}, /* 37 '%' */
    {0x36,0x49,0x55,0x22,0x50}, /* 38 '&' */
    {0x00,0x05,0x03,0x00,0x00}, /* 39 ''' */
    {0x00,0x1C,0x22,0x41,0x00}, /* 40 '(' */
    {0x00,0x41,0x22,0x1C,0x00}, /* 41 ')' */
    {0x08,0x2A,0x1C,0x2A,0x08}, /* 42 '*' */
    {0x08,0x08,0x3E,0x08,0x08}, /* 43 '+' */
    {0x00,0x50,0x30,0x00,0x00}, /* 44 ',' */
    {0x08,0x08,0x08,0x08,0x08}, /* 45 '-' */
    {0x00,0x60,0x60,0x00,0x00}, /* 46 '.' */
    {0x20,0x10,0x08,0x04,0x02}, /* 47 '/' */
    {0x3E,0x51,0x49,0x45,0x3E}, /* 48 '0' */
    {0x00,0x42,0x7F,0x40,0x00}, /* 49 '1' */
    {0x42,0x61,0x51,0x49,0x46}, /* 50 '2' */
    {0x21,0x41,0x45,0x4B,0x31}, /* 51 '3' */
    {0x18,0x14,0x12,0x7F,0x10}, /* 52 '4' */
    {0x27,0x45,0x45,0x45,0x39}, /* 53 '5' */
    {0x3C,0x4A,0x49,0x49,0x30}, /* 54 '6' */
    {0x01,0x71,0x09,0x05,0x03}, /* 55 '7' */
    {0x36,0x49,0x49,0x49,0x36}, /* 56 '8' */
    {0x06,0x49,0x49,0x29,0x1E}, /* 57 '9' */
    {0x00,0x36,0x36,0x00,0x00}, /* 58 ':' */
    {0x00,0x56,0x36,0x00,0x00}, /* 59 ';' */
    {0x00,0x08,0x14,0x22,0x41}, /* 60 '<' */
    {0x14,0x14,0x14,0x14,0x14}, /* 61 '=' */
    {0x41,0x22,0x14,0x08,0x00}, /* 62 '>' */
    {0x02,0x01,0x51,0x09,0x06}, /* 63 '?' */
    {0x32,0x49,0x79,0x41,0x3E}, /* 64 '@' */
    {0x7E,0x11,0x11,0x11,0x7E}, /* 65 'A' */
    {0x7F,0x49,0x49,0x49,0x36}, /* 66 'B' */
    {0x3E,0x41,0x41,0x41,0x22}, /* 67 'C' */
    {0x7F,0x41,0x41,0x22,0x1C}, /* 68 'D' */
    {0x7F,0x49,0x49,0x49,0x41}, /* 69 'E' */
    {0x7F,0x09,0x09,0x01,0x01}, /* 70 'F' */
    {0x3E,0x41,0x41,0x51,0x32}, /* 71 'G' */
    {0x7F,0x08,0x08,0x08,0x7F}, /* 72 'H' */
    {0x00,0x41,0x7F,0x41,0x00}, /* 73 'I' */
    {0x20,0x40,0x41,0x3F,0x01}, /* 74 'J' */
    {0x7F,0x08,0x14,0x22,0x41}, /* 75 'K' */
    {0x7F,0x40,0x40,0x40,0x40}, /* 76 'L' */
    {0x7F,0x02,0x04,0x02,0x7F}, /* 77 'M' */
    {0x7F,0x04,0x08,0x10,0x7F}, /* 78 'N' */
    {0x3E,0x41,0x41,0x41,0x3E}, /* 79 'O' */
    {0x7F,0x09,0x09,0x09,0x06}, /* 80 'P' */
    {0x3E,0x41,0x51,0x21,0x5E}, /* 81 'Q' */
    {0x7F,0x09,0x19,0x29,0x46}, /* 82 'R' */
    {0x46,0x49,0x49,0x49,0x31}, /* 83 'S' */
    {0x01,0x01,0x7F,0x01,0x01}, /* 84 'T' */
    {0x3F,0x40,0x40,0x40,0x3F}, /* 85 'U' */
    {0x1F,0x20,0x40,0x20,0x1F}, /* 86 'V' */
    {0x7F,0x20,0x18,0x20,0x7F}, /* 87 'W' */
    {0x63,0x14,0x08,0x14,0x63}, /* 88 'X' */
    {0x03,0x04,0x78,0x04,0x03}, /* 89 'Y' */
    {0x61,0x51,0x49,0x45,0x43}, /* 90 'Z' */
    {0x00,0x00,0x7F,0x41,0x41}, /* 91 '[' */
    {0x02,0x04,0x08,0x10,0x20}, /* 92 '\' */
    {0x41,0x41,0x7F,0x00,0x00}, /* 93 ']' */
    {0x04,0x02,0x01,0x02,0x04}, /* 94 '^' */
    {0x40,0x40,0x40,0x40,0x40}, /* 95 '_' */
    {0x00,0x01,0x02,0x04,0x00}, /* 96 '`' */
    {0x20,0x54,0x54,0x54,0x78}, /* 97 'a' */
    {0x7F,0x48,0x44,0x44,0x38}, /* 98 'b' */
    {0x38,0x44,0x44,0x44,0x20}, /* 99 'c' */
    {0x38,0x44,0x44,0x48,0x7F}, /* 100 'd' */
    {0x38,0x54,0x54,0x54,0x18}, /* 101 'e' */
    {0x08,0x7E,0x09,0x01,0x02}, /* 102 'f' */
    {0x08,0x14,0x54,0x54,0x3C}, /* 103 'g' */
    {0x7F,0x08,0x04,0x04,0x78}, /* 104 'h' */
    {0x00,0x44,0x7D,0x40,0x00}, /* 105 'i' */
    {0x20,0x40,0x44,0x3D,0x00}, /* 106 'j' */
    {0x00,0x7F,0x10,0x28,0x44}, /* 107 'k' */
    {0x00,0x41,0x7F,0x40,0x00}, /* 108 'l' */
    {0x7C,0x04,0x18,0x04,0x78}, /* 109 'm' */
    {0x7C,0x08,0x04,0x04,0x78}, /* 110 'n' */
    {0x38,0x44,0x44,0x44,0x38}, /* 111 'o' */
    {0x7C,0x14,0x14,0x14,0x08}, /* 112 'p' */
    {0x08,0x14,0x14,0x18,0x7C}, /* 113 'q' */
    {0x7C,0x08,0x04,0x04,0x08}, /* 114 'r' */
    {0x48,0x54,0x54,0x54,0x20}, /* 115 's' */
    {0x04,0x3F,0x44,0x40,0x20}, /* 116 't' */
    {0x3C,0x40,0x40,0x20,0x7C}, /* 117 'u' */
    {0x1C,0x20,0x40,0x20,0x1C}, /* 118 'v' */
    {0x3C,0x40,0x30,0x40,0x3C}, /* 119 'w' */
    {0x44,0x28,0x10,0x28,0x44}, /* 120 'x' */
    {0x0C,0x50,0x50,0x50,0x3C}, /* 121 'y' */
    {0x44,0x64,0x54,0x4C,0x44}, /* 122 'z' */
    {0x00,0x08,0x36,0x41,0x00}, /* 123 '{' */
    {0x00,0x00,0x7F,0x00,0x00}, /* 124 '|' */
    {0x00,0x41,0x36,0x08,0x00}, /* 125 '}' */
    {0x08,0x08,0x2A,0x1C,0x08}, /* 126 '~' */
};

#define CELL_W 6
#define CELL_H 9
#define COLS   52
#define ROWS   52
#define X_OFF  4
#define Y_OFF  6

#define COL_BLACK   0
#define COL_RED     1
#define COL_GREEN   2
#define COL_YELLOW  3
#define COL_BLUE    4
#define COL_MAGENTA 5
#define COL_CYAN    6
#define COL_WHITE   7
#define COL_GRAY    8
#define COL_BRED    9
#define COL_BGREEN  10
#define COL_BYELLOW 11
#define COL_BBLUE   12
#define COL_BMAG    13
#define COL_BCYAN   14
#define COL_BWHITE  15

static const uint8_t palette_rgb[16][3] = {
    {  0,   0,   0}, /* 0 black */
    {210,  60,  60}, /* 1 red */
    { 70, 200,  90}, /* 2 green */
    {230, 190,  60}, /* 3 yellow */
    { 80, 130, 230}, /* 4 blue */
    {200,  90, 200}, /* 5 magenta */
    { 70, 200, 210}, /* 6 cyan */
    {215, 220, 225}, /* 7 white/light gray */
    {110, 115, 125}, /* 8 bright black/gray */
    {255,  85,  85}, /* 9 bright red */
    { 95, 245, 115}, /* 10 bright green */
    {255, 225,  90}, /* 11 bright yellow */
    {110, 170, 255}, /* 12 bright blue */
    {240, 120, 240}, /* 13 bright magenta */
    {100, 235, 245}, /* 14 bright cyan */
    {255, 255, 255}, /* 15 bright white */
};

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig) {
    (void)sig;
    g_stop = 1;
}

static int g_fb = -1;
static struct fb_fix_screeninfo g_finfo;
static struct fb_var_screeninfo g_vinfo;
static uint8_t *g_fbmem = NULL;
static size_t g_fblen = 0;
static uint32_t g_pal[16];
static uint32_t g_bg = 0;

static char g_ch[ROWS][COLS];
static uint8_t g_fg[ROWS][COLS];
static int g_row = 0;
static int g_col = 0;
static uint8_t g_cur_fg = COL_WHITE;
static int g_bold = 0;

/* Xperia Miro msm_fb reports red=24/green=16/blue=8/transp=0, but the real
 * hardware byte layout is Android RGBA_8888: [R, G, B, A] in LE memory. */
static uint32_t pack_rgb(uint8_t r, uint8_t g, uint8_t b) {
    return ((uint32_t)0xFFu << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

static int g_flushes = 0;

static void fb_log(const char *msg) {
    int fd = open("/var/log/miro-fbcon.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        size_t n = strlen(msg);
        ssize_t r = write(fd, msg, n);
        (void)r;
        close(fd);
    }
}

static void ensure_backlight(void) {
    const char *path = "/sys/class/backlight/msmfb_bl0/brightness";
    const char *vals[2] = { "115\n", "127\n" };
    char logbuf[128];
    for (int i = 0; i < 2; i++) {
        int fd = open(path, O_WRONLY);
        if (fd < 0) {
            snprintf(logbuf, sizeof(logbuf), "[miro-fbcon] backlight open failed errno=%d\n", errno);
            fb_log(logbuf);
            return;
        }
        size_t len = strlen(vals[i]);
        ssize_t w = write(fd, vals[i], len);
        int err = (w < 0) ? errno : 0;
        close(fd);
        snprintf(logbuf, sizeof(logbuf), "[miro-fbcon] backlight write %d w=%zd errno=%d\n",
                 i == 0 ? 115 : 127, w, err);
        fb_log(logbuf);
        if (i == 0) usleep(10000);
    }
}

static void init_palette(void) {
    g_bg = pack_rgb(8, 10, 14);
    for (int i = 0; i < 16; i++)
        g_pal[i] = pack_rgb(palette_rgb[i][0], palette_rgb[i][1], palette_rgb[i][2]);
}

static void grid_clear(void) {
    memset(g_ch, ' ', sizeof(g_ch));
    memset(g_fg, COL_WHITE, sizeof(g_fg));
    g_row = 0;
    g_col = 0;
}

static void grid_newline(void) {
    g_col = 0;
    if (g_row + 1 < ROWS) {
        g_row++;
    } else {
        memmove(g_ch[0], g_ch[1], (ROWS - 1) * COLS);
        memmove(g_fg[0], g_fg[1], (ROWS - 1) * COLS);
        memset(g_ch[ROWS - 1], ' ', COLS);
        memset(g_fg[ROWS - 1], COL_WHITE, COLS);
    }
}

static void grid_putc(char c, uint8_t color) {
    if (c == '\r') {
        return;
    }
    if (c == '\n') {
        grid_newline();
        return;
    }
    if (c == '\t') {
        int next = (g_col + 4) & ~3;
        while (g_col < next && g_col < COLS) {
            g_ch[g_row][g_col] = ' ';
            g_fg[g_row][g_col] = color;
            g_col++;
        }
        return;
    }
    if ((unsigned char)c < 32 || (unsigned char)c > 126)
        c = ' ';
    if (g_col >= COLS)
        grid_newline();
    g_ch[g_row][g_col] = c;
    g_fg[g_row][g_col] = color;
    g_col++;
}

static void grid_puts(const char *s, uint8_t color) {
    while (*s)
        grid_putc(*s++, color);
}

static void apply_sgr(const char *params) {
    if (!*params) {
        g_cur_fg = COL_WHITE;
        g_bold = 0;
        return;
    }
    const char *p = params;
    while (*p) {
        int val = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10 + (*p - '0');
            p++;
        }
        if (val == 0) {
            g_cur_fg = COL_WHITE;
            g_bold = 0;
        } else if (val == 1) {
            g_bold = 1;
            if (g_cur_fg < 8) g_cur_fg += 8;
        } else if (val == 22) {
            g_bold = 0;
            if (g_cur_fg >= 8) g_cur_fg -= 8;
        } else if (val >= 30 && val <= 37) {
            g_cur_fg = (uint8_t)((val - 30) + (g_bold ? 8 : 0));
        } else if (val == 39) {
            g_cur_fg = COL_WHITE;
        } else if (val >= 90 && val <= 97) {
            g_cur_fg = (uint8_t)(val - 90 + 8);
        }
        if (*p == ';') p++;
        else break;
    }
}

/* Feed ANSI-encoded stream bytes (e.g. from /var/log/rc.log) */
static void feed_ansi(const char *buf, size_t len) {
    static int state = 0; /* 0=normal, 1=ESC, 2=CSI */
    static char csi[64];
    static size_t csi_len = 0;

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)buf[i];
        if (state == 0) {
            if (c == 0x1b) {
                state = 1;
            } else {
                grid_putc((char)c, g_cur_fg);
            }
        } else if (state == 1) {
            if (c == '[') {
                state = 2;
                csi_len = 0;
            } else {
                state = 0;
            }
        } else if (state == 2) {
            if (c >= 0x40 && c <= 0x7e) {
                csi[csi_len] = '\0';
                if (c == 'm') {
                    apply_sgr(csi);
                } else if (c == 'C') {
                    /* OpenRC uses CSI C to space before [ ok ] */
                    grid_putc(' ', g_cur_fg);
                    grid_putc(' ', g_cur_fg);
                }
                state = 0;
            } else if (csi_len + 1 < sizeof(csi)) {
                csi[csi_len++] = (char)c;
            }
        }
    }
}

static void fb_flush(void) {
    if (!g_fbmem)
        return;
    uint32_t stride = g_finfo.line_length ? g_finfo.line_length : (g_vinfo.xres * (g_vinfo.bits_per_pixel / 8));
    if (g_vinfo.bits_per_pixel == 32) {
        /* Clear screen buffer to dark background */
        for (uint32_t y = 0; y < g_vinfo.yres; y++) {
            uint32_t *line = (uint32_t *)(g_fbmem + y * stride);
            for (uint32_t x = 0; x < g_vinfo.xres; x++)
                line[x] = g_bg;
        }
        /* Draw glyphs */
        for (int r = 0; r < ROWS; r++) {
            int py0 = Y_OFF + r * CELL_H;
            if (py0 + 7 > (int)g_vinfo.yres) break;
            for (int c = 0; c < COLS; c++) {
                unsigned char ch = (unsigned char)g_ch[r][c];
                if (ch <= 32 || ch > 126) continue;
                int px0 = X_OFF + c * CELL_W;
                if (px0 + 5 > (int)g_vinfo.xres) break;
                uint32_t fg = g_pal[g_fg[r][c] & 15];
                const uint8_t *g = font5x7[ch - 32];
                for (int gx = 0; gx < 5; gx++) {
                    uint8_t colbits = g[gx];
                    if (!colbits) continue;
                    for (int gy = 0; gy < 7; gy++) {
                        if (colbits & (1u << gy)) {
                            uint32_t *line = (uint32_t *)(g_fbmem + (py0 + gy) * stride);
                            line[px0 + gx] = fg;
                        }
                    }
                }
            }
        }
    }
    g_vinfo.xoffset = 0;
    g_vinfo.yoffset = 0;
    g_vinfo.activate = FB_ACTIVATE_NOW;
    int rc = ioctl(g_fb, FBIOPAN_DISPLAY, &g_vinfo);
    int err = (rc < 0) ? errno : 0;
    g_flushes++;
    static int first_pan_logged = 0;
    if (!first_pan_logged) {
        char logbuf[96];
        snprintf(logbuf, sizeof(logbuf), "[miro-fbcon] first pan rc=%d errno=%d\n", rc, err);
        fb_log(logbuf);
        first_pan_logged = 1;
    }
}

static int is_noisy_kmsg(const char *line) {
    return strstr(line, "bq27520") != NULL ||
           strstr(line, "msm_batt_update") != NULL ||
           strstr(line, "3p5:") != NULL ||
           strstr(line, "BATT:") != NULL ||
           strstr(line, "msmrtc_set_wakeup") != NULL;
}

static int load_dmesg_lines(int dry_run) {
    static char kbuf[65536];
    long n = syscall(SYS_syslog, 3 /* SYSLOG_ACTION_READ_ALL */, kbuf, sizeof(kbuf) - 1);
    if (n <= 0)
        return 0;
    kbuf[n] = '\0';

    /* Keep the most recent 20 non-noisy lines via ring buffer */
    const char *kept[20];
    int total = 0;
    char *p = kbuf;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        if (!is_noisy_kmsg(p) && *p) {
            kept[total % 20] = p;
            total++;
        }
        if (!nl) break;
        p = nl + 1;
    }

    int count = total < 20 ? total : 20;
    int start = total < 20 ? 0 : (total % 20);
    int shown = 0;
    for (int i = 0; i < count; i++) {
        const char *ln = kept[(start + i) % 20];
        /* Strip syslog priority <N> */
        if (ln[0] == '<') {
            const char *gt = strchr(ln, '>');
            if (gt) ln = gt + 1;
        }
        /* Highlight timestamp [   x.xxx] in cyan */
        if (ln[0] == '[') {
            const char *rb = strchr(ln, ']');
            if (rb && (rb - ln) < 16) {
                if (!dry_run) {
                    for (const char *t = ln; t <= rb; t++)
                        grid_putc(*t, COL_CYAN);
                    grid_puts(rb + 1, COL_WHITE);
                    grid_newline();
                }
                shown++;
                continue;
            }
        }
        if (!dry_run) {
            grid_puts(ln, COL_WHITE);
            grid_newline();
        }
        shown++;
    }
    return shown;
}

int main(int argc, char **argv) {
    int test_mode = (argc > 1 && strcmp(argv[1], "--test") == 0);
    int fg_mode = (argc > 1 && strcmp(argv[1], "--fg") == 0);

    if (!test_mode && !fg_mode) {
        if (daemon(0, 0) < 0)
            return 1;
    }

    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    if (!test_mode) {
        unlink("/var/log/miro-fbcon.log");
        fb_log("[miro-fbcon] started\n");
    }

    g_fb = open("/dev/fb0", test_mode ? O_RDONLY : O_RDWR);
    if (g_fb < 0) {
        if (!test_mode) fb_log("[miro-fbcon] ERROR: open /dev/fb0 failed\n");
        else perror("open /dev/fb0");
        return 1;
    }

    if (ioctl(g_fb, FBIOGET_FSCREENINFO, &g_finfo) < 0) {
        perror("FBIOGET_FSCREENINFO");
        return 1;
    }
    if (ioctl(g_fb, FBIOGET_VSCREENINFO, &g_vinfo) < 0) {
        perror("FBIOGET_VSCREENINFO");
        return 1;
    }

    init_palette();
    uint32_t stride = g_finfo.line_length ? g_finfo.line_length : (g_vinfo.xres * (g_vinfo.bits_per_pixel / 8));

    if (test_mode) {
        int dlines = load_dmesg_lines(1);
        int rlines = 0;
        FILE *rf = fopen("/var/log/rc.log", "r");
        if (rf) {
            char tmp[256];
            while (fgets(tmp, sizeof(tmp), rf)) rlines++;
            fclose(rf);
        }
        printf("FB_INFO: %ux%u %ubpp line_len=%u smem_len=%u red=%u/%u green=%u/%u blue=%u/%u transp=%u/%u\n",
               g_vinfo.xres, g_vinfo.yres, g_vinfo.bits_per_pixel,
               stride, g_finfo.smem_len,
               g_vinfo.red.offset, g_vinfo.red.length,
               g_vinfo.green.offset, g_vinfo.green.length,
               g_vinfo.blue.offset, g_vinfo.blue.length,
               g_vinfo.transp.offset, g_vinfo.transp.length);
        printf("DMESG_SHOWN=%d RC_LOG_LINES=%d\n", dlines, rlines);
        close(g_fb);
        return 0;
    }

    g_fblen = g_finfo.smem_len ? g_finfo.smem_len : (size_t)(g_vinfo.yres * stride);
    g_fbmem = (uint8_t *)mmap(NULL, g_fblen, PROT_READ | PROT_WRITE, MAP_SHARED, g_fb, 0);
    if (g_fbmem == MAP_FAILED) {
        perror("mmap /dev/fb0");
        close(g_fb);
        return 1;
    }

    ensure_backlight();

    grid_clear();
    grid_puts("postmarketOS v25.06 (Alpine 3.22) - Xperia Miro", COL_BCYAN);
    grid_newline();
    grid_puts("----------------------------------------------------", COL_GRAY);
    grid_newline();
    load_dmesg_lines(0);
    grid_puts("----------------------------------------------------", COL_GRAY);
    grid_newline();
    grid_puts("OpenRC boot log:", COL_BGREEN);
    grid_newline();
    fb_flush();
    fb_log("[miro-fbcon] flushed dmesg\n");

    int rcfd = -1;
    off_t rc_off = 0;
    unsigned long rc_bytes_total = 0;
    int gui_msg_shown = 0;
    char buf[2048];
    const char *exit_reason = "sigterm";

    struct timespec start_ts, now_ts;
    clock_gettime(CLOCK_MONOTONIC, &start_ts);

    int tick = 0;
    while (!g_stop) {
        if (access("/tmp/.X0-lock", F_OK) == 0 || access("/tmp/.X11-unix/X0", F_OK) == 0) {
            exit_reason = "X0_ready";
            break;
        }

        clock_gettime(CLOCK_MONOTONIC, &now_ts);
        if (now_ts.tv_sec - start_ts.tv_sec > 90) {
            exit_reason = "timeout";
            break;
        }

        int dirty = 0;
        if (rcfd < 0) {
            rcfd = open("/var/log/rc.log", O_RDONLY);
            rc_off = 0;
        }
        if (rcfd >= 0) {
            struct stat st;
            if (fstat(rcfd, &st) == 0 && st.st_size < rc_off) {
                /* File was truncated or rotated */
                close(rcfd);
                rcfd = open("/var/log/rc.log", O_RDONLY);
                rc_off = 0;
            }
            if (rcfd >= 0) {
                ssize_t r;
                while ((r = read(rcfd, buf, sizeof(buf))) > 0) {
                    feed_ansi(buf, (size_t)r);
                    rc_off += r;
                    rc_bytes_total += (unsigned long)r;
                    dirty = 1;
                }
            }
        }

        if (!gui_msg_shown && access("/var/log/miro-gui.log", F_OK) == 0) {
            grid_puts("Starting XFCE 4.20...", COL_BGREEN);
            grid_newline();
            gui_msg_shown = 1;
            dirty = 1;
        }

        if (dirty || (tick % 3 == 0))
            fb_flush();

        tick++;
        usleep(100000);
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "[miro-fbcon] exiting reason=%s rc_bytes=%lu flushes=%d\n",
             exit_reason, rc_bytes_total, g_flushes);
    fb_log(msg);
    if (rcfd >= 0) close(rcfd);
    munmap(g_fbmem, g_fblen);
    close(g_fb);
    return 0;
}

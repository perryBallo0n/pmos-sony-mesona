#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "miro-ximage.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum screen_mode { MODE_MENU, MODE_TETRIS, MODE_SNAKE, MODE_2048 };
struct btn { int x, y, w, h; const char *label; int id; };

static volatile sig_atomic_t g_quit = 0;
static void on_sig(int s) { (void)s; g_quit = 1; }

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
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

static bool hit(const struct btn *b, int x, int y) {
    return x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h;
}

/* ==================== HIGH SCORES ==================== */
struct scores { int tetris, snake, g2048; };
static struct scores g_best = {0};

static void scores_path(char *out, size_t sz) {
    const char *home = getenv("HOME");
    if (!home) home = "/home/user";
    snprintf(out, sz, "%s/.local/share/miro-arcade.scores", home);
}

static void load_scores(void) {
    char p[256];
    scores_path(p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (!f) return;
    if (fscanf(f, "%d %d %d", &g_best.tetris, &g_best.snake, &g_best.g2048) != 3) {}
    fclose(f);
}

static void save_scores(void) {
    char p[256], dir[256];
    const char *home = getenv("HOME");
    if (!home) home = "/home/user";
    snprintf(dir, sizeof(dir), "%s/.local/share", home);
    mkdir(dir, 0755);
    scores_path(p, sizeof(p));
    FILE *f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "%d %d %d\n", g_best.tetris, g_best.snake, g_best.g2048);
    fclose(f);
}

/* ==================== TETRIS ==================== */
#define TW 10
#define TH 20
static const uint8_t TET_SHAPES[7][4][4] = {
    {{0,0,0,0},{1,1,1,1},{0,0,0,0},{0,0,0,0}}, /* I */
    {{1,1,0,0},{1,1,0,0},{0,0,0,0},{0,0,0,0}}, /* O */
    {{0,1,0,0},{1,1,1,0},{0,0,0,0},{0,0,0,0}}, /* T */
    {{0,1,1,0},{1,1,0,0},{0,0,0,0},{0,0,0,0}}, /* S */
    {{1,1,0,0},{0,1,1,0},{0,0,0,0},{0,0,0,0}}, /* Z */
    {{1,0,0,0},{1,1,1,0},{0,0,0,0},{0,0,0,0}}, /* J */
    {{0,0,1,0},{1,1,1,0},{0,0,0,0},{0,0,0,0}}, /* L */
};
static const double TET_COL[8][3] = {
    {0.10,0.12,0.16}, {0.20,0.85,0.95}, {0.98,0.85,0.20}, {0.72,0.35,0.95},
    {0.25,0.88,0.42}, {0.96,0.30,0.32}, {0.28,0.52,0.98}, {0.98,0.58,0.18}
};

struct tetris {
    uint8_t board[TH][TW];
    uint8_t piece[4][4];
    int ptype, px, py;
    int score, lines;
    bool over;
    int64_t next_tick;
};
static struct tetris g_tet;

static void tet_spawn(void) {
    g_tet.ptype = rand() % 7;
    memcpy(g_tet.piece, TET_SHAPES[g_tet.ptype], sizeof(g_tet.piece));
    g_tet.px = 3;
    g_tet.py = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (g_tet.piece[y][x] && g_tet.board[g_tet.py + y][g_tet.px + x])
                g_tet.over = true;
}

static void tet_reset(void) {
    memset(&g_tet, 0, sizeof(g_tet));
    tet_spawn();
    g_tet.next_tick = now_ms() + 550;
}

static bool tet_valid(int nx, int ny, const uint8_t p[4][4]) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            if (!p[y][x]) continue;
            int bx = nx + x, by = ny + y;
            if (bx < 0 || bx >= TW || by < 0 || by >= TH) return false;
            if (g_tet.board[by][bx]) return false;
        }
    return true;
}

static void tet_lock(void) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (g_tet.piece[y][x] && g_tet.py + y >= 0 && g_tet.py + y < TH)
                g_tet.board[g_tet.py + y][g_tet.px + x] = (uint8_t)(g_tet.ptype + 1);
    int cleared = 0;
    for (int y = TH - 1; y >= 0; y--) {
        bool full = true;
        for (int x = 0; x < TW; x++) if (!g_tet.board[y][x]) full = false;
        if (full) {
            cleared++;
            for (int r = y; r > 0; r--) memcpy(g_tet.board[r], g_tet.board[r - 1], TW);
            memset(g_tet.board[0], 0, TW);
            y++;
        }
    }
    if (cleared) {
        static const int pts[5] = {0, 100, 300, 500, 800};
        g_tet.lines += cleared;
        g_tet.score += pts[cleared];
        if (g_tet.score > g_best.tetris) { g_best.tetris = g_tet.score; save_scores(); }
    }
    tet_spawn();
}

static void tet_rotate(void) {
    if (g_tet.over) return;
    uint8_t r[4][4] = {0};
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            r[x][3 - y] = g_tet.piece[y][x];
    int kicks[5] = {0, -1, 1, -2, 2};
    for (int i = 0; i < 5; i++) {
        if (tet_valid(g_tet.px + kicks[i], g_tet.py, r)) {
            g_tet.px += kicks[i];
            memcpy(g_tet.piece, r, sizeof(r));
            return;
        }
    }
}

static void tet_move(int dx, int dy) {
    if (g_tet.over) return;
    if (tet_valid(g_tet.px + dx, g_tet.py + dy, g_tet.piece)) {
        g_tet.px += dx;
        g_tet.py += dy;
    } else if (dy > 0) {
        tet_lock();
    }
}

static void tet_drop(void) {
    if (g_tet.over) { tet_reset(); return; }
    while (tet_valid(g_tet.px, g_tet.py + 1, g_tet.piece)) {
        g_tet.py++;
        g_tet.score += 1;
    }
    tet_lock();
}

static void tet_tick(int64_t t) {
    if (g_tet.over || t < g_tet.next_tick) return;
    tet_move(0, 1);
    int spd = 550 - (g_tet.lines / 5) * 45;
    if (spd < 150) spd = 150;
    g_tet.next_tick = t + spd;
}

/* ==================== SNAKE ==================== */
#define SN 16
struct pt { int x, y; };
struct snake {
    struct pt body[SN * SN];
    int len, dx, dy, ndx, ndy;
    struct pt food;
    int score;
    bool over;
    int64_t next_tick;
};
static struct snake g_snk;

static void snk_food(void) {
    for (int tries = 0; tries < 256; tries++) {
        int x = rand() % SN, y = rand() % SN;
        bool bad = false;
        for (int i = 0; i < g_snk.len; i++)
            if (g_snk.body[i].x == x && g_snk.body[i].y == y) { bad = true; break; }
        if (!bad) { g_snk.food = (struct pt){x, y}; return; }
    }
}

static void snk_reset(void) {
    memset(&g_snk, 0, sizeof(g_snk));
    g_snk.len = 3;
    g_snk.body[0] = (struct pt){8, 8};
    g_snk.body[1] = (struct pt){7, 8};
    g_snk.body[2] = (struct pt){6, 8};
    g_snk.dx = g_snk.ndx = 1;
    g_snk.dy = g_snk.ndy = 0;
    snk_food();
    g_snk.next_tick = now_ms() + 190;
}

static void snk_dir(int dx, int dy) {
    if (dx == -g_snk.dx && dy == -g_snk.dy) return;
    g_snk.ndx = dx; g_snk.ndy = dy;
}

static void snk_tick(int64_t t) {
    if (g_snk.over || t < g_snk.next_tick) return;
    g_snk.dx = g_snk.ndx; g_snk.dy = g_snk.ndy;
    int nx = g_snk.body[0].x + g_snk.dx;
    int ny = g_snk.body[0].y + g_snk.dy;
    if (nx < 0 || nx >= SN || ny < 0 || ny >= SN) { g_snk.over = true; return; }
    for (int i = 0; i < g_snk.len; i++)
        if (g_snk.body[i].x == nx && g_snk.body[i].y == ny) { g_snk.over = true; return; }
    bool eat = (nx == g_snk.food.x && ny == g_snk.food.y);
    int nl = eat ? (g_snk.len + 1) : g_snk.len;
    if (nl > SN * SN) nl = SN * SN;
    for (int i = nl - 1; i > 0; i--) g_snk.body[i] = g_snk.body[i - 1];
    g_snk.body[0] = (struct pt){nx, ny};
    g_snk.len = nl;
    if (eat) {
        g_snk.score += 10;
        if (g_snk.score > g_best.snake) { g_best.snake = g_snk.score; save_scores(); }
        snk_food();
    }
    int spd = 190 - (g_snk.score / 50) * 12;
    if (spd < 90) spd = 90;
    g_snk.next_tick = t + spd;
}

/* ==================== 2048 ==================== */
struct g2048 {
    int grid[4][4];
    int score;
    bool over;
};
static struct g2048 g_2k;

static void g2k_spawn(void) {
    struct pt empty[16];
    int n = 0;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            if (!g_2k.grid[r][c]) empty[n++] = (struct pt){c, r};
    if (!n) return;
    struct pt p = empty[rand() % n];
    g_2k.grid[p.y][p.x] = (rand() % 10 == 0) ? 4 : 2;
}

static bool g2k_can_move(void) {
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            int v = g_2k.grid[r][c];
            if (!v) return true;
            if (r < 3 && g_2k.grid[r + 1][c] == v) return true;
            if (c < 3 && g_2k.grid[r][c + 1] == v) return true;
        }
    return false;
}

static void g2k_reset(void) {
    memset(&g_2k, 0, sizeof(g_2k));
    g2k_spawn();
    g2k_spawn();
}

static void g2k_slide(int dir) { /* 0=L, 1=R, 2=U, 3=D */
    bool moved = false;
    for (int i = 0; i < 4; i++) {
        int line[4] = {0}, out[4] = {0}, n = 0;
        for (int j = 0; j < 4; j++) {
            int r = (dir == 2) ? j : (dir == 3) ? (3 - j) : i;
            int c = (dir == 0) ? j : (dir == 1) ? (3 - j) : i;
            line[j] = g_2k.grid[r][c];
            if (line[j]) out[n++] = line[j];
        }
        int res[4] = {0}, k = 0;
        for (int j = 0; j < n; j++) {
            if (j + 1 < n && out[j] == out[j + 1]) {
                res[k++] = out[j] * 2;
                g_2k.score += out[j] * 2;
                j++;
            } else {
                res[k++] = out[j];
            }
        }
        for (int j = 0; j < 4; j++) {
            int r = (dir == 2) ? j : (dir == 3) ? (3 - j) : i;
            int c = (dir == 0) ? j : (dir == 1) ? (3 - j) : i;
            if (g_2k.grid[r][c] != res[j]) moved = true;
            g_2k.grid[r][c] = res[j];
        }
    }
    if (moved) {
        if (g_2k.score > g_best.g2048) { g_best.g2048 = g_2k.score; save_scores(); }
        g2k_spawn();
        if (!g2k_can_move()) g_2k.over = true;
    }
}

static void g2k_tile_color(int v, double *r, double *g, double *b) {
    switch (v) {
    case 0:    *r=0.14; *g=0.17; *b=0.23; break;
    case 2:    *r=0.24; *g=0.30; *b=0.40; break;
    case 4:    *r=0.22; *g=0.42; *b=0.58; break;
    case 8:    *r=0.92; *g=0.52; *b=0.20; break;
    case 16:   *r=0.94; *g=0.38; *b=0.20; break;
    case 32:   *r=0.95; *g=0.26; *b=0.28; break;
    case 64:   *r=0.88; *g=0.18; *b=0.45; break;
    case 128:  *r=0.92; *g=0.76; *b=0.20; break;
    case 256:  *r=0.95; *g=0.68; *b=0.12; break;
    case 512:  *r=0.48; *g=0.80; *b=0.25; break;
    case 1024: *r=0.20; *g=0.76; *b=0.72; break;
    default:   *r=0.62; *g=0.35; *b=0.96; break;
    }
}

/* ==================== RENDERING ==================== */
static void draw_btn(cairo_t *cr, const struct btn *b, double rr, double gg, double bb) {
    round_rect(cr, b->x, b->y, b->w, b->h, 6);
    cairo_set_source_rgb(cr, rr, gg, bb);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, rr + 0.14, gg + 0.14, bb + 0.14);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    draw_txt(cr, b->x + b->w / 2.0, b->y + b->h / 2.0 + 4.5, 12, b->label, 0.95, 0.97, 1.0, true, 1);
}

static void render_all(cairo_t *cr, int W, int H, enum screen_mode mode,
                       struct btn *btns, int *nbtns) {
    *nbtns = 0;
    bool land = (W > H);
    cairo_set_source_rgb(cr, 0.06, 0.08, 0.11);
    cairo_paint(cr);

    /* Top bar */
    cairo_set_source_rgb(cr, 0.10, 0.13, 0.18);
    cairo_rectangle(cr, 0, 0, W, 30);
    cairo_fill(cr);

    const char *title = mode == MODE_MENU ? "Retro Arcade" :
                        mode == MODE_TETRIS ? "TETRIS" :
                        mode == MODE_SNAKE ? "SNAKE" : "2048";
    draw_txt(cr, 10, 20, 13, title, 0.35, 0.85, 0.98, true, 0);

    if (mode != MODE_MENU) {
        btns[*nbtns] = (struct btn){ W - 114, 4, 52, 22, "Reset", 98 };
        draw_btn(cr, &btns[(*nbtns)++], 0.22, 0.28, 0.38);
        btns[*nbtns] = (struct btn){ W - 56, 4, 50, 22, "Menu", 99 };
        draw_btn(cr, &btns[(*nbtns)++], 0.28, 0.22, 0.32);
    } else {
        btns[*nbtns] = (struct btn){ W - 56, 4, 50, 22, "Exit", 100 };
        draw_btn(cr, &btns[(*nbtns)++], 0.28, 0.22, 0.25);
    }

    char info[64];
    if (mode == MODE_MENU) {
        const char *names[3] = { "TETRIS", "SNAKE", "2048" };
        const char *subs[3] = { "Blocks & Lines", "Swipe or D-Pad", "Swipe to Merge" };
        int bests[3] = { g_best.tetris, g_best.snake, g_best.g2048 };
        double cols[3][3] = { {0.16,0.42,0.72}, {0.18,0.52,0.34}, {0.72,0.42,0.16} };

        for (int i = 0; i < 3; i++) {
            int bx, by, bw, bh;
            if (land) {
                bw = (W - 48) / 3; bh = H - 96;
                bx = 12 + i * (bw + 12); by = 52;
            } else {
                bw = W - 36; bh = 90;
                bx = 18; by = 54 + i * 108;
            }
            btns[*nbtns] = (struct btn){ bx, by, bw, bh, "", 1 + i };
            (*nbtns)++;
            round_rect(cr, bx, by, bw, bh, 10);
            cairo_set_source_rgb(cr, cols[i][0], cols[i][1], cols[i][2]);
            cairo_fill_preserve(cr);
            cairo_set_source_rgb(cr, cols[i][0] + 0.18, cols[i][1] + 0.18, cols[i][2] + 0.18);
            cairo_set_line_width(cr, 1.5);
            cairo_stroke(cr);
            draw_txt(cr, bx + bw / 2.0, by + (land ? bh * 0.40 : 34), 20, names[i], 1, 1, 1, true, 1);
            draw_txt(cr, bx + bw / 2.0, by + (land ? bh * 0.56 : 56), 11, subs[i], 0.9, 0.94, 1.0, false, 1);
            snprintf(info, sizeof(info), "Best: %d", bests[i]);
            draw_txt(cr, bx + bw / 2.0, by + (land ? bh * 0.78 : 76), 12, info, 1.0, 0.92, 0.52, true, 1);
        }
        draw_txt(cr, W / 2.0, H - 14, 10, "Xperia Miro C + Cairo Arcade", 0.5, 0.56, 0.66, false, 1);
    } else if (mode == MODE_TETRIS) {
        int cell = land ? ((H - 42) / TH) : ((H - 96) / TH);
        if (cell < 9) cell = 9;
        int gw = TW * cell, gh = TH * cell;
        int gx = land ? 16 : (W - gw) / 2;
        int gy = 36;

        round_rect(cr, gx - 2, gy - 2, gw + 4, gh + 4, 4);
        cairo_set_source_rgb(cr, 0.25, 0.32, 0.42);
        cairo_fill(cr);
        for (int y = 0; y < TH; y++)
            for (int x = 0; x < TW; x++) {
                int v = g_tet.board[y][x];
                cairo_set_source_rgb(cr, TET_COL[v][0], TET_COL[v][1], TET_COL[v][2]);
                cairo_rectangle(cr, gx + x * cell + 1, gy + y * cell + 1, cell - 2, cell - 2);
                cairo_fill(cr);
            }
        if (!g_tet.over) {
            int c = g_tet.ptype + 1;
            cairo_set_source_rgb(cr, TET_COL[c][0], TET_COL[c][1], TET_COL[c][2]);
            for (int y = 0; y < 4; y++)
                for (int x = 0; x < 4; x++)
                    if (g_tet.piece[y][x]) {
                        cairo_rectangle(cr, gx + (g_tet.px + x) * cell + 1,
                                        gy + (g_tet.py + y) * cell + 1, cell - 2, cell - 2);
                        cairo_fill(cr);
                    }
        }
        snprintf(info, sizeof(info), "S:%d  L:%d", g_tet.score, g_tet.lines);
        if (land) {
            draw_txt(cr, gx + gw + 18, 56, 13, info, 0.95, 0.97, 1.0, true, 0);
            snprintf(info, sizeof(info), "Best: %d", g_best.tetris);
            draw_txt(cr, gx + gw + 18, 76, 11, info, 0.98, 0.85, 0.32, false, 0);
            int rx = gx + gw + 18, rw = W - rx - 14, bw = (rw - 8) / 2;
            btns[*nbtns] = (struct btn){ rx, 98, bw, 46, "<", 10 }; draw_btn(cr, &btns[(*nbtns)++], 0.16, 0.22, 0.30);
            btns[*nbtns] = (struct btn){ rx + bw + 8, 98, bw, 46, ">", 11 }; draw_btn(cr, &btns[(*nbtns)++], 0.16, 0.22, 0.30);
            btns[*nbtns] = (struct btn){ rx, 152, bw, 46, "Rot", 12 }; draw_btn(cr, &btns[(*nbtns)++], 0.22, 0.30, 0.44);
            btns[*nbtns] = (struct btn){ rx + bw + 8, 152, bw, 46, "Down", 13 }; draw_btn(cr, &btns[(*nbtns)++], 0.16, 0.22, 0.30);
            btns[*nbtns] = (struct btn){ rx, 206, rw, 40, "DROP", 14 }; draw_btn(cr, &btns[(*nbtns)++], 0.20, 0.48, 0.72);
        } else {
            draw_txt(cr, gx, 21, 10, "", 1, 1, 1, false, 0);
            draw_txt(cr, W / 2.0, gy + gh + 14, 11, info, 0.95, 0.97, 1.0, true, 1);
            int by = H - 44, bw = (W - 28) / 5;
            const char *lbl[5] = { "<", ">", "Rot", "v", "DROP" };
            for (int i = 0; i < 5; i++) {
                btns[*nbtns] = (struct btn){ 6 + i * (bw + 4), by, bw, 38, lbl[i], 10 + i };
                draw_btn(cr, &btns[(*nbtns)++], i == 4 ? 0.20 : 0.16, i == 4 ? 0.48 : 0.22, i == 4 ? 0.72 : 0.30);
            }
        }
        if (g_tet.over) {
            cairo_set_source_rgba(cr, 0, 0, 0, 0.65);
            cairo_rectangle(cr, gx, gy + gh / 2 - 26, gw, 52);
            cairo_fill(cr);
            draw_txt(cr, gx + gw / 2.0, gy + gh / 2 - 2, 16, "GAME OVER", 1, 0.35, 0.35, true, 1);
            draw_txt(cr, gx + gw / 2.0, gy + gh / 2 + 16, 11, "Tap Reset / DROP", 0.95, 0.95, 0.95, false, 1);
        }
    } else if (mode == MODE_SNAKE) {
        int max_sz = land ? (H - 46) : (W - 24);
        if (!land && max_sz > H - 150) max_sz = H - 150;
        int cell = max_sz / SN;
        int gs = cell * SN;
        int gx = land ? 14 : (W - gs) / 2;
        int gy = 40;

        round_rect(cr, gx - 2, gy - 2, gs + 4, gs + 4, 4);
        cairo_set_source_rgb(cr, 0.12, 0.16, 0.21);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, 0.25, 0.34, 0.44);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);

        cairo_set_source_rgb(cr, 0.96, 0.32, 0.28);
        cairo_arc(cr, gx + g_snk.food.x * cell + cell / 2.0,
                  gy + g_snk.food.y * cell + cell / 2.0, cell * 0.38, 0, 2 * M_PI);
        cairo_fill(cr);

        for (int i = g_snk.len - 1; i >= 0; i--) {
            if (i == 0) cairo_set_source_rgb(cr, 0.42, 0.98, 0.56);
            else cairo_set_source_rgb(cr, 0.20, 0.72, 0.36);
            cairo_rectangle(cr, gx + g_snk.body[i].x * cell + 1,
                            gy + g_snk.body[i].y * cell + 1, cell - 2, cell - 2);
            cairo_fill(cr);
        }

        snprintf(info, sizeof(info), "Score: %d  Best: %d", g_snk.score, g_best.snake);
        int cx, cy;
        if (land) {
            draw_txt(cr, gx + gs + 18, 56, 12, info, 0.95, 0.97, 1.0, true, 0);
            cx = gx + gs + (W - (gx + gs)) / 2;
            cy = 152;
        } else {
            draw_txt(cr, W / 2.0, gy + gs + 16, 12, info, 0.95, 0.97, 1.0, true, 1);
            cx = W / 2;
            cy = H - 56;
        }
        btns[*nbtns] = (struct btn){ cx - 26, cy - 42, 52, 34, "^", 20 }; draw_btn(cr, &btns[(*nbtns)++], 0.16, 0.22, 0.30);
        btns[*nbtns] = (struct btn){ cx - 26, cy + 8, 52, 34, "v", 21 }; draw_btn(cr, &btns[(*nbtns)++], 0.16, 0.22, 0.30);
        btns[*nbtns] = (struct btn){ cx - 84, cy - 17, 52, 34, "<", 22 }; draw_btn(cr, &btns[(*nbtns)++], 0.16, 0.22, 0.30);
        btns[*nbtns] = (struct btn){ cx + 32, cy - 17, 52, 34, ">", 23 }; draw_btn(cr, &btns[(*nbtns)++], 0.16, 0.22, 0.30);

        if (g_snk.over) {
            cairo_set_source_rgba(cr, 0, 0, 0, 0.65);
            cairo_rectangle(cr, gx, gy + gs / 2 - 24, gs, 48);
            cairo_fill(cr);
            draw_txt(cr, gx + gs / 2.0, gy + gs / 2 + 2, 16, "GAME OVER", 1, 0.35, 0.35, true, 1);
        }
    } else if (mode == MODE_2048) {
        int max_sz = land ? (H - 52) : (W - 24);
        int gap = 6, tile = (max_sz - gap * 5) / 4;
        int gs = tile * 4 + gap * 5;
        int gx = land ? 14 : (W - gs) / 2;
        int gy = land ? 40 : 62;

        snprintf(info, sizeof(info), "Score: %d  Best: %d", g_2k.score, g_best.g2048);
        if (land) {
            draw_txt(cr, gx + gs + 18, 66, 13, "SWIPE GRID", 0.72, 0.80, 0.90, true, 0);
            draw_txt(cr, gx + gs + 18, 92, 13, info, 0.98, 0.86, 0.34, true, 0);
            draw_txt(cr, gx + gs + 18, 120, 11, "or use buttons:", 0.58, 0.66, 0.76, false, 0);
            int cx = gx + gs + (W - (gx + gs)) / 2, cy = 186;
            btns[*nbtns] = (struct btn){ cx - 26, cy - 42, 52, 34, "^", 32 }; draw_btn(cr, &btns[(*nbtns)++], 0.24, 0.28, 0.36);
            btns[*nbtns] = (struct btn){ cx - 26, cy + 8, 52, 34, "v", 33 }; draw_btn(cr, &btns[(*nbtns)++], 0.24, 0.28, 0.36);
            btns[*nbtns] = (struct btn){ cx - 84, cy - 17, 52, 34, "<", 30 }; draw_btn(cr, &btns[(*nbtns)++], 0.24, 0.28, 0.36);
            btns[*nbtns] = (struct btn){ cx + 32, cy - 17, 52, 34, ">", 31 }; draw_btn(cr, &btns[(*nbtns)++], 0.24, 0.28, 0.36);
        } else {
            draw_txt(cr, W / 2.0, 50, 13, info, 0.98, 0.86, 0.34, true, 1);
            draw_txt(cr, W / 2.0, gy + gs + 22, 11, "Swipe on the grid to slide tiles", 0.58, 0.66, 0.76, false, 1);
        }

        round_rect(cr, gx, gy, gs, gs, 8);
        cairo_set_source_rgb(cr, 0.10, 0.12, 0.17);
        cairo_fill(cr);

        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                int v = g_2k.grid[r][c];
                double cr0, cg0, cb0;
                g2k_tile_color(v, &cr0, &cg0, &cb0);
                int tx = gx + gap + c * (tile + gap);
                int ty = gy + gap + r * (tile + gap);
                round_rect(cr, tx, ty, tile, tile, 6);
                cairo_set_source_rgb(cr, cr0, cg0, cb0);
                cairo_fill(cr);
                if (v) {
                    char ts[16];
                    snprintf(ts, sizeof(ts), "%d", v);
                    double fsz = v >= 1024 ? 16 : (v >= 128 ? 19 : 22);
                    draw_txt(cr, tx + tile / 2.0, ty + tile / 2.0 + fsz * 0.33, fsz, ts, 1, 1, 1, true, 1);
                }
            }
        }
        if (g_2k.over) {
            cairo_set_source_rgba(cr, 0, 0, 0, 0.65);
            cairo_rectangle(cr, gx, gy + gs / 2 - 24, gs, 48);
            cairo_fill(cr);
            draw_txt(cr, gx + gs / 2.0, gy + gs / 2 + 2, 16, "NO MOVES LEFT", 1, 0.42, 0.42, true, 1);
        }
    }
}

int main(void) {
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    load_scores();

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "[miro-arcade] cannot open X display\n"); return 1; }
    int scr = DefaultScreen(dpy);
    int sw = DisplayWidth(dpy, scr), sh = DisplayHeight(dpy, scr);
    int W = (sw > 320) ? (sw - 8) : 314;
    int H = (sh > 360) ? (sh - 70) : (sh - 56);
    if (W > 472) W = 472;
    if (H > 400) H = 400;

    Visual *vis = DefaultVisual(dpy, scr);
    int depth = DefaultDepth(dpy, scr);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0, (unsigned)W, (unsigned)H,
                                     0, BlackPixel(dpy, scr), BlackPixel(dpy, scr));
    XStoreName(dpy, win, "Retro Arcade");
    XSelectInput(dpy, win, ExposureMask | ButtonPressMask | ButtonReleaseMask | KeyPressMask);
    Atom wm_del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_del, 1);
    XMapWindow(dpy, win);

    GC gc = XCreateGC(dpy, win, 0, NULL);
    struct miro_ximage buf = {0};
    if (!miro_ximage_init(&buf, dpy, vis, depth, (unsigned)W, (unsigned)H)) return 1;
    cairo_t *cr = cairo_create(buf.surface);

    enum screen_mode mode = MODE_MENU;
    struct btn btns[16];
    int nbtns = 0;
    int down_x = 0, down_y = 0;
    bool down = false;
    struct pollfd pfd = { .fd = ConnectionNumber(dpy), .events = POLLIN };

    while (!g_quit) {
        int64_t t = now_ms();
        if (mode == MODE_TETRIS) tet_tick(t);
        else if (mode == MODE_SNAKE) snk_tick(t);

        render_all(cr, W, H, mode, btns, &nbtns);
        miro_ximage_present(&buf, dpy, win, gc);
        XFlush(dpy);

        poll(&pfd, 1, mode == MODE_MENU ? 250 : 60);

        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == wm_del) {
                g_quit = 1;
            } else if (ev.type == ButtonPress && ev.xbutton.button == 1) {
                int x = ev.xbutton.x, y = ev.xbutton.y;
                down = true; down_x = x; down_y = y;
                bool matched = false;
                for (int i = 0; i < nbtns; i++) {
                    if (!hit(&btns[i], x, y)) continue;
                    matched = true; down = false;
                    int id = btns[i].id;
                    if (id == 100) g_quit = 1;
                    else if (id == 99) mode = MODE_MENU;
                    else if (id == 98) {
                        if (mode == MODE_TETRIS) tet_reset();
                        else if (mode == MODE_SNAKE) snk_reset();
                        else if (mode == MODE_2048) g2k_reset();
                    } else if (id == 1) { tet_reset(); mode = MODE_TETRIS; }
                    else if (id == 2) { snk_reset(); mode = MODE_SNAKE; }
                    else if (id == 3) { g2k_reset(); mode = MODE_2048; }
                    else if (id == 10) tet_move(-1, 0);
                    else if (id == 11) tet_move(1, 0);
                    else if (id == 12) tet_rotate();
                    else if (id == 13) tet_move(0, 1);
                    else if (id == 14) tet_drop();
                    else if (id == 20) snk_dir(0, -1);
                    else if (id == 21) snk_dir(0, 1);
                    else if (id == 22) snk_dir(-1, 0);
                    else if (id == 23) snk_dir(1, 0);
                    else if (id == 30) g2k_slide(0);
                    else if (id == 31) g2k_slide(1);
                    else if (id == 32) g2k_slide(2);
                    else if (id == 33) g2k_slide(3);
                    break;
                }
                (void)matched;
            } else if (ev.type == ButtonRelease && ev.xbutton.button == 1 && down) {
                down = false;
                int dx = ev.xbutton.x - down_x;
                int dy = ev.xbutton.y - down_y;
                if (abs(dx) > 22 || abs(dy) > 22) {
                    if (abs(dx) > abs(dy)) {
                        if (mode == MODE_SNAKE) snk_dir(dx > 0 ? 1 : -1, 0);
                        else if (mode == MODE_2048) g2k_slide(dx > 0 ? 1 : 0);
                        else if (mode == MODE_TETRIS) tet_move(dx > 0 ? 1 : -1, 0);
                    } else {
                        if (mode == MODE_SNAKE) snk_dir(0, dy > 0 ? 1 : -1);
                        else if (mode == MODE_2048) g2k_slide(dy > 0 ? 3 : 2);
                        else if (mode == MODE_TETRIS) { if (dy > 0) tet_drop(); else tet_rotate(); }
                    }
                }
            } else if (ev.type == KeyPress) {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                if (ks == XK_Escape || ks == XK_q) {
                    if (mode == MODE_MENU) g_quit = 1;
                    else mode = MODE_MENU;
                } else if (mode == MODE_TETRIS) {
                    if (ks == XK_Left) tet_move(-1, 0);
                    else if (ks == XK_Right) tet_move(1, 0);
                    else if (ks == XK_Up) tet_rotate();
                    else if (ks == XK_Down) tet_move(0, 1);
                    else if (ks == XK_space) tet_drop();
                } else if (mode == MODE_SNAKE) {
                    if (ks == XK_Left) snk_dir(-1, 0);
                    else if (ks == XK_Right) snk_dir(1, 0);
                    else if (ks == XK_Up) snk_dir(0, -1);
                    else if (ks == XK_Down) snk_dir(0, 1);
                } else if (mode == MODE_2048) {
                    if (ks == XK_Left) g2k_slide(0);
                    else if (ks == XK_Right) g2k_slide(1);
                    else if (ks == XK_Up) g2k_slide(2);
                    else if (ks == XK_Down) g2k_slide(3);
                }
            }
        }
    }

    cairo_destroy(cr);
    miro_ximage_destroy(&buf);
    XFreeGC(dpy, gc);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

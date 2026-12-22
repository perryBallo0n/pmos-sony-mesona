#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include "miro-ximage.h"

#include <errno.h>
#include <fcntl.h>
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

#define PID_PATH "/tmp/miro-kbd.pid"

enum { HEIGHT = 172, PANEL_HEIGHT = 36, ROWS = 5, COLS = 10, PRESS_MS = 120 };
enum Action { TYPE_KEY, TOGGLE_SHIFT, TOGGLE_CTRL, SYMBOLS, LETTERS, HIDE };
enum Style { NORMAL, SHIFTED, SPECIAL };

struct Key {
    const char *label;
    KeySym sym;
    double weight;
    enum Action action;
    enum Style style;
};

#define KEY(label, sym, weight, style) { label, XK_##sym, weight, TYPE_KEY, style }
#define ASCII(sym) KEY(#sym, sym, 1.0, NORMAL)
#define PUNCT(label, sym) KEY(label, sym, 1.0, NORMAL)
#define SHIFTED_KEY(label, sym) KEY(label, sym, 1.0, SHIFTED)
#define COMMAND(label, action, weight) { label, NoSymbol, weight, action, SPECIAL }

static const struct Key letters[ROWS][COLS] = {
    { ASCII(q), ASCII(w), ASCII(e), ASCII(r), ASCII(t), ASCII(y), ASCII(u), ASCII(i), ASCII(o), ASCII(p) },
    { ASCII(a), ASCII(s), ASCII(d), ASCII(f), ASCII(g), ASCII(h), ASCII(j), ASCII(k), ASCII(l) },
    { COMMAND("Shf", TOGGLE_SHIFT, 1.5), ASCII(z), ASCII(x), ASCII(c), ASCII(v), ASCII(b), ASCII(n), ASCII(m),
      KEY("Del", BackSpace, 1.5, SPECIAL) },
    { COMMAND("123", SYMBOLS, 1.5), COMMAND("Ctrl", TOGGLE_CTRL, 1.4), KEY("Space", space, 3.4, NORMAL),
      KEY("Tab", Tab, 1.3, SPECIAL), KEY("Enter", Return, 2.0, SPECIAL) },
    { KEY("Esc", Escape, 1.3, SPECIAL), PUNCT("/", slash), PUNCT("-", minus), PUNCT(".", period),
      KEY("Up", Up, 1.1, SPECIAL), KEY("Dn", Down, 1.1, SPECIAL), KEY("Lt", Left, 1.1, SPECIAL),
      KEY("Rt", Right, 1.1, SPECIAL), COMMAND("v", HIDE, 1.3) },
};

static const struct Key symbols[ROWS][COLS] = {
    { ASCII(1), ASCII(2), ASCII(3), ASCII(4), ASCII(5), ASCII(6), ASCII(7), ASCII(8), ASCII(9), ASCII(0) },
    { SHIFTED_KEY("!", exclam), SHIFTED_KEY("@", at), SHIFTED_KEY("#", numbersign), SHIFTED_KEY("$", dollar),
      SHIFTED_KEY("%", percent), SHIFTED_KEY("^", asciicircum), SHIFTED_KEY("&", ampersand),
      SHIFTED_KEY("*", asterisk), SHIFTED_KEY("(", parenleft), SHIFTED_KEY(")", parenright) },
    { SHIFTED_KEY("_", underscore), SHIFTED_KEY("+", plus), PUNCT("=", equal), PUNCT("[", bracketleft),
      PUNCT("]", bracketright), SHIFTED_KEY("{", braceleft), SHIFTED_KEY("}", braceright), SHIFTED_KEY("|", bar),
      PUNCT("\\", backslash), KEY("Del", BackSpace, 1.3, SPECIAL) },
    { COMMAND("abc", LETTERS, 1.5), COMMAND("Ctrl", TOGGLE_CTRL, 1.4), KEY("Space", space, 3.4, NORMAL),
      KEY("?", question, 1.3, SHIFTED), KEY("Enter", Return, 2.0, SPECIAL) },
    { SHIFTED_KEY(":", colon), PUNCT(";", semicolon), PUNCT("'", apostrophe), SHIFTED_KEY("\"", quotedbl),
      SHIFTED_KEY("~", asciitilde), SHIFTED_KEY("<", less), SHIFTED_KEY(">", greater), PUNCT(",", comma),
      COMMAND("v", HIDE, 1.3) },
};

struct KeyRect {
    const struct Key *key;
    double x, y, w, h;
};

struct Keyboard {
    Display *display;
    Window window;
    GC gc;
    struct miro_ximage buffer;
    cairo_t *cr;
    int width, y;
    bool visible, symbols, shift, ctrl;
    struct KeyRect rects[ROWS][COLS];
    const struct KeyRect *pressed;
    uint64_t release_at;
};

static int pid_fd = -1;
static volatile sig_atomic_t toggle_requested, terminate_requested;

static void on_signal(int signo)
{
    if (signo == SIGUSR1)
        toggle_requested = 1;
    else
        terminate_requested = 1;
}

static int setup_signals(sigset_t *wait_mask)
{
    sigset_t signals;
    struct sigaction action = { .sa_handler = on_signal };

    // Only unblock these signals in ppoll, atomically with sleeping.
    sigemptyset(&signals);
    sigaddset(&signals, SIGUSR1);
    sigaddset(&signals, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &signals, wait_mask) < 0)
        return -1;
    sigdelset(wait_mask, SIGUSR1);
    sigdelset(wait_mask, SIGTERM);
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGUSR1, &action, NULL) < 0 || sigaction(SIGTERM, &action, NULL) < 0)
        return -1;
    return 0;
}

static void release_pid_file(void)
{
    if (pid_fd >= 0) {
        unlink(PID_PATH);
        close(pid_fd);
    }
}

static int claim_pid_file(void)
{
    struct flock lock = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
    struct stat st;
    int fd = open(PID_PATH, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) < 0 || fcntl(fd, F_SETLK, &lock) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    pid_fd = fd;
    if (ftruncate(fd, 0) < 0 || dprintf(fd, "%ld\n", (long)getpid()) < 0)
        return -1;
    return 0;
}

static uint64_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static void layout_keys(struct Keyboard *kbd)
{
    const struct Key (*keys)[COLS] = kbd->symbols ? symbols : letters;
    const double row_height = (HEIGHT - 6.0) / ROWS;

    for (size_t row = 0; row < ROWS; row++) {
        double weight = 0;
        for (size_t col = 0; col < COLS && keys[row][col].label; col++)
            weight += keys[row][col].weight;

        double avail = !kbd->symbols && row == 1 ? kbd->width * 0.92 : kbd->width - 4.0;
        double x = (kbd->width - avail) / 2.0;
        for (size_t col = 0; col < COLS; col++) {
            const struct Key *key = &keys[row][col];
            struct KeyRect *rect = &kbd->rects[row][col];
            if (!key->label) {
                rect->key = NULL;
                continue;
            }
            double width = avail * (key->weight / weight);
            *rect = (struct KeyRect){ key, x + 1.0, 5.0 + row * row_height, width - 2.0, row_height - 2.0 };
            x += width;
        }
    }
}

static void paint(const struct Keyboard *kbd)
{
    cairo_t *cr = kbd->cr;
    cairo_set_source_rgb(cr, 0.094, 0.110, 0.133);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 0.30, 0.36, 0.45);
    cairo_rectangle(cr, 0, 0, kbd->width, 1.5);
    cairo_fill(cr);

    for (size_t row = 0; row < ROWS; row++) {
        for (size_t col = 0; col < COLS && kbd->rects[row][col].key; col++) {
            const struct KeyRect *rect = &kbd->rects[row][col];
            const struct Key *key = rect->key;
            bool active = kbd->pressed == rect || (key->action == TOGGLE_SHIFT && kbd->shift) ||
                          (key->action == TOGGLE_CTRL && kbd->ctrl);

            if (active)
                cairo_set_source_rgb(cr, 0.176, 0.424, 0.875);
            else if (key->style == SPECIAL)
                cairo_set_source_rgb(cr, 0.141, 0.165, 0.204);
            else
                cairo_set_source_rgb(cr, 0.173, 0.196, 0.235);
            cairo_rectangle(cr, rect->x, rect->y, rect->w, rect->h);
            cairo_fill(cr);

            if (active)
                cairo_set_source_rgb(cr, 0.45, 0.68, 1.0);
            else
                cairo_set_source_rgb(cr, 0.290, 0.325, 0.384);
            cairo_rectangle(cr, rect->x + 0.5, rect->y + 0.5, rect->w - 1.0, rect->h - 1.0);
            cairo_stroke(cr);

            const char *label = key->label;
            char upper[2];
            bool single = !label[1];
            if (!kbd->symbols && kbd->shift && single && label[0] >= 'a' && label[0] <= 'z') {
                upper[0] = label[0] - 'a' + 'A';
                upper[1] = '\0';
                label = upper;
            }
            cairo_text_extents_t ext;
            cairo_set_font_size(cr, single ? 13.0 : 10.5);
            cairo_text_extents(cr, label, &ext);
            cairo_set_source_rgb(cr, 0.96, 0.97, 0.99);
            cairo_move_to(cr, rect->x + (rect->w - ext.width) / 2.0 - ext.x_bearing,
                          rect->y + (rect->h - ext.height) / 2.0 - ext.y_bearing);
            cairo_show_text(cr, label);
        }
    }
}

static void present(struct Keyboard *kbd)
{
    miro_ximage_present(&kbd->buffer, kbd->display, kbd->window, kbd->gc);
}

static void set_visible(struct Keyboard *kbd, bool visible)
{
    kbd->visible = visible;
    kbd->pressed = NULL;
    if (visible) {
        XMoveWindow(kbd->display, kbd->window, 0, kbd->y);
        XMapRaised(kbd->display, kbd->window);
    } else {
        XUnmapWindow(kbd->display, kbd->window);
        XFlush(kbd->display);
    }
}

static void send_key(struct Keyboard *kbd, const struct Key *key)
{
    Display *dpy = kbd->display;
    KeyCode code = XKeysymToKeycode(dpy, key->sym);
    if (!code)
        return;

    KeyCode ctrl = kbd->ctrl ? XKeysymToKeycode(dpy, XK_Control_L) : 0;
    KeyCode shift = kbd->shift || key->style == SHIFTED ? XKeysymToKeycode(dpy, XK_Shift_L) : 0;
    if (ctrl)
        XTestFakeKeyEvent(dpy, ctrl, True, CurrentTime);
    if (shift)
        XTestFakeKeyEvent(dpy, shift, True, CurrentTime);
    XTestFakeKeyEvent(dpy, code, True, CurrentTime);
    XTestFakeKeyEvent(dpy, code, False, CurrentTime);
    if (shift)
        XTestFakeKeyEvent(dpy, shift, False, CurrentTime);
    if (ctrl)
        XTestFakeKeyEvent(dpy, ctrl, False, CurrentTime);
    XFlush(dpy);
    kbd->shift = kbd->ctrl = false;
}

static bool press_key(struct Keyboard *kbd, int x, int y)
{
    for (size_t row = 0; row < ROWS; row++) {
        for (size_t col = 0; col < COLS && kbd->rects[row][col].key; col++) {
            const struct KeyRect *rect = &kbd->rects[row][col];
            if (x < rect->x || x > rect->x + rect->w || y < rect->y || y > rect->y + rect->h)
                continue;

            kbd->pressed = rect;
            kbd->release_at = now_ms() + PRESS_MS;
            const struct Key *key = rect->key;
            switch (key->action) {
            case TOGGLE_SHIFT:
                kbd->shift = !kbd->shift;
                break;
            case TOGGLE_CTRL:
                kbd->ctrl = !kbd->ctrl;
                break;
            case SYMBOLS:
            case LETTERS:
                kbd->symbols = key->action == SYMBOLS;
                kbd->shift = false;
                layout_keys(kbd);
                break;
            case HIDE:
                set_visible(kbd, false);
                break;
            case TYPE_KEY:
                send_key(kbd, key);
                break;
            }
            return true;
        }
    }
    return false;
}

static int event_loop(struct Keyboard *kbd, const sigset_t *wait_mask)
{
    struct pollfd xfd = { .fd = ConnectionNumber(kbd->display), .events = POLLIN };
    if (kbd->visible) {
        paint(kbd);
        present(kbd);
    } else {
        XFlush(kbd->display);
    }

    for (;;) {
        int pending = XEventsQueued(kbd->display, QueuedAlready);
        struct timespec delay = { 0 };
        const struct timespec *timeout = NULL;
        if (pending) {
            timeout = &delay;
        } else if (kbd->pressed) {
            uint64_t now = now_ms();
            if (kbd->release_at > now)
                delay.tv_nsec = (long)(kbd->release_at - now) * 1000000L;
            timeout = &delay;
        }

        xfd.revents = 0;
        if (ppoll(&xfd, 1, timeout, wait_mask) < 0 && errno != EINTR) {
            perror("ppoll");
            return EXIT_FAILURE;
        }
        if (terminate_requested)
            return EXIT_SUCCESS;
        if (xfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "Lost connection to DISPLAY\n");
            return EXIT_FAILURE;
        }

        bool repaint = false, expose = false;
        if (toggle_requested) {
            toggle_requested = 0;
            set_visible(kbd, !kbd->visible);
            repaint = kbd->visible;
        }
        if (xfd.revents & POLLIN)
            pending = XPending(kbd->display);
        for (int i = 0; i < pending; i++) {
            XEvent event;
            XNextEvent(kbd->display, &event);
            if (event.type == MappingNotify)
                XRefreshKeyboardMapping(&event.xmapping);
            if (!kbd->visible)
                continue;
            switch (event.type) {
            case Expose:
                expose = true;
                break;
            case ButtonPress:
                if (press_key(kbd, event.xbutton.x, event.xbutton.y))
                    repaint = true;
                break;
            case ButtonRelease:
                if (kbd->pressed) {
                    kbd->pressed = NULL;
                    repaint = true;
                }
                break;
            }
        }
        if (kbd->pressed && now_ms() >= kbd->release_at) {
            kbd->pressed = NULL;
            repaint = true;
        }
        if (kbd->visible && (repaint || expose)) {
            if (repaint)
                paint(kbd);
            present(kbd);
        }
    }
}

static bool setup_graphics(struct Keyboard *kbd)
{
    Display *dpy = kbd->display;
    int screen = DefaultScreen(dpy);
    int depth = DefaultDepth(dpy, screen);
    Visual *visual = DefaultVisual(dpy, screen);
    kbd->width = DisplayWidth(dpy, screen);
    int y = DisplayHeight(dpy, screen) - PANEL_HEIGHT - HEIGHT;
    kbd->y = y > 0 ? y : 0;

    XSetWindowAttributes attrs = {
        .background_pixel = 0x181c22,
        .override_redirect = True,
        .event_mask = ButtonPressMask | ButtonReleaseMask | ExposureMask,
    };
    kbd->window = XCreateWindow(dpy, RootWindow(dpy, screen), 0, kbd->y, kbd->width, HEIGHT, 0,
                               depth, InputOutput, visual, CWBackPixel | CWOverrideRedirect | CWEventMask, &attrs);
    if (!kbd->window)
        return false;
    kbd->gc = XCreateGC(dpy, kbd->window, 0, NULL);
    if (!kbd->gc)
        return false;

    if (!miro_ximage_init(&kbd->buffer, dpy, visual, depth, (unsigned)kbd->width, HEIGHT))
        return false;
    kbd->cr = cairo_create(kbd->buffer.surface);
    if (cairo_status(kbd->cr) != CAIRO_STATUS_SUCCESS)
        return false;
    cairo_select_font_face(kbd->cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_line_width(kbd->cr, 1.0);

    return true;
}

int main(int argc, char **argv)
{
    bool show = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--show") == 0)
            show = true;
    }

    sigset_t wait_mask;
    if (setup_signals(&wait_mask) < 0) {
        perror("signal setup");
        return EXIT_FAILURE;
    }
    if (atexit(release_pid_file) != 0) {
        fprintf(stderr, "Cannot register PID file cleanup\n");
        return EXIT_FAILURE;
    }

    struct Keyboard kbd = { 0 };
    const char *display = getenv("DISPLAY");
    kbd.display = XOpenDisplay(display ? display : ":0");
    if (!kbd.display) {
        fprintf(stderr, "Cannot open DISPLAY\n");
        return EXIT_FAILURE;
    }

    int base, error, major, minor;
    int result = EXIT_FAILURE;
    if (!XTestQueryExtension(kbd.display, &base, &error, &major, &minor)) {
        fprintf(stderr, "DISPLAY does not support XTEST\n");
    } else if (!setup_graphics(&kbd)) {
        fprintf(stderr, "Cannot initialize keyboard graphics\n");
    } else if (claim_pid_file() < 0) {
        perror(PID_PATH);
    } else {
        layout_keys(&kbd);
        if (show)
            set_visible(&kbd, true);
        result = event_loop(&kbd, &wait_mask);
    }

    if (kbd.cr)
        cairo_destroy(kbd.cr);
    miro_ximage_destroy(&kbd.buffer);
    if (kbd.gc)
        XFreeGC(kbd.display, kbd.gc);
    if (kbd.window)
        XDestroyWindow(kbd.display, kbd.window);
    XCloseDisplay(kbd.display);
    return result;
}

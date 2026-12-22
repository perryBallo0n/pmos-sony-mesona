#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include "miro-ximage.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PID_FILE "/tmp/miro-lock.pid"
#define STATE_FILE "/tmp/miro-lock.state"
#define SLEEP_ACK "/tmp/miro-lock.sleeping"
#define POWERD_PID_FILE "/tmp/miro-powerd.pid"
#define CHECKPW "/usr/local/bin/miro-checkpw"
#define USERNAME "user"
#define INPUT_MASK (ButtonPressMask | ButtonReleaseMask | KeyPressMask | KeyReleaseMask)

#define RGB(r, g, b) ((struct color){ (r), (g), (b) })

enum { WIDTH = 320, HEIGHT = 480, MAX_PIN = 32 };
enum lock_state { UNLOCKED, LOCKED, SLEEPING };
enum action { DIGIT, DEL, OK, CLEAR, SLEEP };
enum alignment { LEFT, CENTER, RIGHT };

struct button {
    enum action action;
    const char *label;
    int x, y, w, h;
};

static const struct button buttons[] = {
    { DIGIT, "1",   24, 184, 86, 52 }, { DIGIT, "2", 117, 184, 86, 52 }, { DIGIT, "3", 210, 184, 86, 52 },
    { DIGIT, "4",   24, 244, 86, 52 }, { DIGIT, "5", 117, 244, 86, 52 }, { DIGIT, "6", 210, 244, 86, 52 },
    { DIGIT, "7",   24, 304, 86, 52 }, { DIGIT, "8", 117, 304, 86, 52 }, { DIGIT, "9", 210, 304, 86, 52 },
    { DEL,   "DEL", 24, 364, 86, 52 }, { DIGIT, "0", 117, 364, 86, 52 }, { OK,    "OK", 210, 364, 86, 52 },
    { CLEAR, "Clear", 24, 434, 132, 36 }, { SLEEP, "Sleep", 164, 434, 132, 36 },
};

struct color { double r, g, b; };

struct locker {
    Display *dpy;
    Window win;
    GC gc;
    struct miro_ximage buffer;
    cairo_t *cr;
    enum lock_state state;
    bool pointer_grabbed, keyboard_grabbed;
    const struct button *pressed;
    int64_t error_until, pressed_until, refresh_at, raise_at, raise_until, grab_at;
    char pin[MAX_PIN + 1];
    size_t pin_len;
    pid_t auth_pid;
    int64_t auth_until;
    char pid_text[32];
};

static int signal_pipe[2] = { -1, -1 };
static volatile sig_atomic_t signal_overflow, quit_requested;

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void wipe(void *data, size_t size)
{
    volatile unsigned char *p = data;
    while (size--)
        *p++ = 0;
}

static void clear_pin(struct locker *lock)
{
    wipe(lock->pin, sizeof(lock->pin));
    lock->pin_len = 0;
}

static bool write_all(int fd, const char *text, size_t length)
{
    while (length) {
        ssize_t n = write(fd, text, length);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        text += n;
        length -= (size_t)n;
    }
    return true;
}

static bool publish(const char *path, const char *value)
{
    /* Readers must see either the old or the complete new value, never an empty file. */
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path);
    int fd = mkstemp(tmp);
    if (fd >= 0) {
        bool ok = write_all(fd, value, strlen(value)) && fchmod(fd, 0644) == 0;
        int closed = close(fd);
        if (ok && closed == 0 && rename(tmp, path) == 0)
            return true;
        unlink(tmp);
    }
    fprintf(stderr, "[miro-lock] cannot publish %s\n", path);
    return false;
}

static void read_label(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    ssize_t n = 0;
    if (fd >= 0) {
        do {
            n = read(fd, out, size - 1);
        } while (n < 0 && errno == EINTR);
        close(fd);
    }
    if (n < 0)
        n = 0;
    while (n > 0 && isspace((unsigned char)out[n - 1]))
        --n;
    out[n] = '\0';
}

static pid_t read_pid(const char *path)
{
    char text[32], *end;
    read_label(path, text, sizeof(text));
    errno = 0;
    long pid = strtol(text, &end, 10);
    return !errno && !*end && pid > 1 && pid <= INT_MAX ? (pid_t)pid : -1;
}

static void source(cairo_t *cr, struct color color)
{
    cairo_set_source_rgb(cr, color.r, color.g, color.b);
}

static void fill_rect(cairo_t *cr, double x, double y, double w, double h,
                      struct color color)
{
    source(cr, color);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

static void round_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    const double pi = 3.14159265358979323846;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -pi / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, pi / 2);
    cairo_arc(cr, x + r, y + h - r, r, pi / 2, pi);
    cairo_arc(cr, x + r, y + r, r, pi, 3 * pi / 2);
    cairo_close_path(cr);
}

static void draw_text(cairo_t *cr, const char *text, double x, double y, double size,
                      struct color color, bool bold, enum alignment align)
{
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    if (align != LEFT) {
        cairo_text_extents_t ext;
        cairo_text_extents(cr, text, &ext);
        if (align == CENTER) {
            x -= ext.width / 2 + ext.x_bearing;
            y -= ext.height / 2 + ext.y_bearing;
        } else {
            x -= ext.x_advance;
        }
    }
    source(cr, color);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, text);
}

static void draw_status(cairo_t *cr)
{
    char carrier[8], cap[16], status[32], battery[18];
    read_label("/sys/class/net/wlan0/carrier", carrier, sizeof(carrier));
    read_label("/sys/class/power_supply/battery/capacity", cap, sizeof(cap));
    fill_rect(cr, 0, 0, WIDTH, 26, RGB(0.04, 0.06, 0.09));
    bool online = strcmp(carrier, "1") == 0;
    draw_text(cr, online ? "Wi-Fi" : "Offline", 10, 17, 11,
              online ? RGB(0.35, 0.85, 0.55) : RGB(0.55, 0.58, 0.65), true, LEFT);
    if (*cap) {
        read_label("/sys/class/power_supply/battery/status", status, sizeof(status));
        snprintf(battery, sizeof(battery), "%s%%%s", cap,
                 strcmp(status, "Charging") == 0 ? "+" : "");
        draw_text(cr, battery, WIDTH - 10, 17, 11, RGB(0.85, 0.88, 0.92), false, RIGHT);
    }

    char clock_text[16], date[32];
    time_t now = time(NULL);
    struct tm tm;
    if (localtime_r(&now, &tm)) {
        if (strftime(clock_text, sizeof(clock_text), "%H:%M", &tm))
            draw_text(cr, clock_text, WIDTH / 2, 62, 42, RGB(0.95, 0.97, 1.0), true, CENTER);
        if (strftime(date, sizeof(date), "%a, %d %b", &tm))
            draw_text(cr, date, WIDTH / 2, 96, 13, RGB(0.64, 0.70, 0.78), false, CENTER);
    }
    draw_text(cr, USERNAME " @ xperia-miro", WIDTH / 2, 118, 12, RGB(0.38, 0.68, 0.96), true, CENTER);
}

static void draw_pin(struct locker *lock, int64_t now)
{
    cairo_t *cr = lock->cr;
    bool error = now < lock->error_until;
    round_rect(cr, 24, 134, 272, 38, 8);
    source(cr, RGB(0.11, 0.14, 0.20));
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.5);
    source(cr, error ? RGB(0.92, 0.30, 0.30) : RGB(0.24, 0.31, 0.42));
    cairo_stroke(cr);

    if (error) {
        draw_text(cr, "Wrong password", WIDTH / 2, 153, 13, RGB(0.96, 0.42, 0.42), true, CENTER);
    } else if (lock->auth_until) {
        draw_text(cr, "Checking PIN...", WIDTH / 2, 153, 13, RGB(0.48, 0.54, 0.63), false, CENTER);
    } else if (!lock->pin_len) {
        draw_text(cr, "Enter PIN", WIDTH / 2, 153, 13, RGB(0.48, 0.54, 0.63), false, CENTER);
    } else {
        size_t count = lock->pin_len < 14 ? lock->pin_len : 14;
        double x = WIDTH / 2.0 - (count - 1) * 8;
        source(cr, RGB(0.90, 0.95, 1.0));
        for (size_t i = 0; i < count; ++i) {
            cairo_new_sub_path(cr);
            cairo_arc(cr, x + i * 16, 153, 4.8, 0, 6.283185307179586);
        }
        cairo_fill(cr);
    }
}

static void draw_keypad(cairo_t *cr, const struct button *highlight)
{
    for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
        const struct button *btn = &buttons[i];
        bool hl = btn == highlight;
        struct color bg, fg;
        double size;
        switch (btn->action) {
        case OK:
            bg = hl ? RGB(0.28, 0.72, 0.46) : RGB(0.16, 0.56, 0.34);
            fg = RGB(0.96, 0.99, 0.97);
            size = 16;
            break;
        case DEL:
            bg = hl ? RGB(0.34, 0.22, 0.24) : RGB(0.22, 0.16, 0.19);
            fg = RGB(0.95, 0.78, 0.78);
            size = 14;
            break;
        case CLEAR:
        case SLEEP:
            bg = hl ? RGB(0.25, 0.31, 0.41) : RGB(0.13, 0.17, 0.24);
            fg = btn->action == CLEAR ? RGB(0.82, 0.87, 0.94) : RGB(0.95, 0.82, 0.50);
            size = 13;
            break;
        default:
            bg = hl ? RGB(0.28, 0.36, 0.49) : RGB(0.14, 0.18, 0.26);
            fg = RGB(0.94, 0.96, 1.0);
            size = 20;
            break;
        }
        round_rect(cr, btn->x, btn->y, btn->w, btn->h, 9);
        source(cr, bg);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 1);
        source(cr, RGB(0.25, 0.32, 0.44));
        cairo_stroke(cr);
        draw_text(cr, btn->label, btn->x + btn->w / 2.0, btn->y + btn->h / 2.0,
                  size, fg, true, CENTER);
    }
}

static void blit(struct locker *lock)
{
    miro_ximage_present(&lock->buffer, lock->dpy, lock->win, lock->gc);
}

static void render(struct locker *lock)
{
    cairo_t *cr = lock->cr;
    if (lock->state == SLEEPING) {
        fill_rect(cr, 0, 0, WIDTH, HEIGHT, RGB(0, 0, 0));
    } else {
        int64_t now = now_ms();
        fill_rect(cr, 0, 0, WIDTH, HEIGHT, RGB(0.07, 0.09, 0.13));
        draw_status(cr);
        draw_pin(lock, now);
        draw_keypad(cr, now < lock->pressed_until ? lock->pressed : NULL);
        lock->refresh_at = now + 15000;
    }
    blit(lock);
}

static void discard_input(struct locker *lock)
{
    XEvent event;
    XSync(lock->dpy, False);
    while (XCheckWindowEvent(lock->dpy, lock->win, INPUT_MASK, &event)) {
        /* Don't carry input across sleeps, lock epochs or authentication attempts. */
    }
}

static bool grab_inputs(struct locker *lock)
{
    if (!lock->pointer_grabbed)
        lock->pointer_grabbed = XGrabPointer(lock->dpy, lock->win, False,
            ButtonPressMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync,
            lock->win, None, CurrentTime) == GrabSuccess;
    if (!lock->keyboard_grabbed)
        lock->keyboard_grabbed = XGrabKeyboard(lock->dpy, lock->win, False,
            GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
    bool grabbed = lock->pointer_grabbed && lock->keyboard_grabbed;
    lock->grab_at = grabbed ? 0 : now_ms() + 50;
    return grabbed;
}

static void acknowledge_sleep(struct locker *lock)
{
    /* The power daemon blanks only after the server has processed the black cover. */
    XSync(lock->dpy, False);
    publish(SLEEP_ACK, lock->pid_text);
}

static void cancel_auth(struct locker *lock)
{
    if (lock->auth_until) {
        lock->auth_until = 0;
        kill(lock->auth_pid, SIGKILL);
    }
}

static void cover(struct locker *lock, enum lock_state state)
{
    unlink(SLEEP_ACK);
    cancel_auth(lock);
    clear_pin(lock);
    lock->state = state;
    lock->error_until = 0;
    lock->pressed = NULL;
    lock->pressed_until = 0;
    lock->raise_at = now_ms() + 1000;
    lock->raise_until = lock->raise_at + 14000;
    XMapRaised(lock->dpy, lock->win);
    render(lock);
    bool grabbed = grab_inputs(lock);
    if (state == LOCKED)
        discard_input(lock);
    if (publish(STATE_FILE, "locked\n") && grabbed && state == SLEEPING)
        acknowledge_sleep(lock);
}

static bool unlock(struct locker *lock)
{
    if (!publish(STATE_FILE, "unlocked\n"))
        return false;
    unlink(SLEEP_ACK);
    lock->state = UNLOCKED;
    lock->error_until = 0;
    lock->pressed = NULL;
    lock->pointer_grabbed = lock->keyboard_grabbed = false;
    XUngrabPointer(lock->dpy, CurrentTime);
    XUngrabKeyboard(lock->dpy, CurrentTime);
    XUnmapWindow(lock->dpy, lock->win);
    XFlush(lock->dpy);
    return true;
}

static void run_helper(int input)
{
    if (dup2(input, STDIN_FILENO) < 0 || fcntl(STDIN_FILENO, F_SETFD, 0) < 0)
        _exit(1);
    if (input > STDERR_FILENO)
        close(input);
    int sink = open("/dev/null", O_WRONLY);
    if (sink < 0 || dup2(sink, STDOUT_FILENO) < 0 || dup2(sink, STDERR_FILENO) < 0)
        _exit(1);
    if (sink > STDERR_FILENO)
        close(sink);
    execl(CHECKPW, CHECKPW, USERNAME, (char *)NULL);
    _exit(1);
}

static void try_unlock(struct locker *lock)
{
    if (!lock->pin_len)
        return;

    int input[2];
    if (pipe2(input, O_CLOEXEC) == 0) {
        /* At most 33 bytes, written while the read end is still ours. Wipe before fork. */
        lock->pin[lock->pin_len] = '\n';
        bool sent = write_all(input[1], lock->pin, lock->pin_len + 1);
        clear_pin(lock);
        close(input[1]);
        if (sent) {
            pid_t pid = fork();
            if (pid == 0)
                run_helper(input[0]);
            if (pid > 0) {
                lock->auth_pid = pid;
                lock->auth_until = now_ms() + 5000;
                lock->error_until = 0;
            }
        }
        close(input[0]);
    } else {
        clear_pin(lock);
    }
    if (!lock->auth_pid)
        lock->error_until = now_ms() + 1500;
    render(lock);
}

static void finish_auth(struct locker *lock)
{
    int status;
    bool timed_out = lock->auth_until && now_ms() >= lock->auth_until;
    if (timed_out)
        cancel_auth(lock);
    pid_t done = waitpid(lock->auth_pid, &status, WNOHANG);
    if (!done || (done < 0 && errno == EINTR)) {
        if (timed_out && lock->state == LOCKED) {
            lock->error_until = now_ms() + 1500;
            render(lock);
        }
        return;
    }
    bool valid = lock->auth_until && done > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    bool present_result = lock->auth_until || timed_out;
    lock->auth_pid = 0;
    lock->auth_until = 0;
    if (lock->state != LOCKED)
        return;
    discard_input(lock);
    if (valid && unlock(lock))
        return;
    if (present_result)
        lock->error_until = now_ms() + 1500;
    render(lock);
}

static void edit_pin(struct locker *lock, enum action action, char key)
{
    if (action == CLEAR)
        clear_pin(lock);
    else if (action == DEL && lock->pin_len)
        wipe(&lock->pin[--lock->pin_len], 1);
    else if (action == DIGIT && lock->pin_len < MAX_PIN)
        lock->pin[lock->pin_len++] = key;
    lock->error_until = 0;
    render(lock);
}

static void tap(struct locker *lock, int x, int y)
{
    for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
        const struct button *btn = &buttons[i];
        if (x < btn->x || x > btn->x + btn->w || y < btn->y || y > btn->y + btn->h)
            continue;
        lock->pressed = btn;
        lock->pressed_until = now_ms() + 140;
        if (btn->action == OK) {
            try_unlock(lock);
        } else if (btn->action == SLEEP) {
            lock->pressed = NULL;
            pid_t pid = read_pid(POWERD_PID_FILE);
            if (pid > 0)
                kill(pid, SIGUSR1);
        } else {
            edit_pin(lock, btn->action, btn->label[0]);
        }
        return;
    }
}

static void key_press(struct locker *lock, XKeyEvent *event)
{
    char text[16];
    KeySym sym;
    int count = XLookupString(event, text, sizeof(text), &sym, NULL);
    if (sym == XK_Return || sym == XK_KP_Enter)
        try_unlock(lock);
    else if (sym == XK_BackSpace)
        edit_pin(lock, DEL, 0);
    else if (sym == XK_Escape)
        edit_pin(lock, CLEAR, 0);
    else if (count > 0 && text[0] >= 32 && text[0] <= 126)
        edit_pin(lock, DIGIT, text[0]);
    wipe(text, sizeof(text));
}

static void on_signal(int signo)
{
    int saved = errno;
    char command;
    switch (signo) {
    case SIGHUP:  command = 'S'; break;
    case SIGUSR1: command = 'L'; break;
    case SIGUSR2: command = 'W'; break;
    case SIGCHLD: command = 'C'; break;
    default:      command = 'Q'; break;
    }
    if (write(signal_pipe[1], &command, 1) != 1) {
        if (command == 'Q')
            quit_requested = 1;
        else if (command != 'C')
            signal_overflow = 1;
    }
    errno = saved;
}

static bool setup_signals(void)
{
    if (pipe2(signal_pipe, O_NONBLOCK | O_CLOEXEC) != 0)
        return false;
    const int signals[] = { SIGHUP, SIGUSR1, SIGUSR2, SIGCHLD, SIGTERM, SIGINT };
    struct sigaction action = { .sa_handler = on_signal, .sa_flags = SA_RESTART | SA_NOCLDSTOP };
    sigfillset(&action.sa_mask);
    for (size_t i = 0; i < sizeof(signals) / sizeof(*signals); ++i) {
        if (sigaction(signals[i], &action, NULL) != 0)
            return false;
    }
    return true;
}

static bool handle_signals(struct locker *lock)
{
    char commands[64];
    for (;;) {
        ssize_t n = read(signal_pipe[0], commands, sizeof(commands));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        for (ssize_t i = 0; i < n; ++i) {
            switch (commands[i]) {
            case 'S': cover(lock, SLEEPING); break;
            case 'L': cover(lock, LOCKED); break;
            case 'W':
                if (lock->state != UNLOCKED)
                    cover(lock, LOCKED);
                break;
            case 'Q': return false;
            }
        }
    }
    if (quit_requested)
        return false;
    if (signal_overflow) {
        signal_overflow = 0;
        cover(lock, LOCKED);
    }
    return true;
}

static void raise_cover(struct locker *lock)
{
    XRaiseWindow(lock->dpy, lock->win);
    XFlush(lock->dpy);
}

static void handle_x(struct locker *lock)
{
    XEvent event;
    XNextEvent(lock->dpy, &event);
    if (lock->state == UNLOCKED)
        return;
    if (event.type == Expose && event.xexpose.count == 0)
        blit(lock);
    else if (event.type == VisibilityNotify && event.xvisibility.state != VisibilityUnobscured)
        raise_cover(lock);
    else if (lock->state == LOCKED && !lock->auth_pid) {
        if (event.type == ButtonPress)
            tap(lock, event.xbutton.x, event.xbutton.y);
        else if (event.type == KeyPress)
            key_press(lock, &event.xkey);
    }
}

static void shorten_timeout(int *timeout, int64_t now, int64_t deadline)
{
    if (deadline) {
        int delay = deadline <= now ? 0 : (int)(deadline - now);
        if (*timeout < 0 || delay < *timeout)
            *timeout = delay;
    }
}

static int run(struct locker *lock)
{
    struct pollfd fds[] = {
        { .fd = signal_pipe[0], .events = POLLIN },
        { .fd = ConnectionNumber(lock->dpy), .events = POLLIN },
    };
    while (handle_signals(lock)) {
        if (lock->auth_pid)
            finish_auth(lock);

        int64_t now = now_ms();
        int timeout = -1;
        shorten_timeout(&timeout, now, lock->auth_until);
        if (lock->state != UNLOCKED) {
            if (lock->grab_at && now >= lock->grab_at &&
                grab_inputs(lock) && lock->state == SLEEPING &&
                publish(STATE_FILE, "locked\n"))
                acknowledge_sleep(lock);
            shorten_timeout(&timeout, now, lock->grab_at);
            if (lock->raise_at < lock->raise_until) {
                if (now >= lock->raise_at) {
                    raise_cover(lock);
                    lock->raise_at = now + 1000;
                }
                if (lock->raise_at < lock->raise_until)
                    shorten_timeout(&timeout, now, lock->raise_at);
            }
        }
        if (lock->state == LOCKED) {
            bool redraw = now >= lock->refresh_at;
            if (lock->pressed_until && now >= lock->pressed_until) {
                lock->pressed = NULL;
                lock->pressed_until = 0;
                redraw = true;
            }
            if (lock->error_until && now >= lock->error_until) {
                lock->error_until = 0;
                redraw = true;
            }
            if (redraw)
                render(lock);
            shorten_timeout(&timeout, now, lock->refresh_at);
            shorten_timeout(&timeout, now, lock->pressed_until);
            shorten_timeout(&timeout, now, lock->error_until);
        }
        if (XPending(lock->dpy))
            handle_x(lock);
        else if (poll(fds, 2, timeout) < 0 && errno != EINTR)
            return 1;
        else if (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL))
            return 1;
    }
    return 0;
}

static bool setup_window(struct locker *lock)
{
    for (unsigned i = 0; i < 25; ++i) {
        lock->dpy = XOpenDisplay(NULL);
        if (lock->dpy)
            break;
        const struct timespec pause = { .tv_nsec = 250000000 };
        nanosleep(&pause, NULL);
    }
    if (!lock->dpy) {
        fprintf(stderr, "[miro-lock] cannot open X display\n");
        return false;
    }
    if (fcntl(ConnectionNumber(lock->dpy), F_SETFD, FD_CLOEXEC) != 0)
        return false;

    int screen = DefaultScreen(lock->dpy);
    int depth = DefaultDepth(lock->dpy, screen);
    Visual *visual = DefaultVisual(lock->dpy, screen);
    XSetWindowAttributes attrs = {
        .background_pixel = 0,
        .override_redirect = True,
        .event_mask = ExposureMask | VisibilityChangeMask | INPUT_MASK,
    };
    lock->win = XCreateWindow(lock->dpy, RootWindow(lock->dpy, screen), 0, 0,
        WIDTH, HEIGHT, 0, depth, InputOutput, visual, CWBackPixel | CWOverrideRedirect | CWEventMask, &attrs);
    lock->gc = XCreateGC(lock->dpy, lock->win, 0, NULL);
    if (!lock->win || !lock->gc ||
        !miro_ximage_init(&lock->buffer, lock->dpy, visual, depth, WIDTH, HEIGHT))
        return false;
    lock->cr = cairo_create(lock->buffer.surface);
    return cairo_status(lock->cr) == CAIRO_STATUS_SUCCESS;
}

int main(int argc, char **argv)
{
    bool start_locked = false;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--start-locked") == 0)
            start_locked = true;

    struct locker lock = { 0 };
    snprintf(lock.pid_text, sizeof(lock.pid_text), "%ld\n", (long)getpid());
    int result = 1;
    if (setup_signals() && setup_window(&lock)) {
        if (start_locked)
            cover(&lock, LOCKED);
        else
            publish(STATE_FILE, "unlocked\n");
        if (publish(PID_FILE, lock.pid_text)) {
            fprintf(stderr, "[miro-lock] started pid=%ld start_locked=%s\n",
                    (long)getpid(), start_locked ? "true" : "false");
            result = run(&lock);
        }
    }

    cancel_auth(&lock);
    clear_pin(&lock);
    if (read_pid(PID_FILE) == getpid()) {
        unlink(SLEEP_ACK);
        unlink(PID_FILE);
    }
    if (lock.cr)
        cairo_destroy(lock.cr);
    miro_ximage_destroy(&lock.buffer);
    if (lock.gc)
        XFreeGC(lock.dpy, lock.gc);
    if (lock.dpy)
        XCloseDisplay(lock.dpy);
    if (signal_pipe[0] >= 0) {
        close(signal_pipe[0]);
        close(signal_pipe[1]);
    }
    if (!result)
        fprintf(stderr, "[miro-lock] exited cleanly\n");
    return result;
}

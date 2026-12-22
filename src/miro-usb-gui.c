#define _POSIX_C_SOURCE 200809L
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include "miro-ximage.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { WIDTH = 300, HEIGHT = 340, STATUS_INTERVAL = 2000 };
enum action { NONE, STATUS, NETWORK, FLASH, CLOSE };

struct button {
    enum action action;
    int x, y, w, h;
    const char *label;
    unsigned fg, bg, active_bg;
};

static const struct button buttons[] = {
    { NETWORK, 18, 148, 264, 52, "USB Network (SSH / SFTP)", 0xf2fff7, 0x243045, 0x297552 },
    { FLASH,   18, 210, 264, 52, "USB Flash Drive (2 GB)",    0xfff2db, 0x243045, 0x855c24 },
    { CLOSE,   85, 278, 130, 44, "Close",                     0xdbe6f2, 0x2e384d, 0x2e384d },
};

struct usb_status {
    char mode[64], state[64];
    bool mounted;
};

struct job {
    enum action action;
    pid_t pid;
    int fd;
    char output[2048];
    size_t used;
};

struct gui {
    Display *display;
    Window window;
    Atom protocols, wm_delete;
    GC gc;
    struct miro_ximage buffer;
    cairo_t *cr;
    struct usb_status status;
    struct job job;
    enum action queued;
    bool closing, message_error;
    char message[39], status_error[39];
};

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The helper's protocol is ASCII. Keep diagnostics on one displayable line. */
static void copy_line(char *dst, size_t cap, const char *src)
{
    size_t n = 0;
    while (n + 1 < cap && src[n] && src[n] != '\n' && src[n] != '\r') {
        unsigned char c = (unsigned char)src[n];
        dst[n++] = c >= 32 && c <= 126 ? (char)c : '?';
    }
    dst[n] = '\0';
}

static struct usb_status parse_status(char *output)
{
    struct usb_status status = { "unknown", "unknown", false };
    char *save;
    for (char *line = strtok_r(output, "\r\n", &save); line;
         line = strtok_r(NULL, "\r\n", &save)) {
        if (strncmp(line, "MODE=", 5) == 0)
            copy_line(status.mode, sizeof(status.mode), line + 5);
        else if (strncmp(line, "STATE=", 6) == 0)
            copy_line(status.state, sizeof(status.state), line + 6);
        else if (strcmp(line, "MOUNTED=yes") == 0)
            status.mounted = true;
    }
    return status;
}

static bool start_job(struct gui *gui, enum action action)
{
    const char *arg;
    switch (action) {
    case STATUS: arg = "status"; break;
    case NETWORK: arg = "rndis"; break;
    case FLASH: arg = "ums"; break;
    default: return false;
    }

    int fds[2];
    if (pipe(fds) < 0)
        return false;
    pid_t pid = -1;
    if (fcntl(fds[0], F_SETFL, O_NONBLOCK) == 0)
        pid = fork();
    if (pid == 0) {
        close(fds[0]);
        close(ConnectionNumber(gui->display));
        int input = open("/dev/null", O_RDONLY);
        if (input < 0 || dup2(input, STDIN_FILENO) < 0 ||
            dup2(fds[1], STDOUT_FILENO) < 0 || dup2(fds[1], STDERR_FILENO) < 0)
            _exit(126);
        if (input > STDERR_FILENO)
            close(input);
        if (fds[1] > STDERR_FILENO)
            close(fds[1]);
        execlp("doas", "doas", "/usr/local/bin/miro-usb-mode", arg, (char *)NULL);
        static const char error[] = "Could not execute doas\n";
        (void)write(STDERR_FILENO, error, sizeof(error) - 1);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) {
        close(fds[0]);
        return false;
    }
    gui->job.action = action;
    gui->job.pid = pid;
    gui->job.fd = fds[0];
    gui->job.used = 0;
    gui->job.output[0] = '\0';
    return true;
}

static void drain_output(struct job *job)
{
    char buf[512];
    /* Bound work per tick even if a misbehaving child keeps writing. */
    for (int i = 0; job->fd >= 0 && i < 16; ++i) {
        ssize_t count = read(job->fd, buf, sizeof(buf));
        if (count > 0) {
            size_t room = sizeof(job->output) - job->used - 1;
            size_t keep = (size_t)count < room ? (size_t)count : room;
            memcpy(job->output + job->used, buf, keep);
            job->used += keep;
            job->output[job->used] = '\0';
        } else if (count == 0 || (errno != EAGAIN && errno != EINTR)) {
            close(job->fd);
            job->fd = -1;
        } else if (errno == EAGAIN) {
            break;
        }
    }
}

static bool finish_job(struct gui *gui, int64_t *next_status)
{
    struct job *job = &gui->job;
    if (job->action == NONE)
        return false;
    drain_output(job);
    int result;
    pid_t pid = waitpid(job->pid, &result, WNOHANG);
    if (pid == 0 || (pid < 0 && errno == EINTR))
        return false;
    drain_output(job);
    if (job->fd >= 0)
        close(job->fd);
    job->fd = -1;
    bool ok = pid > 0 && WIFEXITED(result) && WEXITSTATUS(result) == 0;
    const char *error = strstr(job->output, "ERROR:");
    if (!error)
        error = job->output;
    error += strspn(error, " \t\r\n");

    if (job->action == STATUS) {
        bool changed = true;
        if (ok) {
            struct usb_status status = parse_status(job->output);
            changed = strcmp(gui->status.mode, status.mode) != 0 ||
                      strcmp(gui->status.state, status.state) != 0 ||
                      gui->status.mounted != status.mounted || gui->status_error[0];
            gui->status = status;
            gui->status_error[0] = '\0';
        } else {
            copy_line(gui->status_error, sizeof(gui->status_error),
                      *error ? error : "Could not read USB status");
        }
        job->action = NONE;
        *next_status = now_ms() + STATUS_INTERVAL;
        return changed;
    }

    gui->message_error = !ok;
    copy_line(gui->message, sizeof(gui->message),
              ok ? (job->action == NETWORK ? "Switched to USB Network" : "Switched to Flash Drive")
                 : (*error ? error : "USB mode switch failed"));
    job->action = NONE;
    *next_status = 0;
    return true;
}

static void color(cairo_t *cr, unsigned rgb)
{
    cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255.0,
                         ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0);
}

static void round_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    const double half_pi = 1.5707963267948966;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -half_pi, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, half_pi);
    cairo_arc(cr, x + r, y + h - r, r, half_pi, 2 * half_pi);
    cairo_arc(cr, x + r, y + r, r, 2 * half_pi, 3 * half_pi);
    cairo_close_path(cr);
}

static void text(cairo_t *cr, const char *value, double x, double y, int size,
                 unsigned rgb, bool bold, bool centered)
{
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    if (centered) {
        cairo_text_extents_t ext;
        cairo_text_extents(cr, value, &ext);
        x -= ext.width / 2 + ext.x_bearing;
        y -= ext.height / 2 + ext.y_bearing;
    }
    color(cr, rgb);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, value);
}

static bool switching(const struct gui *gui)
{
    return gui->job.action == NETWORK || gui->job.action == FLASH;
}

static void render(struct gui *gui)
{
    cairo_t *cr = gui->cr;
    color(cr, 0x121721);
    cairo_paint(cr);
    text(cr, "USB Connection Mode", WIDTH / 2, 24, 15, 0xf2f7ff, true, true);

    round_rect(cr, 18, 46, 264, 78, 8);
    color(cr, 0x1c2433);
    cairo_fill_preserve(cr);
    color(cr, 0x3d4f6b);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    bool ums = strstr(gui->status.mode, "mass_storage") != NULL;
    bool rndis = strstr(gui->status.mode, "rndis") != NULL;
    const char *mode = ums ? "Flash Drive (2 GB)" : rndis ? "Network (SSH/SFTP)" : gui->status.mode;
    char line[128];
    cairo_save(cr);
    cairo_rectangle(cr, 24, 46, 252, 78);
    cairo_clip(cr);
    snprintf(line, sizeof(line), "Mode: %s", mode);
    text(cr, line, 30, 68, 12, rndis ? 0x73d99e : 0xf5c76b, true, false);
    snprintf(line, sizeof(line), "USB: %s  |  Storage: %s", gui->status.state,
             gui->status.mounted ? "mounted" : "unmounted");
    text(cr, line, 30, 90, 11, 0xc2cfe0, false, false);
    text(cr, "SFTP: sftp://user@172.16.42.1", 30, 110, 11, 0x85ade6, false, false);
    cairo_restore(cr);

    const char *msg = gui->message;
    bool error = gui->message_error;
    if (gui->closing || switching(gui) || gui->queued != NONE) {
        msg = gui->closing ? "Finishing USB operation before closing" : "Switching USB mode...";
        error = false;
    } else if (gui->status_error[0] && !gui->message_error) {
        msg = gui->status_error;
        error = true;
    }
    if (*msg)
        text(cr, msg, WIDTH / 2, 136, 11, error ? 0xf56b6b : 0x73e099, true, true);

    for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
        const struct button *b = &buttons[i];
        bool active = (b->action == NETWORK && rndis) || (b->action == FLASH && ums);
        round_rect(cr, b->x, b->y, b->w, b->h, 9);
        color(cr, active ? b->active_bg : b->bg);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 1.2);
        color(cr, 0x4d6385);
        cairo_stroke(cr);
        bool disabled = gui->closing || (b->action != CLOSE && (switching(gui) || gui->queued != NONE));
        text(cr, b->label, b->x + b->w / 2, b->y + b->h / 2, 13,
             disabled ? 0x9ca8b8 : b->fg, true, true);
    }
    miro_ximage_present(&gui->buffer, gui->display, gui->window, gui->gc);
}

static void close_when_idle(struct gui *gui)
{
    /* A root switch already in progress must finish; don't interrupt sync or
       leave its mount/gadget changes running after a normal window close. */
    gui->closing = true;
    gui->queued = NONE;
}

static int run(struct gui *gui)
{
    int64_t next_status = 0;
    bool dirty = true;
    for (;;) {
        while (XPending(gui->display)) {
            XEvent event;
            XNextEvent(gui->display, &event);
            if (event.type == Expose) {
                dirty = true;
            } else if (event.type == ClientMessage && event.xclient.window == gui->window &&
                       event.xclient.message_type == gui->protocols && event.xclient.format == 32 &&
                       (Atom)event.xclient.data.l[0] == gui->wm_delete) {
                close_when_idle(gui);
                dirty = true;
            } else if (event.type == ButtonPress && !gui->closing) {
                for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
                    const struct button *b = &buttons[i];
                    int x = event.xbutton.x, y = event.xbutton.y;
                    if (x < b->x || x > b->x + b->w || y < b->y || y > b->y + b->h)
                        continue;
                    if (b->action == CLOSE) {
                        close_when_idle(gui);
                        dirty = true;
                    } else if (!switching(gui) && gui->queued == NONE) {
                        gui->queued = b->action;
                        dirty = true;
                    }
                    break;
                }
            }
        }

        if (finish_job(gui, &next_status))
            dirty = true;
        if (gui->job.action == NONE) {
            if (gui->closing)
                return 0;
            if (gui->queued != NONE) {
                if (!start_job(gui, gui->queued)) {
                    copy_line(gui->message, sizeof(gui->message), "Could not start USB mode switch");
                    gui->message_error = true;
                }
                gui->queued = NONE;
                dirty = true;
            } else if (now_ms() >= next_status && !start_job(gui, STATUS)) {
                copy_line(gui->status_error, sizeof(gui->status_error), "Could not start USB status check");
                next_status = now_ms() + STATUS_INTERVAL;
                dirty = true;
            }
        }
        if (dirty) {
            render(gui);
            dirty = false;
        }

        /* No busy wait: poll wakes on X events or output. The short timeout
           while a child runs also catches exits without output. */
        struct pollfd fds[] = {
            { ConnectionNumber(gui->display), POLLIN, 0 },
            { gui->job.fd, POLLIN, 0 },
        };
        int64_t delay = gui->job.action != NONE ? 100 : next_status - now_ms();
        if (poll(fds, 2, delay > 0 ? (int)delay : 0) < 0 && errno != EINTR) {
            perror("poll");
            return 1;
        }
    }
}

static bool setup_image(struct gui *gui, Visual *visual, int depth)
{
    if (!miro_ximage_init(&gui->buffer, gui->display, visual, depth, WIDTH, HEIGHT))
        return false;
    gui->cr = cairo_create(gui->buffer.surface);
    return cairo_status(gui->cr) == CAIRO_STATUS_SUCCESS;
}

int main(void)
{
    struct gui gui = { .status = { "unknown", "unknown", false }, .job = { .fd = -1 } };
    gui.display = XOpenDisplay(NULL);
    if (!gui.display) {
        fputs("ERROR: cannot open X display\n", stderr);
        return 1;
    }
    int screen = DefaultScreen(gui.display);
    Visual *visual = DefaultVisual(gui.display, screen);
    gui.window = XCreateSimpleWindow(gui.display, RootWindow(gui.display, screen),
                                     10, 50, WIDTH, HEIGHT, 0, 0, BlackPixel(gui.display, screen));
    XSelectInput(gui.display, gui.window, ExposureMask | ButtonPressMask);
    XStoreName(gui.display, gui.window, "USB Mode");
    XSizeHints hints = { .flags = PMinSize | PMaxSize, .min_width = WIDTH, .min_height = HEIGHT,
                         .max_width = WIDTH, .max_height = HEIGHT };
    XSetWMNormalHints(gui.display, gui.window, &hints);
    gui.protocols = XInternAtom(gui.display, "WM_PROTOCOLS", False);
    gui.wm_delete = XInternAtom(gui.display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(gui.display, gui.window, &gui.wm_delete, 1);
    gui.gc = XCreateGC(gui.display, gui.window, 0, NULL);

    int result = 1;
    if (gui.gc && setup_image(&gui, visual, DefaultDepth(gui.display, screen))) {
        XMapWindow(gui.display, gui.window);
        result = run(&gui);
    } else {
        fputs("ERROR: cannot create USB Mode graphics\n", stderr);
    }
    if (gui.cr)
        cairo_destroy(gui.cr);
    miro_ximage_destroy(&gui.buffer);
    if (gui.gc)
        XFreeGC(gui.display, gui.gc);
    XCloseDisplay(gui.display);
    return result;
}

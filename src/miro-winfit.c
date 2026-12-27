#define _POSIX_C_SOURCE 200809L

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>
#include <xfconf/xfconf.h>

#define PID_FILE "/tmp/miro-winfit.pid"
#define PANEL_H 34
#define TITLE_H 30
#define BACKDROP "/backdrop/screen0/"
#define SOURCE BACKDROP "monitor0/workspace0/"
#define TARGET BACKDROP "monitordefault/"

typedef struct {
    Display *display;
    Window root;
    Atom client_list, type, dialog, state, max_h, max_v;
    Atom skipped[7];
    GHashTable *seen;
    gboolean scan_tag;
    GMainLoop *loop;
} Fitter;

static unsigned long *get_property(Fitter *f, Window w, Atom property,
                                   Atom expected, unsigned long *length)
{
    Atom type;
    int format;
    unsigned long remaining;
    unsigned char *data = NULL;

    if (XGetWindowProperty(f->display, w, property, 0, 0x1fffffffL, False,
                           expected, &type, &format, length, &remaining,
                           &data) == Success && type == expected && format == 32)
        return (unsigned long *)data;
    if (data)
        XFree(data);
    *length = 0;
    return NULL;
}

static void fit_window(Fitter *f, Window w)
{
    Display *d = f->display;
    int scr = DefaultScreen(d);
    int screen_w = DisplayWidth(d, scr);
    int screen_h = DisplayHeight(d, scr);
    int work_h = screen_h - PANEL_H;
    int max_client_w = screen_w - 6;
    int max_client_h = work_h - TITLE_H;
    unsigned long count;
    unsigned long *types = get_property(f, w, f->type, XA_ATOM, &count);
    gboolean dialog = FALSE, skip = FALSE;
    for (unsigned long i = 0; i < count; ++i) {
        dialog |= types[i] == f->dialog;
        for (size_t j = 0; j < G_N_ELEMENTS(f->skipped); ++j)
            skip |= types[i] == f->skipped[j];
    }
    if (types)
        XFree(types);
    if (skip)
        return;

    XSizeHints hints;
    long supplied;
    if (XGetWMNormalHints(d, w, &hints, &supplied) && (hints.flags & PMinSize) &&
        (hints.min_width > max_client_w || hints.min_height > max_client_h)) {
        hints.min_width = MIN(hints.min_width, max_client_w);
        hints.min_height = MIN(hints.min_height, max_client_h);
        XSetWMNormalHints(d, w, &hints);
    }

    Window root, child;
    int x, y;
    unsigned int width, height, border, depth;
    if (!XGetGeometry(d, w, &root, &x, &y, &width, &height, &border, &depth) ||
        !XTranslateCoordinates(d, w, f->root, 0, 0, &x, &y, &child))
        return;

    if (width > screen_w || height > work_h - 20) {
        if (!dialog) {
            XEvent event = {0};
            event.xclient.type = ClientMessage;
            event.xclient.display = d;
            event.xclient.window = w;
            event.xclient.message_type = f->state;
            event.xclient.format = 32;
            event.xclient.data.l[0] = 1; /* _NET_WM_STATE_ADD */
            event.xclient.data.l[1] = (long)f->max_h;
            event.xclient.data.l[2] = (long)f->max_v;
            event.xclient.data.l[3] = 1; /* application */
            XSendEvent(d, f->root, False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
        }
        unsigned int new_width = MIN(width, max_client_w);
        unsigned int new_height = MIN(height, max_client_h);
        XMoveResizeWindow(d, w, 0, 0, new_width, new_height);
        g_message("fit 0x%lx %ux%u -> %ux%u", w, width, height, new_width, new_height);
    } else {
        int new_x = CLAMP(x, 0, screen_w - (int)width);
        int new_y = CLAMP(y, 0, work_h - (int)height);
        if (x != new_x || y != new_y) {
            XMoveWindow(d, w, new_x, new_y);
            g_message("move 0x%lx (%d,%d) -> (%d,%d)", w, x, y, new_x, new_y);
        }
    }
}

static gboolean expired(gpointer key, gpointer value, gpointer tag)
{
    (void)key;
    return value != tag;
}

static void scan_clients(Fitter *f)
{
    unsigned long count;
    unsigned long *clients = get_property(f, f->root, f->client_list, XA_WINDOW, &count);
    f->scan_tag = !f->scan_tag;
    gpointer tag = GINT_TO_POINTER(f->scan_tag);

    for (unsigned long i = 0; i < count; ++i) {
        /* XIDs fit into 32 bits regardless of libX11's unsigned long width. */
        if (g_hash_table_insert(f->seen, GUINT_TO_POINTER((guint)clients[i]), tag))
            fit_window(f, clients[i]);
    }
    g_hash_table_foreach_remove(f->seen, expired, tag);
    if (clients)
        XFree(clients);
    XFlush(f->display);
}

static void drain_x_events(Fitter *f)
{
    gboolean rescan;
    do {
        rescan = FALSE;
        while (XPending(f->display)) {
            XEvent e;
            XNextEvent(f->display, &e);
            if (e.type == PropertyNotify && e.xproperty.atom == f->client_list)
                rescan = TRUE;
        }
        if (rescan)
            scan_clients(f);
    } while (rescan); /* A round trip in scan_clients can queue more events. */
}

static gboolean x_ready(gint fd, GIOCondition condition, gpointer data)
{
    (void)fd;
    Fitter *f = data;
    if (condition & (G_IO_HUP | G_IO_ERR | G_IO_NVAL))
        g_main_loop_quit(f->loop);
    else
        drain_x_events(f);
    return G_SOURCE_CONTINUE;
}

static gboolean stop(gpointer loop)
{
    g_main_loop_quit(loop);
    return G_SOURCE_CONTINUE;
}

static int x_error(Display *d, XErrorEvent *error)
{
    /* A client can disappear between reading _NET_CLIENT_LIST and querying it. */
    if (error->error_code != BadWindow && error->error_code != BadDrawable) {
        char message[128];
        XGetErrorText(d, error->error_code, message, sizeof(message));
        g_warning("X11: %s (%u/%u)", message, error->request_code, error->minor_code);
    }
    return 0;
}

static const char *const mirrored[] = {
    "last-image", "image-style", "color-style", "backdrop-cycle-enable", "backdrop-cycle-period",
};

static gboolean equal_value(const GValue *a, const GValue *b)
{
    if (G_VALUE_TYPE(a) != G_VALUE_TYPE(b))
        return FALSE;
    if (G_VALUE_HOLDS_STRING(a))
        return g_strcmp0(g_value_get_string(a), g_value_get_string(b)) == 0;
    if (G_VALUE_HOLDS_INT(a))
        return g_value_get_int(a) == g_value_get_int(b);
    if (G_VALUE_HOLDS_UINT(a))
        return g_value_get_uint(a) == g_value_get_uint(b);
    if (G_VALUE_HOLDS_BOOLEAN(a))
        return g_value_get_boolean(a) == g_value_get_boolean(b);
    return FALSE;
}

static void set_if_changed(XfconfChannel *channel, const char *path, const GValue *value)
{
    GValue old = G_VALUE_INIT;
    gboolean changed = TRUE;
    if (xfconf_channel_get_property(channel, path, &old)) {
        changed = !equal_value(&old, value);
        g_value_unset(&old);
    }
    if (changed)
        xfconf_channel_set_property(channel, path, value);
}

static void mirror(XfconfChannel *channel, const char *key, const GValue *value)
{
    if (G_VALUE_HOLDS_STRING(value) && !g_strcmp0(g_value_get_string(value), ""))
        return;

    char path[128];
    for (int i = 0; i < 2; ++i) {
        g_snprintf(path, sizeof(path), TARGET "workspace%d/%s", i, key);
        set_if_changed(channel, path, value);
    }
    if (!strcmp(key, "last-image"))
        set_if_changed(channel, TARGET "image-path", value);
    else if (!strcmp(key, "image-style"))
        set_if_changed(channel, TARGET "image-style", value);
}

static void backdrop_changed(XfconfChannel *channel, const char *path,
                             const GValue *value, gpointer unused)
{
    (void)unused;
    if (!G_IS_VALUE(value) || !g_str_has_prefix(path, SOURCE))
        return;
    const char *key = path + sizeof(SOURCE) - 1;
    for (size_t i = 0; i < G_N_ELEMENTS(mirrored); ++i) {
        if (!strcmp(key, mirrored[i])) {
            mirror(channel, key, value);
            return;
        }
    }
}

static XfconfChannel *start_backdrop(void)
{
    GError *error = NULL;
    if (!xfconf_init(&error)) {
        g_warning("Wallpaper sync: %s", error->message);
        g_error_free(error);
        return NULL;
    }
    XfconfChannel *channel = xfconf_channel_new("xfce4-desktop");
    g_signal_connect(channel, "property-changed", G_CALLBACK(backdrop_changed), NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(mirrored); ++i) {
        char path[128];
        GValue value = G_VALUE_INIT;
        g_snprintf(path, sizeof(path), SOURCE "%s", mirrored[i]);
        if (xfconf_channel_get_property(channel, path, &value)) {
            mirror(channel, mirrored[i], &value);
            g_value_unset(&value);
        }
    }
    return channel;
}

int main(void)
{
    Fitter f = {0};
    f.display = XOpenDisplay(NULL);
    if (!f.display) {
        g_printerr("miro-winfit: cannot open X display\n");
        return 1;
    }
    int pidfile = open(PID_FILE, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (pidfile < 0 || flock(pidfile, LOCK_EX | LOCK_NB) < 0 ||
        ftruncate(pidfile, 0) < 0 || dprintf(pidfile, "%ld\n", (long)getpid()) < 0) {
        perror(PID_FILE);
        if (pidfile >= 0)
            close(pidfile);
        XCloseDisplay(f.display);
        return 1;
    }

    XSetErrorHandler(x_error);
    f.root = DefaultRootWindow(f.display);
    char *atoms[] = {
        "_NET_CLIENT_LIST", "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DIALOG", "_NET_WM_STATE",
        "_NET_WM_STATE_MAXIMIZED_HORZ", "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_WINDOW_TYPE_DOCK",
        "_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_POPUP_MENU",
        "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU", "_NET_WM_WINDOW_TYPE_TOOLTIP", "_NET_WM_WINDOW_TYPE_NOTIFICATION",
    };
    Atom loaded[G_N_ELEMENTS(atoms)];
    XInternAtoms(f.display, atoms, G_N_ELEMENTS(atoms), False, loaded);
    f.client_list = loaded[0];
    f.type = loaded[1];
    f.dialog = loaded[2];
    f.state = loaded[3];
    f.max_h = loaded[4];
    f.max_v = loaded[5];
    memcpy(f.skipped, loaded + 6, sizeof(f.skipped));

    f.seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    f.loop = g_main_loop_new(NULL, FALSE);
    XSelectInput(f.display, f.root, PropertyChangeMask);
    guint source = g_unix_fd_add(ConnectionNumber(f.display), G_IO_IN | G_IO_HUP | G_IO_ERR, x_ready, &f);
    guint term = g_unix_signal_add(SIGTERM, stop, f.loop);
    guint intr = g_unix_signal_add(SIGINT, stop, f.loop);
    scan_clients(&f);
    XfconfChannel *channel = start_backdrop();
    drain_x_events(&f);
    g_message("started pid=%ld", (long)getpid());
    g_main_loop_run(f.loop);

    g_source_remove(intr);
    g_source_remove(term);
    g_source_remove(source);
    if (channel) {
        g_object_unref(channel);
        xfconf_shutdown();
    }
    g_main_loop_unref(f.loop);
    g_hash_table_unref(f.seen);
    XCloseDisplay(f.display);
    unlink(PID_FILE);
    close(pidfile);
    return 0;
}

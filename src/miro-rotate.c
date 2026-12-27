#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define XORG_CONF   "/etc/X11/xorg.conf.d/10-fbdev.conf"
#define STATE_FILE  "/etc/miro-rotation"
#define UNLOCK_FLAG "/tmp/miro-rotate-unlocked"

static const char *CONF_PORTRAIT =
    "Section \"ServerLayout\"\n"
    "  Identifier \"Layout0\"\n"
    "  Screen \"Screen0\"\n"
    "  InputDevice \"Touch\" \"CorePointer\"\n"
    "  InputDevice \"Keys\" \"CoreKeyboard\"\n"
    "EndSection\n"
    "Section \"InputDevice\"\n"
    "  Identifier \"Touch\"\n"
    "  Driver \"libinput\"\n"
    "  Option \"Device\" \"/dev/input/event3\"\n"
    "EndSection\n"
    "Section \"InputDevice\"\n"
    "  Identifier \"Keys\"\n"
    "  Driver \"libinput\"\n"
    "  Option \"Device\" \"/dev/input/event2\"\n"
    "EndSection\n"
    "Section \"Device\"\n"
    "  Identifier \"Card0\"\n"
    "  Driver \"fbdev\"\n"
    "  Option \"fbdev\" \"/dev/fb0\"\n"
    "  Option \"SWCursor\" \"on\"\n"
    "EndSection\n"
    "Section \"Screen\"\n"
    "  Identifier \"Screen0\"\n"
    "  Device \"Card0\"\n"
    "  DefaultDepth 24\n"
    "  SubSection \"Display\"\n"
    "    Depth 32\n"
    "  EndSubSection\n"
    "EndSection\n"
    "Section \"ServerFlags\"\n"
    "  Option \"AutoAddDevices\" \"false\"\n"
    "  Option \"Pixmap\" \"24\"\n"
    "EndSection\n";

static const char *CONF_LANDSCAPE =
    "Section \"ServerLayout\"\n"
    "  Identifier \"Layout0\"\n"
    "  Screen \"Screen0\"\n"
    "  InputDevice \"Touch\" \"CorePointer\"\n"
    "  InputDevice \"Keys\" \"CoreKeyboard\"\n"
    "EndSection\n"
    "Section \"InputDevice\"\n"
    "  Identifier \"Touch\"\n"
    "  Driver \"libinput\"\n"
    "  Option \"Device\" \"/dev/input/event3\"\n"
    "  Option \"CalibrationMatrix\" \"0 1 0 -1 0 1 0 0 1\"\n"
    "EndSection\n"
    "Section \"InputDevice\"\n"
    "  Identifier \"Keys\"\n"
    "  Driver \"libinput\"\n"
    "  Option \"Device\" \"/dev/input/event2\"\n"
    "EndSection\n"
    "Section \"Device\"\n"
    "  Identifier \"Card0\"\n"
    "  Driver \"fbdev\"\n"
    "  Option \"fbdev\" \"/dev/fb0\"\n"
    "  Option \"SWCursor\" \"on\"\n"
    "  Option \"Rotate\" \"CW\"\n"
    "EndSection\n"
    "Section \"Screen\"\n"
    "  Identifier \"Screen0\"\n"
    "  Device \"Card0\"\n"
    "  DefaultDepth 24\n"
    "  SubSection \"Display\"\n"
    "    Depth 32\n"
    "  EndSubSection\n"
    "EndSection\n"
    "Section \"ServerFlags\"\n"
    "  Option \"AutoAddDevices\" \"false\"\n"
    "  Option \"Pixmap\" \"24\"\n"
    "EndSection\n";

static int is_landscape(void) {
    char buf[32] = {0};
    int fd = open(STATE_FILE, O_RDONLY);
    if (fd >= 0) {
        ssize_t r = read(fd, buf, sizeof(buf) - 1);
        (void)r;
        close(fd);
        return strncmp(buf, "landscape", 9) == 0;
    }
    fd = open(XORG_CONF, O_RDONLY);
    if (fd >= 0) {
        char conf[1024] = {0};
        ssize_t r = read(fd, conf, sizeof(conf) - 1);
        (void)r;
        close(fd);
        return strstr(conf, "\"Rotate\" \"CW\"") != NULL;
    }
    return 0;
}

static int write_text(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t len = strlen(text);
    ssize_t w = write(fd, text, len);
    int err = errno;
    close(fd);
    errno = err;
    return (w == (ssize_t)len) ? 0 : -1;
}

static int was_unlocked(void) {
    char buf[32] = {0};
    int fd = open("/tmp/miro-lock.state", O_RDONLY);
    if (fd < 0) return 0;
    ssize_t r = read(fd, buf, sizeof(buf) - 1);
    (void)r;
    close(fd);
    return strncmp(buf, "unlocked", 8) == 0;
}

int main(int argc, char **argv) {
    const char *cmd = (argc > 1) ? argv[1] : "toggle";

    if (strcmp(cmd, "status") == 0) {
        puts(is_landscape() ? "landscape" : "portrait");
        return 0;
    }

    int target_land = -1;
    if (strcmp(cmd, "portrait") == 0) target_land = 0;
    else if (strcmp(cmd, "landscape") == 0) target_land = 1;
    else if (strcmp(cmd, "toggle") == 0) target_land = !is_landscape();
    else {
        fprintf(stderr, "Usage: miro-rotate [portrait|landscape|toggle|status]\n");
        return 2;
    }

    if (setuid(0) < 0) {
        perror("setuid(0)");
        return 1;
    }

    if (write_text(XORG_CONF, target_land ? CONF_LANDSCAPE : CONF_PORTRAIT) < 0) {
        perror("write " XORG_CONF);
        return 1;
    }
    write_text(STATE_FILE, target_land ? "landscape\n" : "portrait\n");

    int unlock_flag = was_unlocked();
    if (unlock_flag)
        write_text(UNLOCK_FLAG, "1\n");

    /* Restart Xorg/XFCE cleanly in a detached child so callers don't get killed first */
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
            dup2(null, 2);
            if (null > 2) close(null);
        }
        execl("/bin/sh", "sh", "-c",
              "sleep 0.1; "
              "pkill -TERM xfce4-session 2>/dev/null || true; "
              "pkill -TERM dwm 2>/dev/null || true; "
              "pkill -TERM lisgd 2>/dev/null || true; "
              "pkill -f '[m]iro-sxmo-bar' 2>/dev/null || true; "
              "pkill -TERM miro-winfit 2>/dev/null || true; "
              "pkill -TERM miro-kbd 2>/dev/null || true; "
              "pkill -TERM miro-lock 2>/dev/null || true; "
              "pkill -TERM miro-powerd 2>/dev/null || true; "
              "i=0; while pidof Xorg >/dev/null 2>&1 && [ $i -lt 5 ]; do sleep 0.15; i=$((i+1)); done; "
              "pkill -TERM Xorg 2>/dev/null || true; "
              "i=0; while pidof Xorg >/dev/null 2>&1 && [ $i -lt 14 ]; do sleep 0.15; i=$((i+1)); done; "
              "pkill -KILL Xorg 2>/dev/null || true; "
              "sleep 0.25; "
              "rm -f /tmp/.X0-lock /tmp/.X11-unix/X0; "
              "exec /etc/local.d/20-openbox-gui.start",
              NULL);
        _exit(127);
    }

    puts(target_land ? "landscape" : "portrait");
    return 0;
}

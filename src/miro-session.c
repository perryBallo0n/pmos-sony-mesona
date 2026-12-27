#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STATE_FILE  "/etc/miro-session"
#define UNLOCK_FLAG "/tmp/miro-rotate-unlocked"

static int is_sxmo(void) {
    char buf[32] = {0};
    int fd = open(STATE_FILE, O_RDONLY);
    if (fd >= 0) {
        ssize_t r = read(fd, buf, sizeof(buf) - 1);
        (void)r;
        close(fd);
        return strncmp(buf, "sxmo", 4) == 0;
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
    const char *cmd = (argc > 1) ? argv[1] : "status";

    if (strcmp(cmd, "status") == 0) {
        puts(is_sxmo() ? "sxmo" : "xfce");
        return 0;
    }

    int target_sxmo = -1;
    if (strcmp(cmd, "xfce") == 0) target_sxmo = 0;
    else if (strcmp(cmd, "sxmo") == 0) target_sxmo = 1;
    else if (strcmp(cmd, "toggle") == 0) target_sxmo = !is_sxmo();
    else {
        fprintf(stderr, "Usage: miro-session [xfce|sxmo|toggle|status]\n");
        return 2;
    }

    if (setuid(0) < 0) {
        perror("setuid(0)");
        return 1;
    }

    if (write_text(STATE_FILE, target_sxmo ? "sxmo\n" : "xfce\n") < 0) {
        perror("write " STATE_FILE);
        return 1;
    }

    if (was_unlocked())
        write_text(UNLOCK_FLAG, "1\n");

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

    puts(target_sxmo ? "sxmo" : "xfce");
    return 0;
}

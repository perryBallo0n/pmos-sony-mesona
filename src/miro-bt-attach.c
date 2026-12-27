#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <termios.h>
#include <unistd.h>

#ifndef N_HCI
#define N_HCI 15
#endif
#ifndef HCIUARTSETPROTO
#define HCIUARTSETPROTO _IOW('U', 200, int)
#endif
#ifndef HCI_UART_H4
#define HCI_UART_H4 0
#endif

#define DEFAULT_TTY "/dev/ttyHS0"
#define DEFAULT_HCD "/lib/firmware/brcm/BCM4330B1_002.001.003.0750.0775.hcd"
#define RFKILL_STATE "/sys/class/rfkill/rfkill0/state"
#define TTY_DEV_SYSFS "/sys/class/tty/ttyHS0/dev"
#define WLAN_ADDR_SYSFS "/sys/class/net/wlan0/address"

static void write_str(const char *path, const char *val) {
    int fd = open(path, O_WRONLY);
    if (fd >= 0) {
        (void)write(fd, val, strlen(val));
        close(fd);
    }
}

static void ensure_tty_node(void) {
    struct stat st;
    if (stat(DEFAULT_TTY, &st) == 0)
        return;
    FILE *f = fopen(TTY_DEV_SYSFS, "r");
    if (!f)
        return;
    unsigned maj = 0, min = 0;
    if (fscanf(f, "%u:%u", &maj, &min) == 2 && maj > 0) {
        (void)mknod(DEFAULT_TTY, S_IFCHR | 0660, makedev(maj, min));
    }
    fclose(f);
}

static int read_exact_timeout(int fd, uint8_t *buf, size_t len, int timeout_ms) {
    size_t got = 0;
    while (got < len) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv;
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        int r = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -ETIMEDOUT;
        ssize_t n = read(fd, buf + got, len - got);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return -1;
        }
        if (n == 0) return -EIO;
        got += (size_t)n;
    }
    return 0;
}

static int write_all(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int hci_cmd(int fd, uint16_t opcode, const uint8_t *params, uint8_t plen, int timeout_ms) {
    uint8_t pkt[260];
    pkt[0] = 0x01;
    pkt[1] = (uint8_t)(opcode & 0xFF);
    pkt[2] = (uint8_t)((opcode >> 8) & 0xFF);
    pkt[3] = plen;
    if (plen > 0 && params)
        memcpy(pkt + 4, params, plen);
    if (write_all(fd, pkt, 4 + plen) < 0)
        return -1;

    uint8_t evt[260];
    for (int tries = 0; tries < 8; tries++) {
        int r = read_exact_timeout(fd, evt, 1, timeout_ms);
        if (r < 0) return r;
        if (evt[0] != 0x04) continue;
        r = read_exact_timeout(fd, evt + 1, 2, timeout_ms);
        if (r < 0) return r;
        uint8_t elen = evt[2];
        if (elen > 0) {
            r = read_exact_timeout(fd, evt + 3, elen, timeout_ms);
            if (r < 0) return r;
        }
        if (evt[1] == 0x0E && elen >= 4) {
            uint16_t rop = (uint16_t)evt[4] | ((uint16_t)evt[5] << 8);
            if (rop == opcode) {
                return evt[6]; /* HCI status: 0 = success */
            }
        }
    }
    return -EPROTO;
}

static int set_speed(int fd, speed_t spd) {
    struct termios ti;
    if (tcgetattr(fd, &ti) < 0) return -1;
    cfmakeraw(&ti);
    ti.c_cflag |= CLOCAL | CREAD | CRTSCTS;
    cfsetospeed(&ti, spd);
    cfsetispeed(&ti, spd);
    return tcsetattr(fd, TCSANOW, &ti);
}

static void power_cycle_bt(void) {
    write_str(RFKILL_STATE, "0\n");
    usleep(200000);
    write_str(RFKILL_STATE, "1\n");
    usleep(400000);
}

static int download_hcd(int fd, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[miro-bt-attach] cannot open HCD %s: %s\n", path, strerror(errno));
        return -1;
    }
    uint8_t hdr[3];
    uint8_t payload[256];
    int count = 0;
    while (fread(hdr, 1, 3, f) == 3) {
        uint16_t op = (uint16_t)hdr[0] | ((uint16_t)hdr[1] << 8);
        uint8_t plen = hdr[2];
        if (plen > 0 && fread(payload, 1, plen, f) != plen) {
            fprintf(stderr, "[miro-bt-attach] truncated HCD at record %d\n", count);
            fclose(f);
            return -1;
        }
        int st = hci_cmd(fd, op, payload, plen, 2000);
        if (st != 0) {
            fprintf(stderr, "[miro-bt-attach] HCD rec %d (op=0x%04x len=%u) failed st=%d\n", count, op, plen, st);
            fclose(f);
            return -1;
        }
        count++;
    }
    fclose(f);
    fprintf(stderr, "[miro-bt-attach] downloaded %d HCD records\n", count);
    return 0;
}

static void set_bdaddr_from_wlan(int fd) {
    uint8_t addr[6] = { 0x02, 0x1A, 0x7D, 0xDA, 0x71, 0x13 };
    FILE *f = fopen(WLAN_ADDR_SYSFS, "r");
    if (f) {
        unsigned b[6];
        if (fscanf(f, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6) {
            for (int i = 0; i < 6; i++) addr[i] = (uint8_t)b[i];
            addr[0] = (uint8_t)((addr[0] | 0x02) & 0xFE);
            addr[5] ^= 0x01;
        }
        fclose(f);
    }
    uint8_t rev[6];
    for (int i = 0; i < 6; i++) rev[i] = addr[5 - i];
    int st = hci_cmd(fd, 0xFC01, rev, 6, 1500);
    fprintf(stderr, "[miro-bt-attach] set BD_ADDR %02x:%02x:%02x:%02x:%02x:%02x st=%d\n",
            addr[0], addr[1], addr[2], addr[3], addr[4], addr[5], st);
}

int main(int argc, char **argv) {
    const char *tty = (argc > 1) ? argv[1] : DEFAULT_TTY;
    const char *hcd = (argc > 2) ? argv[2] : DEFAULT_HCD;

    setvbuf(stderr, NULL, _IOLBF, 0);
    fprintf(stderr, "[miro-bt-attach] starting tty=%s hcd=%s\n", tty, hcd);

    ensure_tty_node();
    power_cycle_bt();

    int fd = open(tty, O_RDWR | O_NOCTTY);
    if (fd < 0) {
        fprintf(stderr, "[miro-bt-attach] open %s failed: %s\n", tty, strerror(errno));
        return 1;
    }

    tcflush(fd, TCIOFLUSH);
    if (set_speed(fd, B115200) < 0) {
        fprintf(stderr, "[miro-bt-attach] set_speed 115200 failed: %s\n", strerror(errno));
        close(fd);
        return 1;
    }

    int st = hci_cmd(fd, 0x0C03, NULL, 0, 2000);
    if (st != 0) {
        fprintf(stderr, "[miro-bt-attach] initial HCI Reset failed st=%d, retrying power cycle\n", st);
        power_cycle_bt();
        tcflush(fd, TCIOFLUSH);
        st = hci_cmd(fd, 0x0C03, NULL, 0, 2000);
        if (st != 0) {
            fprintf(stderr, "[miro-bt-attach] HCI Reset retry failed st=%d\n", st);
            close(fd);
            return 1;
        }
    }
    fprintf(stderr, "[miro-bt-attach] initial HCI Reset OK\n");

    st = hci_cmd(fd, 0xFC2E, NULL, 0, 2000);
    fprintf(stderr, "[miro-bt-attach] Download Minidriver st=%d\n", st);
    if (st != 0) {
        close(fd);
        return 1;
    }
    usleep(50000);

    if (download_hcd(fd, hcd) != 0) {
        close(fd);
        return 1;
    }

    usleep(300000);
    tcflush(fd, TCIOFLUSH);
    if (set_speed(fd, B115200) < 0)
        fprintf(stderr, "[miro-bt-attach] warn: reset speed 115200 failed\n");

    st = hci_cmd(fd, 0x0C03, NULL, 0, 2500);
    fprintf(stderr, "[miro-bt-attach] post-HCD HCI Reset st=%d\n", st);
    if (st != 0) {
        close(fd);
        return 1;
    }

    /* Switch to 921600 baud (rock-solid on msm_serial_hs) */
    uint32_t baud = 921600;
    uint8_t bpar[6] = { 0x00, 0x00,
                        (uint8_t)(baud & 0xFF), (uint8_t)((baud >> 8) & 0xFF),
                        (uint8_t)((baud >> 16) & 0xFF), (uint8_t)((baud >> 24) & 0xFF) };
    st = hci_cmd(fd, 0xFC18, bpar, 6, 1500);
    if (st == 0) {
        usleep(50000);
        if (set_speed(fd, B921600) == 0) {
            fprintf(stderr, "[miro-bt-attach] switched UART to 921600 baud\n");
        }
    } else {
        fprintf(stderr, "[miro-bt-attach] baudrate change returned st=%d, staying at 115200\n", st);
    }

    set_bdaddr_from_wlan(fd);

    int ldisc = N_HCI;
    if (ioctl(fd, TIOCSETD, &ldisc) < 0) {
        fprintf(stderr, "[miro-bt-attach] TIOCSETD(N_HCI) failed: %s\n", strerror(errno));
        close(fd);
        return 1;
    }
    int proto = HCI_UART_H4;
    if (ioctl(fd, HCIUARTSETPROTO, proto) < 0) {
        fprintf(stderr, "[miro-bt-attach] HCIUARTSETPROTO(H4) failed: %s\n", strerror(errno));
        close(fd);
        return 1;
    }

    fprintf(stderr, "[miro-bt-attach] hci0 attached, sleeping\n");
    for (;;)
        pause();
}

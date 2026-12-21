#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

/* Exact ABI from include/linux/rmt_storage_client.h (Linux 3.4 MSM7x27a) */
#define RMT_STORAGE_OPEN              0
#define RMT_STORAGE_WRITE             1
#define RMT_STORAGE_CLOSE             2
#define RMT_STORAGE_SEND_USER_DATA    3
#define RMT_STORAGE_READ              4
#define RMT_STORAGE_NOOP              255

#define RMT_STORAGE_MAX_IOVEC_XFR_CNT 5
#define MAX_NUM_CLIENTS               10
#define MAX_RAMFS_TBL_ENTRIES         3
#define RAMFS_BLOCK_SIZE              512
#define MAX_PATH_NAME                 32

#define RMT_STORAGE_NO_ERROR          0
#define RMT_STORAGE_ERROR_DEVICE      5

struct rmt_storage_iovec_desc {
    uint32_t sector_addr;
    uint32_t data_phy_addr;
    uint32_t num_sector;
};

struct rmt_storage_event {
    uint32_t id;
    uint32_t sid;
    uint32_t handle;
    char path[MAX_PATH_NAME];
    struct rmt_storage_iovec_desc xfer_desc[RMT_STORAGE_MAX_IOVEC_XFR_CNT];
    uint32_t xfer_cnt;
    uint32_t usr_data;
};

struct rmt_storage_send_sts {
    uint32_t err_code;
    uint32_t data;
    uint32_t handle;
    uint32_t xfer_dir;
};

struct rmt_shrd_mem_param {
    uint32_t sid;
    uint32_t start;
    uint32_t size;
    void *base;
};

#define RMT_STORAGE_IOCTL_MAGIC (0xC2)
#define RMT_STORAGE_SHRD_MEM_PARAM _IOWR(RMT_STORAGE_IOCTL_MAGIC, 0, struct rmt_shrd_mem_param)
#define RMT_STORAGE_WAIT_FOR_REQ   _IOR(RMT_STORAGE_IOCTL_MAGIC, 1, struct rmt_storage_event)
#define RMT_STORAGE_SEND_STATUS    _IOW(RMT_STORAGE_IOCTL_MAGIC, 2, struct rmt_storage_send_sts)

struct part_entry {
    const char *path;
    uint8_t type;
    uint64_t start_lba;
    uint64_t num_sectors;
};

struct shrd_mem_cache {
    int used;
    uint32_t sid;
    uint32_t start;
    uint32_t size;
    uint8_t *virt;
};

struct client_slot {
    int open;
    uint32_t sid;
    uint32_t usr_data;
    int part_idx;
    int mem_idx;
};

static struct part_entry g_parts[3] = {
    { "/boot/modem_fs1", 0x4A, 0, 0 },
    { "/boot/modem_fs2", 0x4B, 0, 0 },
    { "/boot/modem_fsg", 0x58, 0, 0 },
};

static struct shrd_mem_cache g_mem[MAX_RAMFS_TBL_ENTRIES];
static struct client_slot g_clients[MAX_NUM_CLIENTS + 1];

static void log_msg(const char *fmt, ...) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    fprintf(stdout, "[%6ld.%03ld] ", (long)ts.tv_sec, ts.tv_nsec / 1000000L);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void record_part(uint8_t type, uint64_t start_lba, uint64_t sectors) {
    for (int i = 0; i < 3; i++) {
        if (g_parts[i].type == type) {
            g_parts[i].start_lba = start_lba;
            g_parts[i].num_sectors = sectors;
            log_msg("discovered %s type=0x%02x start_lba=%llu sectors=%llu",
                    g_parts[i].path, type,
                    (unsigned long long)start_lba,
                    (unsigned long long)sectors);
        }
    }
}

static int parse_mbr(int mmc_fd) {
    uint8_t sec[512];
    if (pread(mmc_fd, sec, 512, 0) != 512) {
        log_msg("ERROR: pread MBR failed: %s", strerror(errno));
        return -1;
    }
    if (sec[510] != 0x55 || sec[511] != 0xAA) {
        log_msg("ERROR: invalid MBR signature 0x%02x%02x", sec[510], sec[511]);
        return -1;
    }

    uint64_t ext_base = 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t *e = sec + 446 + i * 16;
        uint8_t ptype = e[4];
        uint32_t pstart = le32(e + 8);
        uint32_t psize = le32(e + 12);
        if (ptype == 0 || psize == 0)
            continue;
        if (ptype == 0x05 || ptype == 0x0F || ptype == 0x85) {
            ext_base = pstart;
        } else {
            record_part(ptype, pstart, psize);
        }
    }

    if (ext_base) {
        uint64_t cur_ebr = ext_base;
        for (int depth = 0; depth < 64 && cur_ebr != 0; depth++) {
            if (pread(mmc_fd, sec, 512, (off_t)(cur_ebr * 512ULL)) != 512) {
                log_msg("ERROR: pread EBR lba=%llu failed: %s",
                        (unsigned long long)cur_ebr, strerror(errno));
                break;
            }
            if (sec[510] != 0x55 || sec[511] != 0xAA)
                break;

            const uint8_t *e0 = sec + 446;
            uint8_t t0 = e0[4];
            uint32_t s0 = le32(e0 + 8);
            uint32_t n0 = le32(e0 + 12);
            if (t0 != 0 && n0 != 0)
                record_part(t0, cur_ebr + s0, n0);

            const uint8_t *e1 = sec + 446 + 16;
            uint8_t t1 = e1[4];
            uint32_t s1 = le32(e1 + 8);
            uint32_t n1 = le32(e1 + 12);
            if ((t1 == 0x05 || t1 == 0x0F || t1 == 0x85) && n1 != 0)
                cur_ebr = ext_base + s1;
            else
                break;
        }
    }

    int found = 0;
    for (int i = 0; i < 3; i++) {
        if (g_parts[i].num_sectors > 0)
            found++;
    }
    return found > 0 ? 0 : -1;
}

static int find_part_by_path(const char *path) {
    for (int i = 0; i < 3; i++) {
        if (g_parts[i].num_sectors > 0 && strncmp(path, g_parts[i].path, MAX_PATH_NAME) == 0)
            return i;
    }
    return -1;
}

static int get_or_map_shrd_mem(int rmt_fd, uint32_t sid) {
    for (int i = 0; i < MAX_RAMFS_TBL_ENTRIES; i++) {
        if (g_mem[i].used && g_mem[i].sid == sid)
            return i;
    }
    int slot = -1;
    for (int i = 0; i < MAX_RAMFS_TBL_ENTRIES; i++) {
        if (!g_mem[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        log_msg("ERROR: no free shrd_mem slots for sid=0x%08x", sid);
        return -1;
    }

    struct rmt_shrd_mem_param param;
    memset(&param, 0, sizeof(param));
    param.sid = sid;
    if (ioctl(rmt_fd, RMT_STORAGE_SHRD_MEM_PARAM, &param) < 0) {
        log_msg("ERROR: SHRD_MEM_PARAM sid=0x%08x failed: %s", sid, strerror(errno));
        return -1;
    }
    if (param.size == 0 || (param.start & 0xFFFU) != 0) {
        log_msg("ERROR: invalid shrd_mem sid=0x%08x start=0x%08x size=0x%08x",
                sid, param.start, param.size);
        return -1;
    }
    void *virt = mmap(NULL, param.size, PROT_READ | PROT_WRITE, MAP_SHARED,
                      rmt_fd, (off_t)(unsigned long)param.start);
    if (virt == MAP_FAILED) {
        log_msg("ERROR: mmap sid=0x%08x start=0x%08x size=0x%08x failed: %s",
                sid, param.start, param.size, strerror(errno));
        return -1;
    }

    g_mem[slot].used = 1;
    g_mem[slot].sid = sid;
    g_mem[slot].start = param.start;
    g_mem[slot].size = param.size;
    g_mem[slot].virt = (uint8_t *)virt;
    log_msg("mapped shrd_mem slot=%d sid=0x%08x phys=0x%08x size=0x%08x virt=%p",
            slot, sid, param.start, param.size, virt);
    return slot;
}

static int do_xfer(int mmc_fd, const struct client_slot *c,
                   const struct rmt_storage_event *ev, int is_write) {
    const struct part_entry *p = &g_parts[c->part_idx];
    const struct shrd_mem_cache *m = &g_mem[c->mem_idx];
    if (ev->xfer_cnt > RMT_STORAGE_MAX_IOVEC_XFR_CNT) {
        log_msg("ERROR: invalid xfer_cnt=%u", ev->xfer_cnt);
        return -1;
    }

    uint64_t total_bytes = 0;
    for (uint32_t i = 0; i < ev->xfer_cnt; i++) {
        const struct rmt_storage_iovec_desc *x = &ev->xfer_desc[i];
        uint64_t nbytes = (uint64_t)x->num_sector * RAMFS_BLOCK_SIZE;
        if (x->data_phy_addr < m->start ||
            (uint64_t)(x->data_phy_addr - m->start) + nbytes > m->size) {
            log_msg("ERROR: iovec[%u] phy=0x%08x n=%u out of shrd_mem [0x%08x,+0x%x]",
                    i, x->data_phy_addr, x->num_sector, m->start, m->size);
            return -1;
        }
        if ((uint64_t)x->sector_addr + x->num_sector > p->num_sectors) {
            log_msg("ERROR: iovec[%u] sec=%u+%u exceeds %s (%llu)",
                    i, x->sector_addr, x->num_sector, p->path,
                    (unsigned long long)p->num_sectors);
            return -1;
        }
        uint8_t *buf = m->virt + (x->data_phy_addr - m->start);
        off_t off = (off_t)((p->start_lba + (uint64_t)x->sector_addr) * RAMFS_BLOCK_SIZE);
        uint64_t done = 0;
        while (done < nbytes) {
            ssize_t r = is_write
                ? pwrite(mmc_fd, buf + done, (size_t)(nbytes - done), off + (off_t)done)
                : pread(mmc_fd, buf + done, (size_t)(nbytes - done), off + (off_t)done);
            if (r < 0) {
                if (errno == EINTR)
                    continue;
                log_msg("ERROR: %s %s off=%lld failed: %s",
                        is_write ? "pwrite" : "pread", p->path,
                        (long long)(off + (off_t)done), strerror(errno));
                return -1;
            }
            if (r == 0) {
                log_msg("ERROR: unexpected EOF on %s", p->path);
                return -1;
            }
            done += (uint64_t)r;
        }
        total_bytes += done;
    }

    if (is_write && fsync(mmc_fd) < 0) {
        log_msg("WARNING: fsync failed: %s", strerror(errno));
    }
    log_msg("%s handle=%u %s cnt=%u bytes=%llu",
            is_write ? "WRITE" : "READ", ev->handle, p->path,
            ev->xfer_cnt, (unsigned long long)total_bytes);
    return 0;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    log_msg("miro-rmt-storage starting pid=%d", (int)getpid());

    int rmt_fd = open("/dev/rmt_storage", O_RDWR);
    if (rmt_fd < 0) {
        log_msg("FATAL: open /dev/rmt_storage failed: %s", strerror(errno));
        return 1;
    }
    int mmc_fd = open("/dev/mmcblk0", O_RDWR | O_SYNC);
    if (mmc_fd < 0) {
        log_msg("FATAL: open /dev/mmcblk0 failed: %s", strerror(errno));
        close(rmt_fd);
        return 1;
    }

    if (parse_mbr(mmc_fd) < 0) {
        log_msg("FATAL: no modem partitions found on /dev/mmcblk0");
        close(mmc_fd);
        close(rmt_fd);
        return 1;
    }

    log_msg("ready, entering WAIT_FOR_REQ loop");
    for (;;) {
        struct rmt_storage_event ev;
        memset(&ev, 0, sizeof(ev));
        if (ioctl(rmt_fd, RMT_STORAGE_WAIT_FOR_REQ, &ev) < 0) {
            if (errno == EINTR)
                continue;
            log_msg("ERROR: WAIT_FOR_REQ failed: %s", strerror(errno));
            sleep(1);
            continue;
        }

        if (ev.id == RMT_STORAGE_NOOP)
            continue;

        switch (ev.id) {
        case RMT_STORAGE_OPEN: {
            ev.path[MAX_PATH_NAME - 1] = '\0';
            if (ev.handle == 0 || ev.handle > MAX_NUM_CLIENTS) {
                log_msg("ERROR: OPEN bad handle=%u path=%s", ev.handle, ev.path);
                break;
            }
            int pidx = find_part_by_path(ev.path);
            if (pidx < 0) {
                log_msg("ERROR: OPEN unknown path=%s handle=%u sid=0x%08x",
                        ev.path, ev.handle, ev.sid);
                break;
            }
            int midx = get_or_map_shrd_mem(rmt_fd, ev.sid);
            if (midx < 0) {
                log_msg("ERROR: OPEN failed to map shrd_mem sid=0x%08x", ev.sid);
                break;
            }
            g_clients[ev.handle].open = 1;
            g_clients[ev.handle].sid = ev.sid;
            g_clients[ev.handle].usr_data = 0;
            g_clients[ev.handle].part_idx = pidx;
            g_clients[ev.handle].mem_idx = midx;
            log_msg("OPEN handle=%u path=%s sid=0x%08x", ev.handle, ev.path, ev.sid);
            break;
        }
        case RMT_STORAGE_SEND_USER_DATA:
            if (ev.handle >= 1 && ev.handle <= MAX_NUM_CLIENTS && g_clients[ev.handle].open) {
                g_clients[ev.handle].usr_data = ev.usr_data;
                log_msg("USER_DATA handle=%u data=0x%08x", ev.handle, ev.usr_data);
            } else {
                log_msg("WARNING: USER_DATA for closed handle=%u", ev.handle);
            }
            break;

        case RMT_STORAGE_WRITE:
        case RMT_STORAGE_READ: {
            int is_write = (ev.id == RMT_STORAGE_WRITE);
            int err = RMT_STORAGE_ERROR_DEVICE;
            uint32_t udata = 0;
            if (ev.handle >= 1 && ev.handle <= MAX_NUM_CLIENTS && g_clients[ev.handle].open) {
                udata = g_clients[ev.handle].usr_data;
                if (do_xfer(mmc_fd, &g_clients[ev.handle], &ev, is_write) == 0)
                    err = RMT_STORAGE_NO_ERROR;
            } else {
                log_msg("ERROR: %s for closed handle=%u", is_write ? "WRITE" : "READ", ev.handle);
            }
            struct rmt_storage_send_sts sts;
            memset(&sts, 0, sizeof(sts));
            sts.err_code = (uint32_t)err;
            sts.data = udata;
            sts.handle = ev.handle;
            sts.xfer_dir = ev.id;
            int rc = ioctl(rmt_fd, RMT_STORAGE_SEND_STATUS, &sts);
            log_msg("SEND_STATUS handle=%u dir=%u err=%d data=0x%08x rc=%d%s%s",
                    sts.handle, sts.xfer_dir, err, sts.data, rc,
                    rc < 0 ? " errno=" : "",
                    rc < 0 ? strerror(errno) : "");
            break;
        }
        case RMT_STORAGE_CLOSE:
            if (ev.handle >= 1 && ev.handle <= MAX_NUM_CLIENTS) {
                g_clients[ev.handle].open = 0;
                log_msg("CLOSE handle=%u", ev.handle);
            }
            break;

        default:
            log_msg("WARNING: unknown event id=%u handle=%u", ev.id, ev.handle);
            break;
        }
    }
}

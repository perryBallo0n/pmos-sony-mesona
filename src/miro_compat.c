#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef AT_STATX_FORCE_SYNC
#define AT_STATX_FORCE_SYNC 0x2000
#endif
#ifndef AT_STATX_DONT_SYNC
#define AT_STATX_DONT_SYNC 0x4000
#endif

static ssize_t read_urandom(void *buf, size_t len) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = read(fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        if (n == 0) {
            close(fd);
            errno = EIO;
            return -1;
        }
        done += (size_t)n;
    }
    close(fd);
    return (ssize_t)done;
}

ssize_t getrandom(void *buf, size_t buflen, unsigned int flags) {
    static ssize_t (*real_getrandom)(void *, size_t, unsigned int) = NULL;
    if (!real_getrandom) {
        real_getrandom = dlsym(RTLD_NEXT, "getrandom");
    }
    if (real_getrandom) {
        ssize_t r = real_getrandom(buf, buflen, flags);
        if (!(r == -1 && errno == ENOSYS)) return r;
    }
    return read_urandom(buf, buflen);
}

int getentropy(void *buf, size_t buflen) {
    if (buflen > 256) {
        errno = EIO;
        return -1;
    }
    static int (*real_getentropy)(void *, size_t) = NULL;
    if (!real_getentropy) {
        real_getentropy = dlsym(RTLD_NEXT, "getentropy");
    }
    if (real_getentropy) {
        int r = real_getentropy(buf, buflen);
        if (!(r == -1 && errno == ENOSYS)) return r;
    }
    ssize_t n = read_urandom(buf, buflen);
    return (n == (ssize_t)buflen) ? 0 : -1;
}

int statx(int dirfd, const char *restrict pathname, int flags, unsigned int mask, struct statx *restrict statxbuf) {
    static int (*real_statx)(int, const char *restrict, int, unsigned int, struct statx *restrict) = NULL;
    if (!real_statx) {
        real_statx = dlsym(RTLD_NEXT, "statx");
    }
    if (!real_statx) {
        errno = ENOSYS;
        return -1;
    }
    int clean_flags = flags & ~(AT_STATX_DONT_SYNC | AT_STATX_FORCE_SYNC);
    return real_statx(dirfd, pathname, clean_flags, mask, statxbuf);
}

int faccessat(int dirfd, const char *pathname, int mode, int flags) {
    static int (*real_faccessat)(int, const char *, int, int) = NULL;
    if (!real_faccessat) {
        real_faccessat = dlsym(RTLD_NEXT, "faccessat");
    }
    if (!real_faccessat) {
        errno = ENOSYS;
        return -1;
    }
    int r = real_faccessat(dirfd, pathname, mode, flags);
    if (r == -1 && errno == EINVAL && (flags & AT_SYMLINK_NOFOLLOW)) {
        if (mode == F_OK) {
            struct stat st;
            return fstatat(dirfd, pathname, &st, AT_SYMLINK_NOFOLLOW);
        }
        return real_faccessat(dirfd, pathname, mode, flags & ~AT_SYMLINK_NOFOLLOW);
    }
    return r;
}

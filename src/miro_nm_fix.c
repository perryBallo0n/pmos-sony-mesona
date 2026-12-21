#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>

#ifndef AF_NETLINK
#define AF_NETLINK 16
#endif
#ifndef NETLINK_ROUTE
#define NETLINK_ROUTE 0
#endif
#ifndef NLM_F_DUMP
#define NLM_F_DUMP 0x300
#endif

#define RTM_NEWLINK  16
#define RTM_DELLINK  17
#define RTM_SETLINK  19
#define RTM_NEWADDR  20
#define RTM_DELADDR  21
#define RTM_NEWROUTE 24
#define RTM_DELROUTE 25

struct nlmsghdr {
    uint32_t nlmsg_len;
    uint16_t nlmsg_type;
    uint16_t nlmsg_flags;
    uint32_t nlmsg_seq;
    uint32_t nlmsg_pid;
};

struct rtattr {
    unsigned short rta_len;
    unsigned short rta_type;
};

struct ifaddrmsg {
    uint8_t  ifa_family;
    uint8_t  ifa_prefixlen;
    uint8_t  ifa_flags;
    uint8_t  ifa_scope;
    uint32_t ifa_index;
};

struct rtmsg {
    uint8_t  rtm_family;
    uint8_t  rtm_dst_len;
    uint8_t  rtm_src_len;
    uint8_t  rtm_tos;
    uint8_t  rtm_table;
    uint8_t  rtm_protocol;
    uint8_t  rtm_scope;
    uint8_t  rtm_type;
    uint32_t rtm_flags;
};

struct ifinfomsg {
    uint8_t  ifi_family;
    uint8_t  __ifi_pad;
    uint16_t ifi_type;
    int32_t  ifi_index;
    uint32_t ifi_flags;
    uint32_t ifi_change;
};

#define NLMSG_ALIGNTO     4U
#define NLMSG_ALIGN(len)  (((len) + NLMSG_ALIGNTO - 1) & ~(NLMSG_ALIGNTO - 1))
#define NLMSG_HDRLEN      ((int)NLMSG_ALIGN(sizeof(struct nlmsghdr)))
#define NLMSG_LENGTH(len) ((len) + NLMSG_HDRLEN)
#define NLMSG_DATA(nlh)   ((void *)(((char *)(nlh)) + NLMSG_HDRLEN))

#define RTA_ALIGNTO       4U
#define RTA_ALIGN(len)    (((len) + RTA_ALIGNTO - 1) & ~(RTA_ALIGNTO - 1))
#define RTA_LENGTH(len)   (RTA_ALIGN(sizeof(struct rtattr)) + (len))
#define RTA_DATA(rta)     ((void *)(((char *)(rta)) + RTA_LENGTH(0)))
#define RTA_PAYLOAD(rta)  ((int)((rta)->rta_len) - (int)RTA_LENGTH(0))

#ifndef AT_STATX_FORCE_SYNC
#define AT_STATX_FORCE_SYNC 0x2000
#endif
#ifndef AT_STATX_DONT_SYNC
#define AT_STATX_DONT_SYNC 0x4000
#endif

#define MIRO_IFA_MAX  7
#define MIRO_RTA_MAX  16
#define MIRO_IFLA_MAX 29

#ifndef SO_DOMAIN
#define SO_DOMAIN 39
#endif
#ifndef SO_PROTOCOL
#define SO_PROTOCOL 38
#endif

static int is_rtnl_fd(int fd) {
    if (fd < 0) return 0;
    int saved = errno;
    int dom = -1, proto = -1;
    socklen_t len = sizeof(dom);
    if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &dom, &len) != 0 || dom != AF_NETLINK) {
        errno = saved;
        return 0;
    }
    len = sizeof(proto);
    if (getsockopt(fd, SOL_SOCKET, SO_PROTOCOL, &proto, &len) != 0 || proto != NETLINK_ROUTE) {
        errno = saved;
        return 0;
    }
    errno = saved;
    return 1;
}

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

int sd_uid_get_sessions(uid_t uid, int require_active, char ***sessions) {
    static int (*real_fn)(uid_t, int, char ***) = NULL;
    if (!real_fn) {
        real_fn = dlsym(RTLD_NEXT, "sd_uid_get_sessions");
    }
    if (real_fn) {
        int r = real_fn(uid, require_active, sessions);
        if (r > 0) return r;
    }
    if (uid == 10000 || uid == 0) {
        if (sessions) {
            char **arr = (char **)malloc(2 * sizeof(char *));
            if (!arr) return -ENOMEM;
            arr[0] = strdup("c1");
            if (!arr[0]) {
                free(arr);
                return -ENOMEM;
            }
            arr[1] = NULL;
            *sessions = arr;
        }
        return 1;
    }
    return 0;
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

/* is_rtnl_fd now queries SO_DOMAIN/SO_PROTOCOL directly */

static size_t sanitize_rtnl_buf(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, int *modified) {
    size_t in_pos = 0;
    size_t out_pos = 0;
    *modified = 0;

    while (in_pos + NLMSG_HDRLEN <= in_len) {
        const struct nlmsghdr *nlh = (const struct nlmsghdr *)(in + in_pos);
        uint32_t mlen = nlh->nlmsg_len;
        if (mlen < NLMSG_HDRLEN || in_pos + mlen > in_len) {
            /* Copy remainder verbatim */
            size_t rem = in_len - in_pos;
            if (out_pos + rem <= out_cap) {
                memcpy(out + out_pos, in + in_pos, rem);
                out_pos += rem;
            }
            break;
        }
        size_t aligned_mlen = NLMSG_ALIGN(mlen);
        if (in_pos + aligned_mlen > in_len) {
            aligned_mlen = in_len - in_pos;
        }

        size_t min_len = 0;
        unsigned max_rta = 0;
        switch (nlh->nlmsg_type) {
            case RTM_NEWADDR:
            case RTM_DELADDR:
                min_len = NLMSG_LENGTH(sizeof(struct ifaddrmsg));
                max_rta = MIRO_IFA_MAX;
                break;
            case RTM_NEWROUTE:
            case RTM_DELROUTE:
                min_len = NLMSG_LENGTH(sizeof(struct rtmsg));
                max_rta = MIRO_RTA_MAX;
                break;
            case RTM_NEWLINK:
            case RTM_DELLINK:
            case RTM_SETLINK:
                min_len = NLMSG_LENGTH(sizeof(struct ifinfomsg));
                max_rta = MIRO_IFLA_MAX;
                break;
            default:
                break;
        }

        if (max_rta == 0 || mlen <= NLMSG_ALIGN(min_len)) {
            if (out_pos + aligned_mlen <= out_cap) {
                memcpy(out + out_pos, in + in_pos, aligned_mlen);
                out_pos += aligned_mlen;
            }
            in_pos += aligned_mlen;
            continue;
        }

        size_t hdr_len = NLMSG_ALIGN(min_len);
        if (out_pos + hdr_len > out_cap) {
            *modified = 0;
            return 0;
        }

        uint8_t *msg_out = out + out_pos;
        memcpy(msg_out, in + in_pos, hdr_len);
        struct nlmsghdr *out_nlh = (struct nlmsghdr *)msg_out;
        size_t cur_len = hdr_len;

        size_t attr_off = hdr_len;
        while (attr_off + sizeof(struct rtattr) <= mlen) {
            const struct rtattr *attr = (const struct rtattr *)(in + in_pos + attr_off);
            size_t rlen = attr->rta_len;
            if (rlen < sizeof(struct rtattr) || attr_off + rlen > mlen) {
                break;
            }
            size_t aligned_rlen = RTA_ALIGN(rlen);
            if (attr_off + aligned_rlen > mlen) {
                aligned_rlen = mlen - attr_off;
            }

            unsigned flavor = attr->rta_type;
            if (nlh->nlmsg_type == RTM_NEWADDR && flavor == 8) {
                if (RTA_PAYLOAD(attr) >= 4) {
                    struct ifaddrmsg *out_ifm = (struct ifaddrmsg *)NLMSG_DATA(out_nlh);
                    uint32_t ext_flags = 0;
                    memcpy(&ext_flags, RTA_DATA(attr), sizeof(ext_flags));
                    out_ifm->ifa_flags = (uint8_t)(ext_flags & 0xFF);
                }
                *modified = 1;
            } else if (flavor == 0 || flavor <= max_rta) {
                if (out_pos + cur_len + aligned_rlen <= out_cap) {
                    memcpy(msg_out + cur_len, attr, aligned_rlen);
                    cur_len += aligned_rlen;
                }
            } else {
                *modified = 1;
            }
            attr_off += aligned_rlen;
        }

        out_nlh->nlmsg_len = (uint32_t)cur_len;
        size_t aligned_cur = NLMSG_ALIGN(cur_len);
        if (aligned_cur > cur_len && out_pos + aligned_cur <= out_cap) {
            memset(msg_out + cur_len, 0, aligned_cur - cur_len);
        }
        out_pos += aligned_cur;
        in_pos += aligned_mlen;
    }

    return out_pos;
}

ssize_t sendmsg(int fd, const struct msghdr *msg, int flags) {
    static ssize_t (*real_sendmsg)(int, const struct msghdr *, int) = NULL;
    if (!real_sendmsg) {
        real_sendmsg = dlsym(RTLD_NEXT, "sendmsg");
    }
    if (!real_sendmsg) {
        errno = ENOSYS;
        return -1;
    }
    if (!is_rtnl_fd(fd) || !msg || msg->msg_iovlen == 0) {
        return real_sendmsg(fd, msg, flags);
    }

    size_t orig_len = 0;
    for (size_t i = 0; i < (size_t)msg->msg_iovlen; i++) {
        orig_len += msg->msg_iov[i].iov_len;
    }
    if (orig_len < NLMSG_HDRLEN || orig_len > 65536) {
        return real_sendmsg(fd, msg, flags);
    }

    uint8_t *in_buf = (uint8_t *)malloc(orig_len);
    uint8_t *out_buf = (uint8_t *)malloc(orig_len + 64);
    if (!in_buf || !out_buf) {
        free(in_buf);
        free(out_buf);
        return real_sendmsg(fd, msg, flags);
    }

    size_t pos = 0;
    for (size_t i = 0; i < (size_t)msg->msg_iovlen; i++) {
        if (msg->msg_iov[i].iov_len > 0) {
            memcpy(in_buf + pos, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
            pos += msg->msg_iov[i].iov_len;
        }
    }

    int modified = 0;
    size_t out_len = sanitize_rtnl_buf(in_buf, orig_len, out_buf, orig_len + 64, &modified);
    free(in_buf);

    if (!modified || out_len == 0) {
        free(out_buf);
        return real_sendmsg(fd, msg, flags);
    }

    struct iovec iov;
    iov.iov_base = out_buf;
    iov.iov_len = out_len;
    struct msghdr new_msg = *msg;
    new_msg.msg_iov = &iov;
    new_msg.msg_iovlen = 1;

    ssize_t r = real_sendmsg(fd, &new_msg, flags);
    int saved = errno;
    free(out_buf);
    errno = saved;
    if (r == (ssize_t)out_len) {
        return (ssize_t)orig_len;
    }
    return r;
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *dest_addr, socklen_t addrlen) {
    static ssize_t (*real_sendto)(int, const void *, size_t, int, const struct sockaddr *, socklen_t) = NULL;
    if (!real_sendto) {
        real_sendto = dlsym(RTLD_NEXT, "sendto");
    }
    if (!real_sendto) {
        errno = ENOSYS;
        return -1;
    }
    if (!is_rtnl_fd(fd) || !buf || len < NLMSG_HDRLEN || len > 65536) {
        return real_sendto(fd, buf, len, flags, dest_addr, addrlen);
    }

    uint8_t *out_buf = (uint8_t *)malloc(len + 64);
    if (!out_buf) {
        return real_sendto(fd, buf, len, flags, dest_addr, addrlen);
    }

    int modified = 0;
    size_t out_len = sanitize_rtnl_buf((const uint8_t *)buf, len, out_buf, len + 64, &modified);
    if (!modified || out_len == 0) {
        free(out_buf);
        return real_sendto(fd, buf, len, flags, dest_addr, addrlen);
    }

    ssize_t r = real_sendto(fd, out_buf, out_len, flags, dest_addr, addrlen);
    int saved = errno;
    free(out_buf);
    errno = saved;
    if (r == (ssize_t)out_len) {
        return (ssize_t)len;
    }
    return r;
}

ssize_t send(int fd, const void *buf, size_t len, int flags) {
    static ssize_t (*real_send)(int, const void *, size_t, int) = NULL;
    if (!real_send) {
        real_send = dlsym(RTLD_NEXT, "send");
    }
    if (!real_send) {
        errno = ENOSYS;
        return -1;
    }
    if (!is_rtnl_fd(fd) || !buf || len < NLMSG_HDRLEN || len > 65536) {
        return real_send(fd, buf, len, flags);
    }

    uint8_t *out_buf = (uint8_t *)malloc(len + 64);
    if (!out_buf) {
        return real_send(fd, buf, len, flags);
    }

    int modified = 0;
    size_t out_len = sanitize_rtnl_buf((const uint8_t *)buf, len, out_buf, len + 64, &modified);
    if (!modified || out_len == 0) {
        free(out_buf);
        return real_send(fd, buf, len, flags);
    }

    ssize_t r = real_send(fd, out_buf, out_len, flags);
    int saved = errno;
    free(out_buf);
    errno = saved;
    if (r == (ssize_t)out_len) {
        return (ssize_t)len;
    }
    return r;
}

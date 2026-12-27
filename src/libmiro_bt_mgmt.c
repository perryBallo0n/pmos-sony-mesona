#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif

#define V1_HCI_CHANNEL_CONTROL 3
#define K_HCI_CHANNEL_CONTROL  1
#define MGMT_INDEX_NONE        0xFFFF

/* MGMT settings bits (BlueZ 5 v1.x) */
#define MGMT_SETTING_POWERED          0x00000001U
#define MGMT_SETTING_CONNECTABLE      0x00000002U
#define MGMT_SETTING_DISCOVERABLE     0x00000008U
#define MGMT_SETTING_BONDABLE         0x00000010U
#define MGMT_SETTING_SSP              0x00000040U
#define MGMT_SETTING_BREDR            0x00000080U
#define SUPPORTED_SETTINGS            (MGMT_SETTING_POWERED | MGMT_SETTING_CONNECTABLE | \
                                       MGMT_SETTING_DISCOVERABLE | MGMT_SETTING_BONDABLE | \
                                       MGMT_SETTING_SSP | MGMT_SETTING_BREDR)

#define MGMT_STATUS_SUCCESS           0x00
#define MGMT_STATUS_UNKNOWN_COMMAND   0x01
#define MGMT_STATUS_INVALID_PARAMS    0x0D
#define MGMT_STATUS_NOT_SUPPORTED     0x0C

#define MGMT_MAX_NAME_LENGTH 249
#define MGMT_SHORT_NAME_LEN  11
#define MAX_ADAPTERS         4

struct sockaddr_hci {
    sa_family_t    hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

struct mgmt_hdr {
    uint16_t opcode;
    uint16_t index;
    uint16_t len;
} __attribute__((packed));

struct k_mgmt_rp_read_info {
    uint8_t  type;
    uint8_t  powered;
    uint8_t  connectable;
    uint8_t  discoverable;
    uint8_t  pairable;
    uint8_t  sec_mode;
    uint8_t  bdaddr[6];
    uint8_t  dev_class[3];
    uint8_t  features[8];
    uint16_t manufacturer;
    uint8_t  hci_ver;
    uint16_t hci_rev;
    uint8_t  name[MGMT_MAX_NAME_LENGTH];
} __attribute__((packed));

struct v1_mgmt_rp_read_info {
    uint8_t  bdaddr[6];
    uint8_t  version;
    uint16_t manufacturer;
    uint32_t supported_settings;
    uint32_t current_settings;
    uint8_t  dev_class[3];
    uint8_t  name[MGMT_MAX_NAME_LENGTH];
    uint8_t  short_name[MGMT_SHORT_NAME_LEN];
} __attribute__((packed));

struct v1_link_key_info {
    uint8_t bdaddr[6];
    uint8_t addr_type;
    uint8_t key_type;
    uint8_t val[16];
    uint8_t pin_len;
} __attribute__((packed));

struct k_key_info {
    uint8_t bdaddr[6];
    uint8_t addr_type;
    uint8_t key_type;
    uint8_t val[16];
    uint8_t pin_len;
    uint8_t auth;
    uint8_t dlen;
    uint8_t data[10];
} __attribute__((packed));

struct k_ev_device_found {
    uint8_t bdaddr[6];
    uint8_t dev_class[3];
    int8_t  rssi;
    uint8_t le;
    uint8_t type;
    uint8_t eir[240];
} __attribute__((packed));

struct adapter_state {
    uint32_t current_settings;
    uint8_t  dev_class[3];
    uint8_t  short_name[MGMT_SHORT_NAME_LEN];
    uint8_t  last_disc_type;
    uint16_t last_disc_op;
};

struct bridge_ctx {
    int kfd;
    int ufd;
    struct adapter_state ad[MAX_ADAPTERS];
    uint8_t rx_buf[4096];
    uint8_t tmp_buf[4096];
    uint8_t tx_buf[4096];
};

static FILE *g_trace = NULL;
static int g_trace_init = 0;

static void bt_trace(const char *fmt, ...) {
    if (!g_trace_init) {
        g_trace_init = 1;
        if (getenv("MIRO_BT_TRACE")) {
            g_trace = fopen("/tmp/bt-mgmt.log", "a");
            if (g_trace) setvbuf(g_trace, NULL, _IOLBF, 0);
        }
    }
    if (!g_trace) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_trace, fmt, ap);
    va_end(ap);
}

static inline uint16_t get_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static inline void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static struct adapter_state *get_ad(struct bridge_ctx *ctx, uint16_t idx) {
    if (idx < MAX_ADAPTERS)
        return &ctx->ad[idx];
    return &ctx->ad[0];
}

static void send_pkt(struct bridge_ctx *ctx, int fd, uint16_t opcode, uint16_t index, const void *payload, uint16_t len) {
    uint8_t *buf = ctx->tx_buf;
    if (sizeof(struct mgmt_hdr) + len > sizeof(ctx->tx_buf))
        return;
    put_le16(buf + 0, opcode);
    put_le16(buf + 2, index);
    put_le16(buf + 4, len);
    if (len > 0 && payload)
        memcpy(buf + 6, payload, len);
    ssize_t sr = send(fd, buf, 6 + len, MSG_NOSIGNAL);
    if (sr < 0)
        fprintf(stderr, "[bt-mgmt] send(fd=%d op=0x%04x idx=%u len=%u) err=%d\n", fd, opcode, index, len, errno);
}

static void send_v1_cmd_complete(struct bridge_ctx *ctx, uint16_t index, uint16_t v1_op, uint8_t status,
                                 const void *data, uint16_t dlen) {
    uint8_t *p = ctx->tmp_buf;
    if (3u + (size_t)dlen > sizeof(ctx->tmp_buf))
        return;
    put_le16(p + 0, v1_op);
    p[2] = status;
    if (dlen > 0 && data)
        memcpy(p + 3, data, dlen);
    send_pkt(ctx, ctx->ufd, 0x0001 /* MGMT_EV_CMD_COMPLETE */, index, p, (uint16_t)(3 + dlen));
}

static void send_v1_cmd_status(struct bridge_ctx *ctx, uint16_t index, uint16_t v1_op, uint8_t status) {
    uint8_t p[3];
    put_le16(p + 0, v1_op);
    p[2] = status;
    send_pkt(ctx, ctx->ufd, 0x0002 /* MGMT_EV_CMD_STATUS */, index, p, 3);
}

static void send_v1_settings(struct bridge_ctx *ctx, uint16_t index, uint16_t v1_op, uint32_t settings) {
    uint8_t s[4];
    put_le32(s, settings);
    send_v1_cmd_complete(ctx, index, v1_op, MGMT_STATUS_SUCCESS, s, 4);
}

static void send_v1_new_settings_ev(struct bridge_ctx *ctx, uint16_t index, uint32_t settings) {
    uint8_t s[4];
    put_le32(s, settings);
    send_pkt(ctx, ctx->ufd, 0x0006 /* MGMT_EV_NEW_SETTINGS */, index, s, 4);
}

static void update_setting_bit(struct adapter_state *st, uint32_t bit, uint8_t val) {
    if (val)
        st->current_settings |= bit;
    else
        st->current_settings &= ~bit;
}

static uint8_t k_errno_to_mgmt_status(uint8_t kst) {
    switch (kst) {
    case 0:   return MGMT_STATUS_SUCCESS;
    case 1:   return 0x05; /* EPERM -> Rejected */
    case 13:  return 0x14; /* EACCES -> Permission Denied */
    case 16:  return 0x0A; /* EBUSY -> Busy */
    case 19:  return 0x11; /* ENODEV -> Invalid Index */
    case 22:  return 0x0D; /* EINVAL -> Invalid Parameters */
    case 100: return 0x0F; /* ENETDOWN -> Not Powered */
    case 114: return 0x0A; /* EALREADY -> Busy */
    default:  return 0x03; /* Failed */
    }
}

static uint16_t k_op_to_v1_op(uint16_t kop) {
    switch (kop) {
    case 0x0001: return 0x0001; /* READ_VERSION */
    case 0x0003: return 0x0003; /* READ_INDEX_LIST */
    case 0x0004: return 0x0004; /* READ_INFO */
    case 0x0005: return 0x0005; /* SET_POWERED */
    case 0x0006: return 0x0006; /* SET_DISCOVERABLE */
    case 0x0007: return 0x0007; /* SET_CONNECTABLE */
    case 0x0008: return 0x0009; /* SET_PAIRABLE -> SET_BONDABLE */
    case 0x0009: return 0x0010; /* ADD_UUID */
    case 0x000A: return 0x0011; /* REMOVE_UUID */
    case 0x000B: return 0x000E; /* SET_DEV_CLASS */
    case 0x000D: return 0x0012; /* LOAD_KEYS -> LOAD_LINK_KEYS */
    case 0x000E: return 0x001B; /* REMOVE_KEY -> UNPAIR_DEVICE */
    case 0x000F: return 0x0014; /* DISCONNECT */
    case 0x0010: return 0x0015; /* GET_CONNECTIONS */
    case 0x0011: return 0x0016; /* PIN_CODE_REPLY */
    case 0x0012: return 0x0017; /* PIN_CODE_NEG_REPLY */
    case 0x0013: return 0x0018; /* SET_IO_CAPABILITY */
    case 0x0014: return 0x0019; /* PAIR_DEVICE */
    case 0x0015: return 0x001C; /* USER_CONFIRM_REPLY */
    case 0x0016: return 0x001D; /* USER_CONFIRM_NEG_REPLY */
    case 0x0017: return 0x000F; /* SET_LOCAL_NAME */
    case 0x001B: return 0x0023; /* START_DISCOVERY */
    case 0x001C: return 0x0024; /* STOP_DISCOVERY */
    case 0x001D: return 0x001E; /* USER_PASSKEY_REPLY */
    default:     return kop;
    }
}

static void handle_from_user(struct bridge_ctx *ctx, const uint8_t *buf, ssize_t n) {
    if (n < 6)
        return;
    uint16_t op = get_le16(buf + 0);
    uint16_t idx = get_le16(buf + 2);
    uint16_t len = get_le16(buf + 4);
    if ((size_t)n < (size_t)(6 + len))
        return;
    const uint8_t *data = buf + 6;
    struct adapter_state *st = get_ad(ctx, idx);
    bt_trace("U->K op=0x%04x idx=%u len=%u pwr=%u\n", op, idx, len,
             (st->current_settings & MGMT_SETTING_POWERED) ? 1u : 0u);

    switch (op) {
    case 0x0001: { /* READ_VERSION */
        uint8_t rp[3] = { 1, 8, 0 }; /* MGMT 1.8 */
        send_v1_cmd_complete(ctx, MGMT_INDEX_NONE, op, MGMT_STATUS_SUCCESS, rp, sizeof(rp));
        break;
    }
    case 0x0002: { /* READ_COMMANDS */
        static const uint16_t cmds[] = {
            0x0001, 0x0002, 0x0003, 0x0004, 0x0005, 0x0006, 0x0007, 0x0009,
            0x000B, 0x000E, 0x000F, 0x0010, 0x0011, 0x0012, 0x0013, 0x0014,
            0x0015, 0x0016, 0x0017, 0x0018, 0x0019, 0x001B, 0x001C, 0x001D,
            0x001E, 0x001F, 0x0023, 0x0024, 0x0025, 0x0026, 0x0027, 0x002A,
            0x003A
        };
        static const uint16_t evts[] = {
            0x0001, 0x0002, 0x0003, 0x0004, 0x0005, 0x0006, 0x0007, 0x0008,
            0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x000E, 0x000F, 0x0010,
            0x0011, 0x0012, 0x0013
        };
        uint16_t ncmds = (uint16_t)(sizeof(cmds) / sizeof(cmds[0]));
        uint16_t nevts = (uint16_t)(sizeof(evts) / sizeof(evts[0]));
        uint8_t rp[4 + sizeof(cmds) + sizeof(evts)];
        put_le16(rp + 0, ncmds);
        put_le16(rp + 2, nevts);
        uint16_t off = 4;
        for (uint16_t i = 0; i < ncmds; i++, off += 2) put_le16(rp + off, cmds[i]);
        for (uint16_t i = 0; i < nevts; i++, off += 2) put_le16(rp + off, evts[i]);
        send_v1_cmd_complete(ctx, MGMT_INDEX_NONE, op, MGMT_STATUS_SUCCESS, rp, off);
        break;
    }
    case 0x0003: /* READ_INDEX_LIST */
        send_pkt(ctx, ctx->kfd, 0x0003, idx, NULL, 0);
        break;
    case 0x0004: /* READ_INFO */
        send_pkt(ctx, ctx->kfd, 0x0004, idx, NULL, 0);
        break;
    case 0x0005: /* SET_POWERED */
        if (len >= 1) send_pkt(ctx, ctx->kfd, 0x0005, idx, data, 1);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    case 0x0006: /* SET_DISCOVERABLE (v1: val(1)+timeout(2), k: val(1)) */
        if (len >= 1) {
            if (!(st->current_settings & MGMT_SETTING_POWERED)) {
                update_setting_bit(st, MGMT_SETTING_DISCOVERABLE, data[0]);
                send_v1_settings(ctx, idx, op, st->current_settings);
            } else {
                send_pkt(ctx, ctx->kfd, 0x0006, idx, data, 1);
            }
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x0007: /* SET_CONNECTABLE */
        if (len >= 1) {
            if (!(st->current_settings & MGMT_SETTING_POWERED)) {
                update_setting_bit(st, MGMT_SETTING_CONNECTABLE, data[0]);
                send_v1_settings(ctx, idx, op, st->current_settings);
            } else {
                send_pkt(ctx, ctx->kfd, 0x0007, idx, data, 1);
            }
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x0009: /* SET_BONDABLE -> k SET_PAIRABLE (0x0008) */
        if (len >= 1) send_pkt(ctx, ctx->kfd, 0x0008, idx, data, 1);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    case 0x000B: /* SET_SSP */
        if (len >= 1) {
            update_setting_bit(st, MGMT_SETTING_SSP, data[0]);
            send_v1_settings(ctx, idx, op, st->current_settings);
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x002A: /* SET_BREDR */
        if (len >= 1) {
            update_setting_bit(st, MGMT_SETTING_BREDR, data[0]);
            send_v1_settings(ctx, idx, op, st->current_settings);
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x0008: /* SET_FAST_CONNECTABLE */
    case 0x000A: /* SET_LINK_SECURITY */
    case 0x000D: /* SET_LE */
    case 0x002D: /* SET_SECURE_CONN */
    case 0x002F: /* SET_PRIVACY */
        send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_NOT_SUPPORTED);
        break;
    case 0x000E: /* SET_DEV_CLASS -> k 0x000B */
        if (len >= 2) {
            st->dev_class[1] = data[0]; /* major */
            st->dev_class[0] = data[1]; /* minor */
            send_pkt(ctx, ctx->kfd, 0x000B, idx, data, 2);
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x000F: /* SET_LOCAL_NAME -> k 0x0017 */
        if (len >= MGMT_MAX_NAME_LENGTH) {
            if (len >= MGMT_MAX_NAME_LENGTH + MGMT_SHORT_NAME_LEN)
                memcpy(st->short_name, data + MGMT_MAX_NAME_LENGTH, MGMT_SHORT_NAME_LEN);
            else {
                memset(st->short_name, 0, MGMT_SHORT_NAME_LEN);
                memcpy(st->short_name, data, MGMT_SHORT_NAME_LEN - 1);
            }
            if (!(st->current_settings & MGMT_SETTING_POWERED)) {
                uint8_t p[MGMT_MAX_NAME_LENGTH + MGMT_SHORT_NAME_LEN];
                memset(p, 0, sizeof(p));
                memcpy(p, data, MGMT_MAX_NAME_LENGTH);
                memcpy(p + MGMT_MAX_NAME_LENGTH, st->short_name, MGMT_SHORT_NAME_LEN);
                send_v1_cmd_complete(ctx, idx, op, MGMT_STATUS_SUCCESS, p, sizeof(p));
            } else {
                send_pkt(ctx, ctx->kfd, 0x0017, idx, data, MGMT_MAX_NAME_LENGTH);
            }
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x0010: /* ADD_UUID -> k 0x0009 */
        if (len >= 17) send_pkt(ctx, ctx->kfd, 0x0009, idx, data, 17);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    case 0x0011: { /* REMOVE_UUID -> k 0x000A */
        if (len >= 16) {
            static const uint8_t zero16[16] = {0};
            send_pkt(ctx, ctx->kfd, 0x000A, idx, data, 16);
            /* CAF 3.4 remove_uuid(BT_UUID_ANY) clears uuids and returns without cmd_complete! */
            if (memcmp(data, zero16, 16) == 0) {
                send_v1_cmd_complete(ctx, idx, op, MGMT_STATUS_SUCCESS, st->dev_class, 3);
            }
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    }
    case 0x0012: { /* LOAD_LINK_KEYS -> k LOAD_KEYS (0x000D) */
        if (len < 3) {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
            break;
        }
        uint8_t debug_keys = data[0];
        uint16_t kcnt = get_le16(data + 1);
        if (len < 3 + kcnt * sizeof(struct v1_link_key_info)) {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
            break;
        }
        size_t out_len = 3 + kcnt * sizeof(struct k_key_info);
        if (out_len > 3900) {
            send_v1_cmd_complete(ctx, idx, op, MGMT_STATUS_SUCCESS, NULL, 0);
            break;
        }
        uint8_t out[4000];
        memset(out, 0, out_len);
        out[0] = debug_keys;
        put_le16(out + 1, kcnt);
        for (uint16_t i = 0; i < kcnt; i++) {
            const struct v1_link_key_info *src =
                (const struct v1_link_key_info *)(data + 3 + i * sizeof(struct v1_link_key_info));
            struct k_key_info *dst =
                (struct k_key_info *)(out + 3 + i * sizeof(struct k_key_info));
            memcpy(dst->bdaddr, src->bdaddr, 6);
            dst->addr_type = src->addr_type;
            dst->key_type = src->key_type;
            memcpy(dst->val, src->val, 16);
            dst->pin_len = src->pin_len;
        }
        send_pkt(ctx, ctx->kfd, 0x000D, idx, out, (uint16_t)out_len);
        break;
    }
    case 0x0013: /* LOAD_LONG_TERM_KEYS */
        send_v1_cmd_complete(ctx, idx, op, MGMT_STATUS_SUCCESS, NULL, 0);
        break;
    case 0x0014: /* DISCONNECT -> k 0x000F */
        if (len >= 7) send_pkt(ctx, ctx->kfd, 0x000F, idx, data, 6);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    case 0x0015: /* GET_CONNECTIONS -> k 0x0010 */
        send_pkt(ctx, ctx->kfd, 0x0010, idx, NULL, 0);
        break;
    case 0x0016: /* PIN_CODE_REPLY -> k 0x0011 */
        if (len >= 24) {
            uint8_t p[23];
            memcpy(p, data, 6);
            memcpy(p + 6, data + 7, 17);
            send_pkt(ctx, ctx->kfd, 0x0011, idx, p, 23);
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x0017: /* PIN_CODE_NEG_REPLY -> k 0x0012 */
        if (len >= 7) send_pkt(ctx, ctx->kfd, 0x0012, idx, data, 6);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    case 0x0018: /* SET_IO_CAPABILITY -> k 0x0013 */
        if (len >= 1) send_pkt(ctx, ctx->kfd, 0x0013, idx, data, 1);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    case 0x0019: /* PAIR_DEVICE -> k 0x0014 */
        if (len >= 8) {
            uint8_t p[7];
            memcpy(p, data, 6);
            p[6] = data[7];
            send_pkt(ctx, ctx->kfd, 0x0014, idx, p, 7);
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x001B: /* UNPAIR_DEVICE -> k REMOVE_KEY (0x000E) */
        if (len >= 8) {
            uint8_t p[7];
            memcpy(p, data, 6);
            p[6] = data[7];
            send_pkt(ctx, ctx->kfd, 0x000E, idx, p, 7);
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x001C: /* USER_CONFIRM_REPLY -> k 0x0015 */
        if (len >= 7) send_pkt(ctx, ctx->kfd, 0x0015, idx, data, 6);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    case 0x001D: /* USER_CONFIRM_NEG_REPLY -> k 0x0016 */
    case 0x001F: /* USER_PASSKEY_NEG_REPLY -> k 0x0016 */
        if (len >= 7) send_pkt(ctx, ctx->kfd, 0x0016, idx, data, 6);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    case 0x001E: /* USER_PASSKEY_REPLY -> k 0x001D */
        if (len >= 11) {
            uint8_t p[10];
            memcpy(p, data, 6);
            memcpy(p + 6, data + 7, 4);
            send_pkt(ctx, ctx->kfd, 0x001D, idx, p, 10);
        } else {
            send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        }
        break;
    case 0x0023: /* START_DISCOVERY -> k 0x001B */
        st->last_disc_type = (len >= 1) ? data[0] : 0x01;
        st->last_disc_op = 0x0023;
        send_pkt(ctx, ctx->kfd, 0x001B, idx, NULL, 0);
        break;
    case 0x003A: /* START_SERVICE_DISCOVERY -> k 0x001B */
        st->last_disc_type = (len >= 1) ? data[0] : 0x01;
        st->last_disc_op = 0x003A;
        send_pkt(ctx, ctx->kfd, 0x001B, idx, NULL, 0);
        break;
    case 0x0024: /* STOP_DISCOVERY -> k 0x001C */
        st->last_disc_type = (len >= 1) ? data[0] : 0x01;
        send_pkt(ctx, ctx->kfd, 0x001C, idx, NULL, 0);
        break;
    case 0x0025: /* CONFIRM_NAME */
    case 0x0026: /* BLOCK_DEVICE */
    case 0x0027: /* UNBLOCK_DEVICE */
        if (len >= 7) send_v1_cmd_complete(ctx, idx, op, MGMT_STATUS_SUCCESS, data, 7);
        else send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_INVALID_PARAMS);
        break;
    default:
        send_v1_cmd_status(ctx, idx, op, MGMT_STATUS_UNKNOWN_COMMAND);
        break;
    }
}

static size_t calc_eir_len(const uint8_t *eir, size_t max_len) {
    size_t pos = 0;
    while (pos < max_len) {
        uint8_t flen = eir[pos];
        if (flen == 0)
            break;
        if (pos + 1 + flen > max_len)
            break;
        pos += 1 + flen;
    }
    return pos;
}

static int eir_has_type(const uint8_t *eir, size_t elen, uint8_t ad_type) {
    size_t pos = 0;
    while (pos < elen) {
        uint8_t flen = eir[pos];
        if (flen == 0 || pos + 1 + flen > elen)
            break;
        if (eir[pos + 1] == ad_type)
            return 1;
        pos += 1 + flen;
    }
    return 0;
}

static void handle_from_kernel(struct bridge_ctx *ctx, const uint8_t *buf, ssize_t n) {
    if (n < 6)
        return;
    uint16_t ev = get_le16(buf + 0);
    uint16_t idx = get_le16(buf + 2);
    uint16_t len = get_le16(buf + 4);
    if ((size_t)n < (size_t)(6 + len))
        return;
    const uint8_t *data = buf + 6;
    struct adapter_state *st = get_ad(ctx, idx);
    if (ev == 0x0001 && len >= 2)
        bt_trace("K->U CMD_COMPLETE kop=0x%04x idx=%u rplen=%u\n", get_le16(data), idx, len - 2);
    else if (ev == 0x0002 && len >= 3)
        bt_trace("K->U CMD_STATUS kop=0x%04x idx=%u kstatus=%u\n", get_le16(data + 1), idx, data[0]);
    else
        bt_trace("K->U ev=0x%04x idx=%u len=%u\n", ev, idx, len);

    switch (ev) {
    case 0x0001: { /* CMD_COMPLETE */
        if (len < 2) return;
        uint16_t kop = get_le16(data);
        uint16_t v1op = k_op_to_v1_op(kop);
        const uint8_t *rp = data + 2;
        uint16_t rplen = (uint16_t)(len - 2);

        switch (kop) {
        case 0x0003: /* READ_INDEX_LIST */
            send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, rp, rplen);
            break;
        case 0x0004: { /* READ_INFO */
            if (rplen < sizeof(struct k_mgmt_rp_read_info)) return;
            const struct k_mgmt_rp_read_info *kr = (const struct k_mgmt_rp_read_info *)rp;
            struct v1_mgmt_rp_read_info vr;
            memset(&vr, 0, sizeof(vr));
            memcpy(vr.bdaddr, kr->bdaddr, 6);
            vr.version = kr->hci_ver;
            vr.manufacturer = kr->manufacturer;
            uint32_t cur = MGMT_SETTING_SSP | MGMT_SETTING_BREDR;
            if (kr->powered)      cur |= MGMT_SETTING_POWERED;
            if (kr->connectable)  cur |= MGMT_SETTING_CONNECTABLE;
            if (kr->discoverable) cur |= MGMT_SETTING_DISCOVERABLE;
            if (kr->pairable)     cur |= MGMT_SETTING_BONDABLE;
            st->current_settings = cur;
            memcpy(st->dev_class, kr->dev_class, 3);
            vr.supported_settings = SUPPORTED_SETTINGS;
            vr.current_settings = cur;
            memcpy(vr.dev_class, kr->dev_class, 3);
            memcpy(vr.name, kr->name, MGMT_MAX_NAME_LENGTH);
            memcpy(vr.short_name, kr->name, MGMT_SHORT_NAME_LEN - 1);
            memcpy(st->short_name, vr.short_name, MGMT_SHORT_NAME_LEN);
            send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, &vr, sizeof(vr));
            break;
        }
        case 0x0005: /* SET_POWERED */
            if (rplen >= 1) update_setting_bit(st, MGMT_SETTING_POWERED, rp[0]);
            send_v1_settings(ctx, idx, v1op, st->current_settings);
            break;
        case 0x0006: /* SET_DISCOVERABLE */
            if (rplen >= 1) update_setting_bit(st, MGMT_SETTING_DISCOVERABLE, rp[0]);
            send_v1_settings(ctx, idx, v1op, st->current_settings);
            break;
        case 0x0007: /* SET_CONNECTABLE */
            if (rplen >= 1) update_setting_bit(st, MGMT_SETTING_CONNECTABLE, rp[0]);
            send_v1_settings(ctx, idx, v1op, st->current_settings);
            break;
        case 0x0008: /* SET_PAIRABLE -> SET_BONDABLE */
            if (rplen >= 1) update_setting_bit(st, MGMT_SETTING_BONDABLE, rp[0]);
            send_v1_settings(ctx, idx, v1op, st->current_settings);
            break;
        case 0x0009: /* ADD_UUID */
        case 0x000A: /* REMOVE_UUID */
        case 0x000B: /* SET_DEV_CLASS */
            if (kop == 0x000B && rplen >= 3)
                memcpy(st->dev_class, rp, 3);
            send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, st->dev_class, 3);
            break;
        case 0x000D: /* LOAD_KEYS */
        case 0x0013: /* SET_IO_CAPABILITY */
            send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, NULL, 0);
            break;
        case 0x000E: /* REMOVE_KEY -> UNPAIR_DEVICE */
        case 0x000F: { /* DISCONNECT */
            if (rplen >= 6) {
                uint8_t p[7];
                memcpy(p, rp, 6);
                p[6] = 0; /* BDADDR_BREDR */
                send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, p, 7);
            } else {
                send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, NULL, 0);
            }
            break;
        }
        case 0x0010: { /* GET_CONNECTIONS */
            if (rplen < 2) {
                uint8_t z[2] = { 0, 0 };
                send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, z, 2);
                break;
            }
            uint16_t cnt = get_le16(rp);
            if (rplen < 2 + cnt * 6 || cnt > 64) {
                uint8_t z[2] = { 0, 0 };
                send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, z, 2);
                break;
            }
            uint8_t out[2 + 64 * 7];
            put_le16(out, cnt);
            for (uint16_t i = 0; i < cnt; i++) {
                memcpy(out + 2 + i * 7, rp + 2 + i * 6, 6);
                out[2 + i * 7 + 6] = 0;
            }
            send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, out, (uint16_t)(2 + cnt * 7));
            break;
        }
        case 0x0011: /* PIN_CODE_REPLY */
        case 0x0012: /* PIN_CODE_NEG_REPLY */
        case 0x0014: /* PAIR_DEVICE */
        case 0x0015: /* USER_CONFIRM_REPLY */
        case 0x0016: /* USER_CONFIRM_NEG_REPLY */
        case 0x001D: { /* USER_PASSKEY_REPLY */
            uint8_t p[7] = {0};
            uint8_t status = MGMT_STATUS_SUCCESS;
            if (rplen >= 6) memcpy(p, rp, 6);
            if (rplen >= 7) status = rp[6];
            send_v1_cmd_complete(ctx, idx, v1op, status, p, 7);
            break;
        }
        case 0x0017: { /* SET_LOCAL_NAME */
            uint8_t p[MGMT_MAX_NAME_LENGTH + MGMT_SHORT_NAME_LEN];
            memset(p, 0, sizeof(p));
            if (rplen >= MGMT_MAX_NAME_LENGTH)
                memcpy(p, rp, MGMT_MAX_NAME_LENGTH);
            else if (rplen > 0)
                memcpy(p, rp, rplen);
            memcpy(p + MGMT_MAX_NAME_LENGTH, st->short_name, MGMT_SHORT_NAME_LEN);
            send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, p, sizeof(p));
            break;
        }
        case 0x001B: /* START_DISCOVERY / START_SERVICE_DISCOVERY */ {
            uint8_t dt = st->last_disc_type;
            send_v1_cmd_complete(ctx, idx, st->last_disc_op, MGMT_STATUS_SUCCESS, &dt, 1);
            break;
        }
        case 0x001C: /* STOP_DISCOVERY */ {
            uint8_t dt = st->last_disc_type;
            send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, &dt, 1);
            break;
        }
        default:
            send_v1_cmd_complete(ctx, idx, v1op, MGMT_STATUS_SUCCESS, rp, rplen);
            break;
        }
        break;
    }
    case 0x0002: { /* CMD_STATUS: k {u8 status, u16 kop} -> v1 {u16 v1op, u8 status} */
        if (len < 3) return;
        uint8_t status = data[0];
        uint16_t kop = get_le16(data + 1);
        uint16_t v1op = k_op_to_v1_op(kop);
        if (kop == 0x001B && status == MGMT_STATUS_SUCCESS) {
            uint8_t dt = st->last_disc_type;
            send_v1_cmd_complete(ctx, idx, st->last_disc_op, MGMT_STATUS_SUCCESS, &dt, 1);
        } else if (status == 114 /* EALREADY */ &&
                   (kop == 0x0005 || kop == 0x0006 || kop == 0x0007 || kop == 0x0008)) {
            send_v1_settings(ctx, idx, v1op, st->current_settings);
        } else {
            send_v1_cmd_status(ctx, idx, v1op, k_errno_to_mgmt_status(status));
        }
        break;
    }
    case 0x0004: /* INDEX_ADDED */
    case 0x0005: /* INDEX_REMOVED */
        send_pkt(ctx, ctx->ufd, ev, idx, NULL, 0);
        break;
    case 0x0006: /* POWERED */
        if (len >= 1) {
            update_setting_bit(st, MGMT_SETTING_POWERED, data[0]);
            send_v1_new_settings_ev(ctx, idx, st->current_settings);
        }
        break;
    case 0x0007: /* DISCOVERABLE */
        if (len >= 1) {
            update_setting_bit(st, MGMT_SETTING_DISCOVERABLE, data[0]);
            send_v1_new_settings_ev(ctx, idx, st->current_settings);
        }
        break;
    case 0x0008: /* CONNECTABLE */
        if (len >= 1) {
            update_setting_bit(st, MGMT_SETTING_CONNECTABLE, data[0]);
            send_v1_new_settings_ev(ctx, idx, st->current_settings);
        }
        break;
    case 0x0009: /* PAIRABLE */
        if (len >= 1) {
            update_setting_bit(st, MGMT_SETTING_BONDABLE, data[0]);
            send_v1_new_settings_ev(ctx, idx, st->current_settings);
        }
        break;
    case 0x000A: { /* NEW_KEY -> v1 NEW_LINK_KEY (0x0009) */
        if (len >= 1 + sizeof(struct k_key_info)) {
            uint8_t out[1 + sizeof(struct v1_link_key_info)];
            out[0] = data[0];
            const struct k_key_info *src = (const struct k_key_info *)(data + 1);
            struct v1_link_key_info *dst = (struct v1_link_key_info *)(out + 1);
            memcpy(dst->bdaddr, src->bdaddr, 6);
            dst->addr_type = src->addr_type;
            dst->key_type = src->key_type;
            memcpy(dst->val, src->val, 16);
            dst->pin_len = src->pin_len;
            send_pkt(ctx, ctx->ufd, 0x0009, idx, out, sizeof(out));
        }
        break;
    }
    case 0x000B: { /* CONNECTED -> v1 DEVICE_CONNECTED (0x000B) */
        if (len >= 6) {
            uint8_t out[13] = {0};
            memcpy(out, data, 6);
            send_pkt(ctx, ctx->ufd, 0x000B, idx, out, sizeof(out));
        }
        break;
    }
    case 0x000C: { /* DISCONNECTED -> v1 DEVICE_DISCONNECTED (0x000C) */
        if (len >= 6) {
            uint8_t out[8] = {0};
            memcpy(out, data, 6);
            send_pkt(ctx, ctx->ufd, 0x000C, idx, out, sizeof(out));
        }
        break;
    }
    case 0x000D: { /* CONNECT_FAILED */
        if (len >= 7) {
            uint8_t out[8];
            memcpy(out, data, 6);
            out[6] = 0;
            out[7] = data[6];
            send_pkt(ctx, ctx->ufd, 0x000D, idx, out, sizeof(out));
        }
        break;
    }
    case 0x000E: { /* PIN_CODE_REQUEST */
        if (len >= 7) {
            uint8_t out[8];
            memcpy(out, data, 6);
            out[6] = 0;
            out[7] = data[6];
            send_pkt(ctx, ctx->ufd, 0x000E, idx, out, sizeof(out));
        }
        break;
    }
    case 0x000F: { /* USER_CONFIRM_REQUEST */
        if (len >= 12) {
            uint8_t out[12];
            memcpy(out, data, 6);
            out[6] = 0;        /* addr_type */
            out[7] = data[6];  /* confirm_hint / auto_confirm */
            memcpy(out + 8, data + 8, 4); /* passkey value */
            send_pkt(ctx, ctx->ufd, 0x000F, idx, out, sizeof(out));
        }
        break;
    }
    case 0x0010: { /* AUTH_FAILED -> v1 0x0011 */
        if (len >= 7) {
            uint8_t out[8];
            memcpy(out, data, 6);
            out[6] = 0;
            out[7] = data[6];
            send_pkt(ctx, ctx->ufd, 0x0011, idx, out, sizeof(out));
        }
        break;
    }
    case 0x0011: { /* LOCAL_NAME_CHANGED -> v1 0x0008 */
        uint8_t out[MGMT_MAX_NAME_LENGTH + MGMT_SHORT_NAME_LEN];
        memset(out, 0, sizeof(out));
        if (len >= MGMT_MAX_NAME_LENGTH)
            memcpy(out, data, MGMT_MAX_NAME_LENGTH);
        else if (len > 0)
            memcpy(out, data, len);
        memcpy(out + MGMT_MAX_NAME_LENGTH, st->short_name, MGMT_SHORT_NAME_LEN);
        send_pkt(ctx, ctx->ufd, 0x0008, idx, out, sizeof(out));
        break;
    }
    case 0x0012: { /* DEVICE_FOUND */
        if (len < sizeof(struct k_ev_device_found)) return;
        const struct k_ev_device_found *kf = (const struct k_ev_device_found *)data;
        uint8_t eir_buf[240];
        size_t elen = calc_eir_len(kf->eir, sizeof(kf->eir));
        if (elen > 0)
            memcpy(eir_buf, kf->eir, elen);
        if ((kf->dev_class[0] | kf->dev_class[1] | kf->dev_class[2]) != 0 &&
            !eir_has_type(eir_buf, elen, 0x0D) && elen + 5 <= sizeof(eir_buf)) {
            eir_buf[elen + 0] = 4;
            eir_buf[elen + 1] = 0x0D;
            eir_buf[elen + 2] = kf->dev_class[0];
            eir_buf[elen + 3] = kf->dev_class[1];
            eir_buf[elen + 4] = kf->dev_class[2];
            elen += 5;
        }
        uint8_t out[14 + 240];
        memcpy(out, kf->bdaddr, 6);
        out[6] = 0; /* BDADDR_BREDR */
        out[7] = (uint8_t)kf->rssi;
        put_le32(out + 8, 0); /* flags */
        put_le16(out + 12, (uint16_t)elen);
        if (elen > 0)
            memcpy(out + 14, eir_buf, elen);
        send_pkt(ctx, ctx->ufd, 0x0012, idx, out, (uint16_t)(14 + elen));
        break;
    }
    case 0x0014: { /* DISCOVERING -> v1 0x0013 */
        if (len >= 1) {
            uint8_t out[2] = { 0x01 /* BR/EDR */, data[0] };
            send_pkt(ctx, ctx->ufd, 0x0013, idx, out, 2);
        }
        break;
    }
    case 0x0015: { /* USER_PASSKEY_REQUEST -> v1 0x0010 */
        if (len >= 6) {
            uint8_t out[7];
            memcpy(out, data, 6);
            out[6] = 0;
            send_pkt(ctx, ctx->ufd, 0x0010, idx, out, 7);
        }
        break;
    }
    default:
        /* Ignore v0.1-only events (REMOTE_NAME, REMOTE_CLASS, RSSI_UPDATE, etc.) */
        break;
    }
}

static void *mgmt_bridge_thread(void *arg) {
    struct bridge_ctx *ctx = (struct bridge_ctx *)arg;
    uint8_t *buf = ctx->rx_buf;
    struct pollfd pfds[2];
    pfds[0].fd = ctx->ufd;
    pfds[0].events = POLLIN;
    pfds[1].fd = ctx->kfd;
    pfds[1].events = POLLIN;

    for (;;) {
        int r = poll(pfds, 2, -1);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
        if (pfds[1].revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
        if (pfds[0].revents & POLLIN) {
            ssize_t n = recv(ctx->ufd, buf, sizeof(ctx->rx_buf), 0);
            if (n <= 0) {
                if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
                break;
            }
            handle_from_user(ctx, buf, n);
        }
        if (pfds[1].revents & POLLIN) {
            ssize_t n = recv(ctx->kfd, buf, sizeof(ctx->rx_buf), 0);
            if (n <= 0) {
                if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
                break;
            }
            handle_from_kernel(ctx, buf, n);
        }
    }

    close(ctx->ufd);
    close(ctx->kfd);
    free(ctx);
    return NULL;
}

int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen) {
    static int (*real_bind)(int, const struct sockaddr *, socklen_t) = NULL;
    if (!real_bind)
        real_bind = dlsym(RTLD_NEXT, "bind");
    if (!real_bind) {
        errno = ENOSYS;
        return -1;
    }

    if (addr && addr->sa_family == AF_BLUETOOTH && addrlen >= 6) {
        const struct sockaddr_hci *src = (const struct sockaddr_hci *)addr;
        if (src->hci_channel == V1_HCI_CHANNEL_CONTROL) {
            struct sockaddr_hci kaddr;
            memcpy(&kaddr, src, sizeof(kaddr));
            kaddr.hci_channel = K_HCI_CHANNEL_CONTROL;
            int r = real_bind(sockfd, (const struct sockaddr *)&kaddr, sizeof(kaddr));
            if (r < 0)
                return r;

            int saved_errno = errno;
            int fd_flags = fcntl(sockfd, F_GETFD);
            int fl_flags = fcntl(sockfd, F_GETFL);
            int kfd = dup(sockfd);
            if (kfd < 0) {
                errno = saved_errno;
                return -1;
            }
            fcntl(kfd, F_SETFD, FD_CLOEXEC);

            int sp[2];
            if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, sp) < 0) {
                close(kfd);
                return -1;
            }
            int sndbuf = 65536;
            (void)setsockopt(sp[0], SOL_SOCKET, SO_RCVBUF, &sndbuf, sizeof(sndbuf));
            (void)setsockopt(sp[0], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
            (void)setsockopt(sp[1], SOL_SOCKET, SO_RCVBUF, &sndbuf, sizeof(sndbuf));
            (void)setsockopt(sp[1], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

            if (dup2(sp[0], sockfd) < 0) {
                close(sp[0]);
                close(sp[1]);
                close(kfd);
                return -1;
            }
            close(sp[0]);
            if (fd_flags >= 0) fcntl(sockfd, F_SETFD, fd_flags);
            if (fl_flags >= 0) fcntl(sockfd, F_SETFL, fl_flags);

            struct bridge_ctx *ctx = calloc(1, sizeof(*ctx));
            if (!ctx) {
                close(sp[1]);
                close(kfd);
                errno = ENOMEM;
                return -1;
            }
            ctx->kfd = kfd;
            ctx->ufd = sp[1];
            for (int i = 0; i < MAX_ADAPTERS; i++) {
                ctx->ad[i].current_settings = MGMT_SETTING_SSP | MGMT_SETTING_BREDR;
                ctx->ad[i].last_disc_type = 0x01;
                ctx->ad[i].last_disc_op = 0x0023;
            }

            pthread_t th;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            pthread_attr_setstacksize(&attr, 262144);
            if (pthread_create(&th, &attr, mgmt_bridge_thread, ctx) != 0) {
                pthread_attr_destroy(&attr);
                close(sp[1]);
                close(kfd);
                free(ctx);
                errno = EAGAIN;
                return -1;
            }
            pthread_attr_destroy(&attr);
            return 0;
        }
    }

    return real_bind(sockfd, addr, addrlen);
}

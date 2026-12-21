#define _DEFAULT_SOURCE
#include <ctype.h>
#include <shadow.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern char *crypt(const char *phrase, const char *setting);

static void secure_zero(void *ptr, size_t len) {
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len--) *p++ = 0;
}

static int valid_username(const char *s) {
    size_t len = strlen(s);
    if (len == 0 || len > 32) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '-' && c != '_') return 0;
    }
    return 1;
}

static int const_time_eq(const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la != lb || la == 0) return 0;
    unsigned char diff = 0;
    for (size_t i = 0; i < la; i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff == 0;
}

int main(int argc, char **argv) {
    const char *user = (argc > 1) ? argv[1] : "user";
    if (!valid_username(user)) {
        return 1;
    }

    char pw[128];
    memset(pw, 0, sizeof(pw));
    if (!fgets(pw, (int)sizeof(pw), stdin)) {
        secure_zero(pw, sizeof(pw));
        return 1;
    }
    size_t len = strlen(pw);
    while (len > 0 && (pw[len - 1] == '\n' || pw[len - 1] == '\r')) {
        pw[--len] = '\0';
    }

    struct spwd *sp = getspnam(user);
    int ok = 0;
    if (sp && sp->sp_pwdp && sp->sp_pwdp[0] != '\0' &&
        sp->sp_pwdp[0] != '!' && sp->sp_pwdp[0] != '*') {
        char *hash = crypt(pw, sp->sp_pwdp);
        if (hash && const_time_eq(hash, sp->sp_pwdp)) {
            ok = 1;
        }
    }

    secure_zero(pw, sizeof(pw));
    if (ok) {
        return 0;
    }

    struct timespec ts = { 0, 250000000L };
    nanosleep(&ts, NULL);
    return 1;
}

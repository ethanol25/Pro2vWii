#include <string.h>

#include "files.h"
#include "pro2_log.h"
#include "syscalls.h"

// ram log, dumped to vwii nand
#define P2LOG_SIZE  8192
#define ISFS_DELETE 0x07
#define ISFS_CREATE 0x09

// one per ios start
#ifdef PRO2VWII_VC
static char s_path[] = "/shared2/pro2vwii.vc0";
#else
static char s_path[] = "/shared2/pro2vwii.log";
#endif
static char s_buf[P2LOG_SIZE] ATTRIBUTE_ALIGN(32);
static u32 s_len;
static bool s_full;
static bool s_dirty;

struct isfs_attr {
    u32 owner_id;
    u16 group_id;
    char path[64];
    u8 owner_perm, group_perm, other_perm, attributes;
    u8 pad[2];
} ATTRIBUTE_PACKED;

static struct isfs_attr s_attr ATTRIBUTE_ALIGN(32);
static char s_pathbuf[64] ATTRIBUTE_ALIGN(32);

void p2log_boot(u32 n)
{
#ifndef PRO2VWII_VC
    // first one stays .log
    if (!n)
        return;
#endif
    s_path[sizeof(s_path) - 2] = (char)('0' + (n > 9 ? 9 : n));
}

void p2log(const char *s)
{
    u32 n = strlen(s);
    if (s_full)
        return;
    if (s_len + n + 4 > P2LOG_SIZE) {
        memcpy(s_buf + s_len, "...\n", 4);
        s_len += 4;
        s_full = true;
        return;
    }
    memcpy(s_buf + s_len, s, n);
    s_len += n;
    s_dirty = true;
}

void p2log_hex(u32 value, int digits)
{
    static const char hex[] = "0123456789abcdef";
    char out[9];
    if (digits < 1 || digits > 8)
        digits = 8;
    for (int i = 0; i < digits; ++i)
        out[i] = hex[(value >> ((digits - 1 - i) * 4)) & 0xf];
    out[digits] = 0;
    p2log(out);
}

void p2log_bytes(const u8 *p, u32 n)
{
    for (u32 i = 0; i < n; ++i)
        p2log_hex(p[i], 2);
}

bool p2log_dirty(void)
{
    return s_dirty;
}

void p2log_flush(void)
{
#ifdef PRO2VWII_VC
    files_ask_log();
#else
    p2log_write();
#endif
}

void p2log_write(void)
{
    s32 fs = os_open("/dev/fs", IOS_OPEN_NONE);
    if (fs < 0)
        return;

    memset(s_pathbuf, 0, sizeof(s_pathbuf));
    memcpy(s_pathbuf, s_path, sizeof(s_path));
    os_ioctl(fs, ISFS_DELETE, s_pathbuf, sizeof(s_pathbuf), NULL, 0);

    memset(&s_attr, 0, sizeof(s_attr));
    memcpy(s_attr.path, s_path, sizeof(s_path));
    s_attr.owner_perm = 3;
    s_attr.group_perm = 3;
    s_attr.other_perm = 3;
    os_ioctl(fs, ISFS_CREATE, &s_attr, sizeof(s_attr), NULL, 0);
    os_close(fs);

    s32 fd = os_open(s_path, IOS_OPEN_WRITE);
    if (fd < 0)
        return;
    // more text can come in during the write
    const s32 len = (s32)s_len;
    s_dirty = false;
    if (os_write(fd, s_buf, len) != len)
        s_dirty = true;
    os_close(fd);
}

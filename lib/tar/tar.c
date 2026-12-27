#include "tar.h"
#include "gzip.h"
#include "std.h"
#include "syscall/syscall.h"

#define TAR_BLOCK_SIZE 512UL

struct tar_header {
    char name[100];
    char mode[8];
    char uid[8];
    char gid[8];
    char size[12];
    char mtime[12];
    char chksum[8];
    char typeflag;
    char linkname[100];
    char magic[6];
    char version[2];
    char uname[32];
    char gname[32];
    char devmajor[8];
    char devminor[8];
    char prefix[155];
    char pad[12];
};

static int is_zero_block(const unsigned char *b)
{
    unsigned long i;
    for (i = 0; i < TAR_BLOCK_SIZE; i++) {
        if (b[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static int parse_octal(const char *s, unsigned long max_len, unsigned long *out)
{
    unsigned long i = 0;
    unsigned long val = 0;
    int saw_digit = 0;

    while (i < max_len && (s[i] == ' ' || s[i] == '\t')) {
        i++;
    }
    while (i < max_len && s[i] >= '0' && s[i] <= '7') {
        unsigned long d = (unsigned long)(s[i] - '0');
        if (val > ((~0UL) - d) / 8UL) {
            return -1;
        }
        val = val * 8UL + d;
        saw_digit = 1;
        i++;
    }
    if (!saw_digit) {
        *out = 0;
        return 0;
    }
    *out = val;
    return 0;
}

static int parse_size_field(const unsigned char *s, unsigned long max_len, unsigned long *out)
{
    /* GNU base-256 encoding when high bit of first byte is set */
    if (s[0] & 0x80) {
        unsigned long val = 0;
        unsigned long i;
        if (s[0] & 0x40) {
            return -1; /* negative sizes not supported */
        }
        val = (unsigned long)(s[0] & 0x3F);
        for (i = 1; i < max_len; i++) {
            if (val > ((~0UL) >> 8)) {
                return -1;
            }
            val = (val << 8) | (unsigned long)s[i];
        }
        *out = val;
        return 0;
    }
    return parse_octal((const char *)s, max_len, out);
}

static int verify_checksum(const unsigned char *hdr_bytes)
{
    unsigned long expected;
    unsigned long sum_u = 0;
    long sum_s = 0;
    unsigned long i;

    if (parse_octal((const char *)(hdr_bytes + 148), 8, &expected) != 0) {
        return 0;
    }
    for (i = 0; i < TAR_BLOCK_SIZE; i++) {
        if (i >= 148 && i < 156) {
            sum_u += ' ';
            sum_s += ' ';
        } else {
            sum_u += (unsigned long)hdr_bytes[i];
            sum_s += (long)(signed char)hdr_bytes[i];
        }
    }
    return expected == sum_u || (long)expected == sum_s;
}

static unsigned long str_len_n(const char *s, unsigned long max_len)
{
    unsigned long i = 0;
    while (i < max_len && s[i] != '\0') {
        i++;
    }
    return i;
}

static char *dup_bytes(const char *src, unsigned long len)
{
    char *p = (char *)malloc(len + 1);
    unsigned long i;
    if (!p) {
        return (char *)0;
    }
    for (i = 0; i < len; i++) {
        p[i] = src[i];
    }
    p[len] = '\0';
    return p;
}

static int parse_decimal(const char *s, unsigned long len, unsigned long *out)
{
    unsigned long i;
    unsigned long val = 0;
    if (len == 0) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        unsigned long d;
        if (s[i] < '0' || s[i] > '9') {
            return -1;
        }
        d = (unsigned long)(s[i] - '0');
        if (val > ((~0UL) - d) / 10UL) {
            return -1;
        }
        val = val * 10UL + d;
    }
    *out = val;
    return 0;
}

static int mem_eq(const char *a, const char *b, unsigned long len)
{
    unsigned long i;
    for (i = 0; i < len; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

static int parse_pax_records(const unsigned char *data, unsigned long len,
                             char **pax_path, char **pax_link,
                             unsigned long *pax_size, int *has_pax_size)
{
    unsigned long pos = 0;
    while (pos < len) {
        unsigned long sp = pos;
        unsigned long rec_len = 0;
        unsigned long rec_end;
        unsigned long key_start;
        unsigned long eq;
        unsigned long key_len;
        unsigned long val_start;
        unsigned long val_len;

        while (sp < len && data[sp] != ' ') sp++;
        if (sp == pos || sp >= len) {
            break;
        }
        if (parse_decimal((const char *)(data + pos), sp - pos, &rec_len) != 0) {
            return TAR_ERR_FORMAT;
        }
        if (rec_len < (sp - pos) + 2 || pos + rec_len > len) {
            return TAR_ERR_FORMAT;
        }
        rec_end = pos + rec_len;
        if (data[rec_end - 1] != '\n') {
            return TAR_ERR_FORMAT;
        }

        key_start = sp + 1;
        eq = key_start;
        while (eq < rec_end - 1 && data[eq] != '=') eq++;
        if (eq >= rec_end - 1) {
            return TAR_ERR_FORMAT;
        }
        key_len = eq - key_start;
        val_start = eq + 1;
        val_len = (rec_end - 1) - val_start;

        if (key_len == 4 && mem_eq((const char *)(data + key_start), "path", 4)) {
            free(*pax_path);
            *pax_path = dup_bytes((const char *)(data + val_start), val_len);
            if (!*pax_path) return TAR_ERR_NOMEM;
        } else if (key_len == 8 && mem_eq((const char *)(data + key_start), "linkpath", 8)) {
            free(*pax_link);
            *pax_link = dup_bytes((const char *)(data + val_start), val_len);
            if (!*pax_link) return TAR_ERR_NOMEM;
        } else if (key_len == 4 && mem_eq((const char *)(data + key_start), "size", 4)) {
            unsigned long sz = 0;
            if (parse_decimal((const char *)(data + val_start), val_len, &sz) == 0) {
                *pax_size = sz;
                *has_pax_size = 1;
            }
        }

        pos = rec_end;
    }
    return TAR_OK;
}

static char *join_prefix_name(const char *prefix, unsigned long plen,
                              const char *name, unsigned long nlen)
{
    char *out;
    unsigned long i;
    if (plen == 0) {
        return dup_bytes(name, nlen);
    }
    out = (char *)malloc(plen + 1 + nlen + 1);
    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < plen; i++) {
        out[i] = prefix[i];
    }
    out[plen] = '/';
    for (i = 0; i < nlen; i++) {
        out[plen + 1 + i] = name[i];
    }
    out[plen + 1 + nlen] = '\0';
    return out;
}

int tar_iterate(const void *data, unsigned long len, tar_entry_cb cb, void *user)
{
    const unsigned char *buf = (const unsigned char *)data;
    unsigned long pos = 0;
    char *gnu_longname = (char *)0;
    char *gnu_longlink = (char *)0;
    char *pax_path = (char *)0;
    char *pax_link = (char *)0;
    unsigned long pax_size = 0;
    int has_pax_size = 0;
    int rc = TAR_OK;

    if (!data || !cb) {
        return TAR_ERR_FORMAT;
    }

    while (pos + TAR_BLOCK_SIZE <= len) {
        const unsigned char *raw = buf + pos;
        const struct tar_header *hdr = (const struct tar_header *)raw;
        unsigned long size = 0;
        unsigned long mode = 0;
        unsigned long padded;
        const unsigned char *payload;
        char *name_buf = (char *)0;
        char *link_buf = (char *)0;
        struct tar_entry entry;

        if (is_zero_block(raw)) {
            break; /* end-of-archive marker */
        }
        if (!verify_checksum(raw)) {
            rc = TAR_ERR_FORMAT;
            goto done;
        }
        if (parse_size_field((const unsigned char *)hdr->size, 12, &size) != 0) {
            rc = TAR_ERR_FORMAT;
            goto done;
        }
        if (parse_octal(hdr->mode, 8, &mode) != 0) {
            rc = TAR_ERR_FORMAT;
            goto done;
        }

        if (has_pax_size && hdr->typeflag != 'x' && hdr->typeflag != 'g') {
            size = pax_size;
        }

        pos += TAR_BLOCK_SIZE;
        if (size > len - pos) {
            rc = TAR_ERR_FORMAT;
            goto done;
        }
        payload = buf + pos;

        if (size > (~0UL) - (TAR_BLOCK_SIZE - 1UL)) {
            rc = TAR_ERR_FORMAT;
            goto done;
        }
        padded = (size + (TAR_BLOCK_SIZE - 1UL)) & ~(TAR_BLOCK_SIZE - 1UL);
        if (padded > len - pos) {
            rc = TAR_ERR_FORMAT;
            goto done;
        }
        pos += padded;

        /* Metadata extension records */
        if (hdr->typeflag == 'L') { /* GNU long name */
            unsigned long nlen = str_len_n((const char *)payload, size);
            free(gnu_longname);
            gnu_longname = dup_bytes((const char *)payload, nlen);
            if (!gnu_longname) { rc = TAR_ERR_NOMEM; goto done; }
            continue;
        }
        if (hdr->typeflag == 'K') { /* GNU long link */
            unsigned long llen = str_len_n((const char *)payload, size);
            free(gnu_longlink);
            gnu_longlink = dup_bytes((const char *)payload, llen);
            if (!gnu_longlink) { rc = TAR_ERR_NOMEM; goto done; }
            continue;
        }
        if (hdr->typeflag == 'x') { /* PAX per-file extended header */
            rc = parse_pax_records(payload, size, &pax_path, &pax_link, &pax_size, &has_pax_size);
            if (rc != TAR_OK) goto done;
            continue;
        }
        if (hdr->typeflag == 'g') { /* PAX global header (skip) */
            continue;
        }

        /* Resolve entry name (PAX > GNU > ustar prefix/name) */
        if (pax_path) {
            name_buf = pax_path;
            pax_path = (char *)0;
        } else if (gnu_longname) {
            name_buf = gnu_longname;
            gnu_longname = (char *)0;
        } else {
            unsigned long nlen = str_len_n(hdr->name, 100);
            unsigned long plen = 0;
            if (mem_eq(hdr->magic, "ustar", 5)) {
                plen = str_len_n(hdr->prefix, 155);
            }
            name_buf = join_prefix_name(hdr->prefix, plen, hdr->name, nlen);
            if (!name_buf) { rc = TAR_ERR_NOMEM; goto done; }
        }

        /* Resolve linkname (PAX > GNU > header) */
        if (pax_link) {
            link_buf = pax_link;
            pax_link = (char *)0;
        } else if (gnu_longlink) {
            link_buf = gnu_longlink;
            gnu_longlink = (char *)0;
        } else {
            unsigned long llen = str_len_n(hdr->linkname, 100);
            link_buf = dup_bytes(hdr->linkname, llen);
            if (!link_buf) { free(name_buf); rc = TAR_ERR_NOMEM; goto done; }
        }
        has_pax_size = 0;
        pax_size = 0;

        entry.name = name_buf;
        entry.linkname = link_buf;
        entry.mode = mode & 07777UL;
        entry.size = size;
        entry.data = payload;

        switch (hdr->typeflag) {
            case '0':
            case '\0': entry.type = TAR_REG; break;
            case '1':  entry.type = TAR_LINK; break;
            case '2':  entry.type = TAR_SYMLINK; break;
            case '3':  entry.type = TAR_CHAR; break;
            case '4':  entry.type = TAR_BLOCK; break;
            case '5':  entry.type = TAR_DIR; break;
            case '6':  entry.type = TAR_FIFO; break;
            default:   entry.type = TAR_REG; break;
        }

        rc = cb(&entry, user);
        free(name_buf);
        free(link_buf);
        if (rc != 0) {
            goto done;
        }
    }

done:
    free(gnu_longname);
    free(gnu_longlink);
    free(pax_path);
    free(pax_link);
    return rc;
}

/* --- Filesystem extraction --- */

#define ERR_EEXIST (-17)
#define ERR_ENOENT (-2)
#define ERR_EISDIR (-21)

static const char *sanitize_rel_path(const char *name)
{
    while (name[0] == '.' && name[1] == '/') {
        name += 2;
    }
    if (name[0] == '/') {
        return (const char *)0; /* refuse absolute paths */
    }
    if (name[0] == '\0' || (name[0] == '.' && name[1] == '\0')) {
        return ""; /* archive root entry */
    }
    /* Reject any ".." path component */
    {
        const char *p = name;
        while (*p) {
            const char *seg = p;
            unsigned long slen = 0;
            while (*p && *p != '/') { p++; slen++; }
            if (slen == 2 && seg[0] == '.' && seg[1] == '.') {
                return (const char *)0;
            }
            if (*p == '/') p++;
        }
    }
    return name;
}

static char *join_path(const char *dir, const char *rel)
{
    unsigned long dlen = cstr_len(dir);
    unsigned long rlen = cstr_len(rel);
    int need_slash = (dlen > 0 && dir[dlen - 1] != '/' && rlen > 0);
    char *out = (char *)malloc(dlen + (unsigned long)need_slash + rlen + 1);
    unsigned long i, pos = 0;
    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < dlen; i++) out[pos++] = dir[i];
    if (need_slash) out[pos++] = '/';
    for (i = 0; i < rlen; i++) out[pos++] = rel[i];
    out[pos] = '\0';
    return out;
}

static int mkdir_p(char *path)
{
    unsigned long i;
    long r;
    for (i = 1; path[i] != '\0'; i++) {
        if (path[i] == '/') {
            path[i] = '\0';
            r = sys_mkdirat(AT_FDCWD, path, 0755);
            path[i] = '/';
            if (r < 0 && r != ERR_EEXIST) {
                return TAR_ERR_IO;
            }
        }
    }
    r = sys_mkdirat(AT_FDCWD, path, 0755);
    if (r < 0 && r != ERR_EEXIST) {
        return TAR_ERR_IO;
    }
    return TAR_OK;
}

static int ensure_parent_dir(char *full_path)
{
    unsigned long len = cstr_len(full_path);
    unsigned long slash = len;
    while (slash > 0 && full_path[slash - 1] != '/') {
        slash--;
    }
    if (slash <= 1) {
        return TAR_OK;
    }
    full_path[slash - 1] = '\0';
    {
        int rc = mkdir_p(full_path);
        full_path[slash - 1] = '/';
        return rc;
    }
}

static int write_all(long fd, const unsigned char *data, unsigned long len)
{
    unsigned long written = 0;
    while (written < len) {
        long n = write(fd, data + written, len - written);
        if (n < 0) {
            return TAR_ERR_IO;
        }
        written += (unsigned long)n;
    }
    return TAR_OK;
}

static int starts_with(const char *s, const char *prefix)
{
    while (*prefix) {
        if (*s++ != *prefix++) {
            return 0;
        }
    }
    return 1;
}

static int streq_tar(const char *a, const char *b)
{
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

/* Check whether a relative symlink target escapes above `parent_depth`. */
static int link_escapes_root(const char *target, long parent_depth)
{
    long depth = parent_depth;
    const char *p = target;

    if (!target || target[0] == '/') {
        return 1; /* absolute symlink escapes rootfs on host */
    }
    while (*p) {
        const char *seg = p;
        unsigned long slen = 0;
        while (*p && *p != '/') {
            p++;
            slen++;
        }
        if (slen == 0 || (slen == 1 && seg[0] == '.')) {
            /* no change */
        } else if (slen == 2 && seg[0] == '.' && seg[1] == '.') {
            depth--;
            if (depth < 0) {
                return 1;
            }
        } else {
            depth++;
        }
        if (*p == '/') {
            p++;
        }
    }
    return 0;
}

/* Reject traversing through any existing symlink component that escapes dest_dir. */
static int check_no_symlink_escape(const char *dest_dir, const char *rel)
{
    char *full = join_path(dest_dir, rel);
    unsigned long dlen = cstr_len(dest_dir);
    unsigned long start = dlen;
    unsigned long i;
    long depth = 0;
    char lbuf[4096];

    if (!full) {
        return TAR_ERR_NOMEM;
    }
    if (dlen > 0 && dest_dir[dlen - 1] != '/') {
        start++;
    }

    for (i = start; full[i] != '\0'; i++) {
        if (full[i] == '/' && i > start) {
            long r;
            full[i] = '\0';
            r = sys_readlinkat(AT_FDCWD, full, lbuf, sizeof(lbuf) - 1);
            if (r >= 0) {
                lbuf[r] = '\0';
                if (link_escapes_root(lbuf, depth)) {
                    full[i] = '/';
                    free(full);
                    return TAR_ERR_PATH;
                }
            }
            full[i] = '/';
            depth++;
        }
    }

    free(full);
    return TAR_OK;
}

/* Linux UAPI linux_dirent64 layout (identical on amd64, arm64, i386) */
struct tar_dirent64 {
    unsigned long long d_ino;
    long long          d_off;
    unsigned short     d_reclen;
    unsigned char      d_type;
    char               d_name[1];
};

static int clear_dir_contents(const char *dir_path, int depth);

static int rm_rf_path(const char *path, int depth)
{
    long r;
    if (depth > 64) {
        return TAR_ERR_IO;
    }
    r = sys_unlinkat(AT_FDCWD, path, 0);
    if (r == 0 || r == ERR_ENOENT) {
        return TAR_OK;
    }
    if (r == ERR_EISDIR) {
        int rc;
        (void)sys_fchmodat(AT_FDCWD, path, 0755);
        rc = clear_dir_contents(path, depth + 1);
        if (rc != TAR_OK) {
            return rc;
        }
        r = sys_unlinkat(AT_FDCWD, path, AT_REMOVEDIR);
        return (r == 0 || r == ERR_ENOENT) ? TAR_OK : TAR_ERR_IO;
    }
    return TAR_ERR_IO;
}

static int clear_dir_contents(const char *dir_path, int depth)
{
    unsigned char buf[4096];
    long fd;
    long nread;
    int rc = TAR_OK;

    if (depth > 64) {
        return TAR_ERR_IO;
    }
    (void)sys_fchmodat(AT_FDCWD, dir_path, 0755);
    fd = open(dir_path, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) {
        return (fd == ERR_ENOENT) ? TAR_OK : TAR_ERR_IO;
    }

    while ((nread = sys_getdents64(fd, buf, sizeof(buf))) > 0) {
        long pos = 0;
        while (pos < nread) {
            const struct tar_dirent64 *d = (const struct tar_dirent64 *)(buf + pos);
            const char *name = d->d_name;
            if (!streq_tar(name, ".") && !streq_tar(name, "..")) {
                char *child = join_path(dir_path, name);
                if (!child) {
                    (void)close(fd);
                    return TAR_ERR_NOMEM;
                }
                rc = rm_rf_path(child, depth + 1);
                free(child);
                if (rc != TAR_OK) {
                    (void)close(fd);
                    return rc;
                }
            }
            pos += (long)d->d_reclen;
        }
    }

    (void)close(fd);
    return (nread < 0) ? TAR_ERR_IO : TAR_OK;
}

struct extract_ctx {
    const char *dest_dir;
    int whiteouts_only;
};

static int extract_cb(const struct tar_entry *e, void *user)
{
    const struct extract_ctx *ctx = (const struct extract_ctx *)user;
    const char *dest_dir = ctx->dest_dir;
    const char *rel = sanitize_rel_path(e->name);
    char *full;
    const char *base;
    int is_whiteout;
    int rc = TAR_OK;

    if (!rel) {
        return TAR_ERR_PATH;
    }
    if (rel[0] == '\0') {
        return TAR_OK; /* root dir "." */
    }

    rc = check_no_symlink_escape(dest_dir, rel);
    if (rc != TAR_OK) {
        return rc;
    }

    /* Strip trailing '/' for path operations */
    full = join_path(dest_dir, rel);
    if (!full) {
        return TAR_ERR_NOMEM;
    }
    {
        unsigned long flen = cstr_len(full);
        while (flen > 1 && full[flen - 1] == '/') {
            full[--flen] = '\0';
        }
    }

    /* Find basename for OCI whiteout handling */
    base = full;
    {
        const char *p = full;
        while (*p) {
            if (*p == '/' && p[1] != '\0') {
                base = p + 1;
            }
            p++;
        }
    }

    is_whiteout = starts_with(base, ".wh.");
    if (ctx->whiteouts_only) {
        if (is_whiteout) {
            unsigned long dir_len = (unsigned long)(base - full);
            if (streq_tar(base, ".wh..wh..opq")) {
                char *parent = dup_bytes(full, dir_len > 1 ? dir_len - 1 : dir_len);
                if (!parent) {
                    free(full);
                    return TAR_ERR_NOMEM;
                }
                rc = clear_dir_contents(parent, 0);
                free(parent);
            } else if (!starts_with(base, ".wh..wh.")) {
                const char *target_name = base + 4;
                char *target = (char *)malloc(dir_len + cstr_len(target_name) + 1);
                if (!target) {
                    free(full);
                    return TAR_ERR_NOMEM;
                }
                {
                    unsigned long i;
                    for (i = 0; i < dir_len; i++) target[i] = full[i];
                    for (i = 0; target_name[i] != '\0'; i++) target[dir_len + i] = target_name[i];
                    target[dir_len + i] = '\0';
                }
                rc = rm_rf_path(target, 0);
                free(target);
            }
        }
        free(full);
        return rc;
    }

    if (is_whiteout) {
        free(full);
        return TAR_OK;
    }

    switch (e->type) {
        case TAR_DIR:
            rc = mkdir_p(full);
            if (rc == TAR_OK) {
                /* Keep u+rwx so lower-layer read-only dirs stay extractable rootless */
                (void)sys_fchmodat(AT_FDCWD, full, (long)(e->mode | 0700UL));
            }
            break;

        case TAR_REG: {
            long fd;
            rc = ensure_parent_dir(full);
            if (rc != TAR_OK) break;
            (void)sys_unlinkat(AT_FDCWD, full, 0);
            fd = create(full, (long)(e->mode ? (e->mode | 0600UL) : 0644UL));
            if (fd < 0) { rc = TAR_ERR_IO; break; }
            rc = write_all(fd, e->data, e->size);
            (void)close(fd);
            if (rc == TAR_OK && e->mode != 0) {
                (void)sys_fchmodat(AT_FDCWD, full, (long)e->mode);
            }
            break;
        }

        case TAR_SYMLINK: {
            rc = ensure_parent_dir(full);
            if (rc != TAR_OK) break;
            (void)sys_unlinkat(AT_FDCWD, full, 0);
            if (sys_symlinkat(e->linkname, AT_FDCWD, full) < 0) {
                rc = TAR_ERR_IO;
            }
            break;
        }

        case TAR_LINK: {
            const char *trel = sanitize_rel_path(e->linkname);
            char *target;
            if (!trel || trel[0] == '\0') { rc = TAR_ERR_PATH; break; }
            rc = check_no_symlink_escape(dest_dir, trel);
            if (rc != TAR_OK) break;
            rc = ensure_parent_dir(full);
            if (rc != TAR_OK) break;
            target = join_path(dest_dir, trel);
            if (!target) { rc = TAR_ERR_NOMEM; break; }
            (void)sys_unlinkat(AT_FDCWD, full, 0);
            if (sys_linkat(AT_FDCWD, target, AT_FDCWD, full, 0) < 0) {
                rc = TAR_ERR_IO;
            }
            free(target);
            break;
        }

        case TAR_CHAR:
        case TAR_BLOCK:
        case TAR_FIFO:
            /* Skip special device nodes / FIFOs for rootless extraction */
            break;
    }

    free(full);
    return rc;
}

int tar_extract(const void *data, unsigned long len, const char *dest_dir)
{
    struct extract_ctx ctx;
    char *root;
    int rc;
    if (!data || !dest_dir || dest_dir[0] == '\0') {
        return TAR_ERR_FORMAT;
    }
    root = dup_bytes(dest_dir, cstr_len(dest_dir));
    if (!root) {
        return TAR_ERR_NOMEM;
    }
    rc = mkdir_p(root);
    free(root);
    if (rc != TAR_OK) {
        return rc;
    }
    /* OCI semantics: apply whiteouts from this layer before extracting its entries */
    ctx.dest_dir = dest_dir;
    ctx.whiteouts_only = 1;
    rc = tar_iterate(data, len, extract_cb, &ctx);
    if (rc != TAR_OK) {
        return rc;
    }
    ctx.whiteouts_only = 0;
    return tar_iterate(data, len, extract_cb, &ctx);
}

int tar_extract_gzip(const void *gz_data, unsigned long gz_len, const char *dest_dir)
{
    unsigned char *raw = (unsigned char *)0;
    unsigned long raw_len = 0;
    int rc = gzip_decompress(gz_data, gz_len, &raw, &raw_len);
    if (rc != GZIP_OK) {
        return TAR_ERR_GZIP;
    }
    rc = tar_extract(raw, raw_len, dest_dir);
    free(raw);
    return rc;
}

int tar_extract_auto(const void *data, unsigned long len, const char *dest_dir)
{
    if (gzip_is_gzip(data, len)) {
        return tar_extract_gzip(data, len, dest_dir);
    }
    return tar_extract(data, len, dest_dir);
}

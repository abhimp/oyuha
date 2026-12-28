/*
 * oyuha: standalone freestanding rootless Linux container runtime & puller.
 * Zero libc, zero bash, zero Python.
 *
 * Uses libstd.a (syscalls, vDSO, allocator, file I/O, system/exec_cmd),
 * libjson.a, libsha.a, and libtar.a (gzip + tar).
 *
 * Calls `curl` or `wget` via exec_cmd() only on a cache miss (or --pull).
 *
 * Usage:
 *   oyuha [options] <image|rootfs_dir|rootfs.tgz> [cmd [args...]]
 *   oyuha has <rootfs_dir>
 *   oyuha images [--cache DIR]
 *   oyuha ps [--cache DIR]
 *   oyuha run [options] <rootfs_dir> [cmd [args...]]
 */

#include "std.h"
#include "net.h"
#include "json/json.h"
#include "sha/sha256.h"
#include "syscall/syscall.h"
#include "pull.h"
#include "unpack.h"
#include "state.h"
#include "pasta.h"

#define ERR_EACCES (-13)
#define ERR_EEXIST (-17)

#define NET_HOST  0
#define NET_NONE  1
#define NET_PASTA 2

static const char *net_mode_str(int mode)
{
    if (mode == NET_NONE) return "none";
    if (mode == NET_PASTA) return "pasta";
    return "host";
}

struct volume_mount {
    char *src;
    char *dst;
    int read_only;
};

static int streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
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

static void eprint(const char *s)
{
    unsigned long len = cstr_len(s);
    unsigned long written = 0;
    while (written < len) {
        long n = write(STDERR_FD, s + written, len - written);
        if (n <= 0) {
            break;
        }
        written += (unsigned long)n;
    }
}

static void eprint_long(long v)
{
    char buf[32];
    unsigned long u;
    unsigned long i = sizeof(buf) - 1;
    buf[i] = '\0';
    if (v < 0) {
        u = (unsigned long)(0L - v);
    } else {
        u = (unsigned long)v;
    }
    if (u == 0) {
        buf[--i] = '0';
    } else {
        while (u != 0) {
            buf[--i] = (char)('0' + (u % 10));
            u /= 10;
        }
    }
    if (v < 0) {
        buf[--i] = '-';
    }
    eprint(buf + i);
}

static char *join_path(const char *dir, const char *rel)
{
    unsigned long dlen = cstr_len(dir);
    unsigned long rlen = cstr_len(rel);
    int need_slash = (dlen > 0 && dir[dlen - 1] != '/' && rlen > 0 && rel[0] != '/');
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

static char *str_dup(const char *s)
{
    unsigned long len = cstr_len(s);
    char *out = (char *)malloc(len + 1);
    unsigned long i;
    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < len; i++) {
        out[i] = s[i];
    }
    out[len] = '\0';
    return out;
}

static int write_proc_file(const char *path, const char *data)
{
    long fd = open(path, O_WRONLY, 0);
    unsigned long len = cstr_len(data);
    long n;
    if (fd < 0) {
        return -1;
    }
    n = write(fd, data, len);
    (void)close(fd);
    return (n == (long)len) ? 0 : -1;
}

static unsigned long fmt_ulong(char *buf, unsigned long v)
{
    char tmp[32];
    unsigned long i = 0, j;
    if (v == 0) {
        buf[0] = '0';
        return 1;
    }
    while (v != 0) {
        tmp[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    for (j = 0; j < i; j++) {
        buf[j] = tmp[i - 1 - j];
    }
    return i;
}

static int write_id_map(const char *path, unsigned long host_id)
{
    char buf[64];
    unsigned long pos = 0;
    buf[pos++] = '0';
    buf[pos++] = ' ';
    pos += fmt_ulong(buf + pos, host_id);
    buf[pos++] = ' ';
    buf[pos++] = '1';
    buf[pos++] = '\n';
    buf[pos] = '\0';
    return write_proc_file(path, buf);
}

static int bring_up_loopback(void)
{
    return net_if_up("lo");
}

static void mkdir_ignore_exist(const char *path, long mode)
{
    (void)sys_mkdirat(AT_FDCWD, path, mode);
}

static void ensure_empty_file(const char *path)
{
    long fd;
    (void)sys_unlinkat(AT_FDCWD, path, 0);
    fd = create(path, 0644);
    if (fd >= 0) {
        (void)close(fd);
    }
}

static void setup_mounts(const char *rootfs)
{
    static const char *const devs[] = {
        "null", "zero", "full", "random", "urandom", "tty", (const char *)0
    };
    char *p_proc = join_path(rootfs, "proc");
    char *p_sys  = join_path(rootfs, "sys");
    char *p_dev  = join_path(rootfs, "dev");
    char *p_pts  = join_path(rootfs, "dev/pts");
    char *p_shm  = join_path(rootfs, "dev/shm");
    char *p_tmp  = join_path(rootfs, "tmp");
    char *p_fd   = join_path(rootfs, "dev/fd");
    char *p_in   = join_path(rootfs, "dev/stdin");
    char *p_out  = join_path(rootfs, "dev/stdout");
    char *p_err  = join_path(rootfs, "dev/stderr");
    char *p_ptmx = join_path(rootfs, "dev/ptmx");
    unsigned long i;

    (void)sys_mount((const char *)0, "/", (const char *)0, MS_REC | MS_PRIVATE, (const void *)0);

    mkdir_ignore_exist(p_proc, 0755);
    mkdir_ignore_exist(p_sys, 0755);
    mkdir_ignore_exist(p_dev, 0755);
    mkdir_ignore_exist(p_pts, 0755);
    mkdir_ignore_exist(p_shm, 01777);
    mkdir_ignore_exist(p_tmp, 01777);

    if (sys_mount("proc", p_proc, "proc", 0, (const void *)0) < 0) {
        eprint("oyuha: warning: mount /proc failed\n");
    }

    if (sys_mount("/sys", p_sys, (const char *)0, MS_BIND | MS_REC, (const void *)0) == 0) {
        (void)sys_mount((const char *)0, p_sys, (const char *)0, MS_REC | MS_SLAVE, (const void *)0);
        (void)sys_mount((const char *)0, p_sys, (const char *)0, MS_BIND | MS_REMOUNT | MS_RDONLY | MS_REC, (const void *)0);
    } else {
        (void)sys_mount("/sys", p_sys, (const char *)0, MS_BIND, (const void *)0);
        (void)sys_mount((const char *)0, p_sys, (const char *)0, MS_BIND | MS_REMOUNT | MS_RDONLY, (const void *)0);
    }

    for (i = 0; devs[i]; i++) {
        char *src = join_path("/dev", devs[i]);
        char *dst = join_path(p_dev, devs[i]);
        if (src && dst && sys_faccessat(AT_FDCWD, src, F_OK, 0) == 0) {
            ensure_empty_file(dst);
            (void)sys_mount(src, dst, (const char *)0, MS_BIND, (const void *)0);
        }
        free(src);
        free(dst);
    }

    (void)sys_unlinkat(AT_FDCWD, p_fd, 0);
    (void)sys_symlinkat("/proc/self/fd", AT_FDCWD, p_fd);
    (void)sys_unlinkat(AT_FDCWD, p_in, 0);
    (void)sys_symlinkat("/proc/self/fd/0", AT_FDCWD, p_in);
    (void)sys_unlinkat(AT_FDCWD, p_out, 0);
    (void)sys_symlinkat("/proc/self/fd/1", AT_FDCWD, p_out);
    (void)sys_unlinkat(AT_FDCWD, p_err, 0);
    (void)sys_symlinkat("/proc/self/fd/2", AT_FDCWD, p_err);

    (void)sys_mount("tmpfs", p_shm, "tmpfs", 0, "mode=1777");
    if (sys_mount("devpts", p_pts, "devpts", 0, "newinstance,ptmxmode=0666") == 0) {
        (void)sys_unlinkat(AT_FDCWD, p_ptmx, 0);
        (void)sys_symlinkat("pts/ptmx", AT_FDCWD, p_ptmx);
    }

    free(p_proc);
    free(p_sys);
    free(p_dev);
    free(p_pts);
    free(p_shm);
    free(p_tmp);
    free(p_fd);
    free(p_in);
    free(p_out);
    free(p_err);
    free(p_ptmx);
}

static char *read_file_all(const char *path, unsigned long *out_len)
{
    long fd = open(path, O_RDONLY, 0);
    long sz;
    char *buf;
    unsigned long got = 0;

    if (fd < 0) {
        return (char *)0;
    }
    sz = seek(fd, 0, SEEK_END);
    if (sz < 0) {
        (void)close(fd);
        return (char *)0;
    }
    (void)seek(fd, 0, SEEK_SET);
    buf = (char *)malloc((unsigned long)sz + 1);
    if (!buf) {
        (void)close(fd);
        return (char *)0;
    }
    while (got < (unsigned long)sz) {
        long n = read(fd, buf + got, (unsigned long)sz - got);
        if (n <= 0) {
            free(buf);
            (void)close(fd);
            return (char *)0;
        }
        got += (unsigned long)n;
    }
    buf[got] = '\0';
    (void)close(fd);
    *out_len = got;
    return buf;
}

static int has_env_key(char **envp, unsigned long env_len, const char *key)
{
    unsigned long klen = cstr_len(key);
    unsigned long i;
    for (i = 0; i < env_len; i++) {
        const char *e = envp[i];
        unsigned long j = 0;
        while (j < klen && e[j] == key[j]) j++;
        if (j == klen && e[j] == '=') {
            return 1;
        }
    }
    return 0;
}

static const char *get_env_val(char **envp, unsigned long env_len, const char *key)
{
    unsigned long klen = cstr_len(key);
    unsigned long i;
    for (i = 0; i < env_len; i++) {
        const char *e = envp[i];
        unsigned long j = 0;
        while (j < klen && e[j] == key[j]) j++;
        if (j == klen && e[j] == '=') {
            return e + klen + 1;
        }
    }
    return (const char *)0;
}

static const char *host_env_val(const char *key)
{
    char **hep = std_envp();
    unsigned long klen = cstr_len(key);
    if (!hep) {
        return (const char *)0;
    }
    while (*hep) {
        const char *e = *hep;
        unsigned long j = 0;
        while (j < klen && e[j] == key[j]) j++;
        if (j == klen && e[j] == '=') {
            return e + klen + 1;
        }
        hep++;
    }
    return (const char *)0;
}

static char *default_cache_dir(void)
{
    const char *xdg = host_env_val("XDG_CACHE_HOME");
    const char *home;
    if (xdg && xdg[0] != '\0') {
        return join_path(xdg, "oyuha");
    }
    home = host_env_val("HOME");
    if (home && home[0] != '\0') {
        return join_path(home, ".cache/oyuha");
    }
    return str_dup("/tmp/oyuha-cache");
}

static void push_str(char ***arr, unsigned long *len, unsigned long *cap, char *s)
{
    if (*len + 1 >= *cap) {
        unsigned long ncap = (*cap == 0) ? 16 : (*cap * 2);
        char **na = (char **)realloc(*arr, ncap * sizeof(char *));
        if (!na) {
            free(s);
            return;
        }
        *arr = na;
        *cap = ncap;
    }
    (*arr)[(*len)++] = s;
    (*arr)[*len] = (char *)0;
}

static int exec_in_path(char *const argv[], char *const envp[], const char *path_env)
{
    const char *prog = argv[0];
    unsigned long i;
    int saw_eacces = 0;

    for (i = 0; prog[i] != '\0'; i++) {
        if (prog[i] == '/') {
            long r = sys_execve(prog, argv, envp);
            return (r == ERR_EACCES) ? 126 : 127;
        }
    }

    if (!path_env) {
        path_env = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
    }

    {
        const char *p = path_env;
        for (;;) {
            const char *seg = p;
            unsigned long slen = 0;
            unsigned long plen = cstr_len(prog);
            char *cand;
            unsigned long pos = 0;
            long r;

            while (*p && *p != ':') { p++; slen++; }

            cand = (char *)malloc((slen ? slen : 1) + 1 + plen + 1);
            if (!cand) {
                return 127;
            }
            if (slen == 0) {
                cand[pos++] = '.';
            } else {
                for (i = 0; i < slen; i++) cand[pos++] = seg[i];
            }
            if (cand[pos - 1] != '/') cand[pos++] = '/';
            for (i = 0; i < plen; i++) cand[pos++] = prog[i];
            cand[pos] = '\0';

            r = sys_execve(cand, argv, envp);
            free(cand);
            if (r == ERR_EACCES) {
                saw_eacces = 1;
            }

            if (*p == '\0') {
                break;
            }
            p++;
        }
    }

    return saw_eacces ? 126 : 127;
}

static int path_exists(const char *path)
{
    return sys_faccessat(AT_FDCWD, path, F_OK, 0) == 0;
}

static int is_dir_path(const char *path)
{
    long fd = open(path, O_RDONLY | O_DIRECTORY, 0);
    if (fd >= 0) {
        (void)close(fd);
        return 1;
    }
    return 0;
}

static int ends_with(const char *s, const char *suffix)
{
    unsigned long slen = cstr_len(s);
    unsigned long xlen = cstr_len(suffix);
    unsigned long i;
    if (xlen > slen) {
        return 0;
    }
    for (i = 0; i < xlen; i++) {
        if (s[slen - xlen + i] != suffix[i]) {
            return 0;
        }
    }
    return 1;
}

static int is_local_tarball(const char *path)
{
    if (!path_exists(path) || is_dir_path(path)) {
        return 0;
    }
    return ends_with(path, ".tar.gz") ||
           ends_with(path, ".tgz") ||
           ends_with(path, ".tar");
}

static int sha256_file_hex(const char *path, char out_hex[SHA256_HEX_SIZE])
{
    unsigned char buf[8192];
    struct sha256_ctx ctx;
    unsigned char digest[SHA256_DIGEST_SIZE];
    long fd = open(path, O_RDONLY, 0);
    long n;

    if (fd < 0) {
        return -1;
    }
    sha256_init(&ctx);
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        sha256_update(&ctx, buf, (unsigned long)n);
    }
    (void)close(fd);
    if (n < 0) {
        return -1;
    }
    sha256_final(&ctx, digest);
    sha256_hex(digest, out_hex);
    return 0;
}

static void print_usage(int fd)
{
    const char *msg =
        "usage:\n"
        "  oyuha [options] <image|rootfs_dir|rootfs.tgz> [cmd [args...]]\n"
        "  oyuha create [options] <image|rootfs_dir|rootfs.tgz> [cmd [args...]]\n"
        "  oyuha run [options] <image|rootfs_dir|rootfs.tgz> [cmd [args...]]\n"
        "  oyuha start [--cache DIR] <id> [cmd [args...]]\n"
        "  oyuha stop [--cache DIR] <id>\n"
        "  oyuha rm [--cache DIR] [-f|--force] <id> [id...]\n"
        "  oyuha ps [-a|--all] [-q|--quiet] [--cache DIR]\n"
        "  oyuha images [--cache DIR]\n"
        "  oyuha has <rootfs_dir>\n"
        "\n"
        "options:\n"
        "  --rm              Remove container and writable layer after exit\n"
        "  --net=host|none|pasta  Network mode (default: host)\n"
        "  --cache DIR       Cache directory (default: ~/.cache/oyuha)\n"
        "  --pull            Force re-pulling from registry\n"
        "  --hostname NAME   Override container hostname\n"
        "  --config FILE     Path to OCI image config JSON\n"
        "  -v, --volume SPEC Bind mount host:container[:ro|rw] (repeatable)\n"
        "  -h, --help        Show this help message\n";
    unsigned long len = cstr_len(msg);
    unsigned long w = 0;
    while (w < len) {
        long n = write(fd, msg + w, len - w);
        if (n <= 0) break;
        w += (unsigned long)n;
    }
}

static void free_str_list(char **arr, unsigned long len)
{
    unsigned long i;
    if (!arr) {
        return;
    }
    for (i = 0; i < len; i++) {
        free(arr[i]);
    }
    free(arr);
}

static char *dup_range(const char *s, unsigned long len)
{
    char *out = (char *)malloc(len + 1);
    unsigned long i;
    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < len; i++) {
        out[i] = s[i];
    }
    out[len] = '\0';
    return out;
}

static int has_dotdot_component(const char *path)
{
    const char *p = path;
    while (*p) {
        const char *seg;
        unsigned long slen = 0;
        while (*p == '/') p++;
        seg = p;
        while (*p && *p != '/') {
            p++;
            slen++;
        }
        if (slen == 2 && seg[0] == '.' && seg[1] == '.') {
            return 1;
        }
    }
    return 0;
}

static void free_volumes(struct volume_mount *vols, unsigned long len)
{
    unsigned long i;
    if (!vols) {
        return;
    }
    for (i = 0; i < len; i++) {
        free(vols[i].src);
        free(vols[i].dst);
    }
    free(vols);
}

static int parse_and_push_volume(struct volume_mount **vols, unsigned long *len,
                                 unsigned long *cap, const char *spec)
{
    unsigned long slen = cstr_len(spec);
    unsigned long c1 = slen;
    unsigned long c2 = slen;
    unsigned long i;
    const char *src_p;
    const char *dst_p;
    unsigned long src_len;
    unsigned long dst_len;
    const char *dst_trim;
    unsigned long dst_trim_len;
    int read_only = 0;
    struct volume_mount v;

    for (i = 0; i < slen; i++) {
        if (spec[i] == ':') {
            c1 = i;
            break;
        }
    }
    if (c1 == 0 || c1 >= slen) {
        eprint("oyuha: invalid volume spec (expected host:container[:ro|rw]): ");
        eprint(spec);
        eprint("\n");
        return -1;
    }

    for (i = c1 + 1; i < slen; i++) {
        if (spec[i] == ':') {
            c2 = i;
            break;
        }
    }

    src_p = spec;
    src_len = c1;
    dst_p = spec + c1 + 1;
    dst_len = (c2 < slen) ? (c2 - (c1 + 1)) : (slen - (c1 + 1));

    if (c2 < slen) {
        const char *mode = spec + c2 + 1;
        if (streq(mode, "ro")) {
            read_only = 1;
        } else if (streq(mode, "rw")) {
            read_only = 0;
        } else {
            eprint("oyuha: invalid volume mode (use ro or rw): ");
            eprint(spec);
            eprint("\n");
            return -1;
        }
    }

    if (dst_len == 0 || dst_p[0] != '/') {
        eprint("oyuha: volume container path must be absolute: ");
        eprint(spec);
        eprint("\n");
        return -1;
    }

    dst_trim = dst_p;
    dst_trim_len = dst_len;
    while (dst_trim_len > 0 && dst_trim[0] == '/') {
        dst_trim++;
        dst_trim_len--;
    }
    while (dst_trim_len > 0 && dst_trim[dst_trim_len - 1] == '/') {
        dst_trim_len--;
    }
    if (dst_trim_len == 0) {
        eprint("oyuha: cannot mount volume directly on '/': ");
        eprint(spec);
        eprint("\n");
        return -1;
    }

    v.src = dup_range(src_p, src_len);
    v.dst = dup_range(dst_trim, dst_trim_len);
    v.read_only = read_only;
    if (!v.src || !v.dst) {
        free(v.src);
        free(v.dst);
        return -1;
    }
    if (has_dotdot_component(v.dst)) {
        eprint("oyuha: volume container path must not contain '..': ");
        eprint(spec);
        eprint("\n");
        free(v.src);
        free(v.dst);
        return -1;
    }

    if (*len == *cap) {
        unsigned long ncap = (*cap == 0) ? 4 : (*cap * 2);
        struct volume_mount *nv = (struct volume_mount *)realloc(*vols, ncap * sizeof(*nv));
        if (!nv) {
            free(v.src);
            free(v.dst);
            return -1;
        }
        *vols = nv;
        *cap = ncap;
    }
    (*vols)[(*len)++] = v;
    return 0;
}

static int mkdir_p(const char *path)
{
    char *tmp = str_dup(path);
    unsigned long i;
    long r;
    if (!tmp) {
        return -1;
    }
    for (i = 1; tmp[i] != '\0'; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            r = sys_mkdirat(AT_FDCWD, tmp, 0755);
            tmp[i] = '/';
            if (r < 0 && r != ERR_EEXIST) {
                free(tmp);
                return -1;
            }
        }
    }
    r = sys_mkdirat(AT_FDCWD, tmp, 0755);
    free(tmp);
    return (r < 0 && r != ERR_EEXIST) ? -1 : 0;
}

static int ensure_parent_dir_path(char *full_path)
{
    unsigned long len = cstr_len(full_path);
    unsigned long slash = len;
    while (slash > 0 && full_path[slash - 1] != '/') {
        slash--;
    }
    if (slash <= 1) {
        return 0;
    }
    full_path[slash - 1] = '\0';
    {
        int rc = mkdir_p(full_path);
        full_path[slash - 1] = '/';
        return rc;
    }
}

static int setup_volumes(const char *rootfs, const struct volume_mount *vols,
                         unsigned long vol_len)
{
    unsigned long i;

    for (i = 0; i < vol_len; i++) {
        const struct volume_mount *v = &vols[i];
        char *target = join_path(rootfs, v->dst);
        long dfd;
        int is_dir;

        if (!target) {
            return -1;
        }

        dfd = open(v->src, O_RDONLY | O_DIRECTORY, 0);
        if (dfd >= 0) {
            (void)close(dfd);
            is_dir = 1;
        } else {
            is_dir = 0;
        }

        if (is_dir) {
            if (mkdir_p(target) != 0) {
                eprint("oyuha: failed to create volume target dir: /");
                eprint(v->dst);
                eprint("\n");
                free(target);
                return -1;
            }
        } else {
            if (ensure_parent_dir_path(target) != 0) {
                eprint("oyuha: failed to create parent dir for volume: /");
                eprint(v->dst);
                eprint("\n");
                free(target);
                return -1;
            }
            if (!path_exists(target)) {
                long fd = create(target, 0644);
                if (fd < 0) {
                    eprint("oyuha: failed to create volume target file: /");
                    eprint(v->dst);
                    eprint("\n");
                    free(target);
                    return -1;
                }
                (void)close(fd);
            }
        }

        if (sys_mount(v->src, target, (const char *)0, MS_BIND | MS_REC, (const void *)0) < 0) {
            eprint("oyuha: failed to bind mount volume: ");
            eprint(v->src);
            eprint(" -> /");
            eprint(v->dst);
            eprint("\n");
            free(target);
            return -1;
        }
        (void)sys_mount((const char *)0, target, (const char *)0, MS_REC | MS_SLAVE, (const void *)0);
        if (v->read_only) {
            if (sys_mount((const char *)0, target, (const char *)0,
                          MS_BIND | MS_REMOUNT | MS_RDONLY | MS_REC, (const void *)0) < 0 &&
                sys_mount((const char *)0, target, (const char *)0,
                          MS_BIND | MS_REMOUNT | MS_RDONLY, (const void *)0) < 0) {
                eprint("oyuha: failed to remount volume read-only: /");
                eprint(v->dst);
                eprint("\n");
                free(target);
                return -1;
            }
        }

        free(target);
    }

    return 0;
}

static int switch_root(const char *rootfs)
{
    char *old_root = join_path(rootfs, ".oyuha_old_root");
    int used_pivot = 0;

    if (old_root &&
        sys_mount(rootfs, rootfs, (const char *)0, MS_BIND | MS_REC, (const void *)0) == 0) {
        mkdir_ignore_exist(old_root, 0700);
        if (sys_pivot_root(rootfs, old_root) == 0) {
            used_pivot = 1;
        }
    }
    free(old_root);

    if (used_pivot) {
        if (sys_chdir("/") < 0) {
            return -1;
        }
        (void)sys_umount2("/.oyuha_old_root", MNT_DETACH);
        (void)sys_unlinkat(AT_FDCWD, "/.oyuha_old_root", AT_REMOVEDIR);
        return 0;
    }

    /* Fallback if pivot_root is unavailable in this environment */
    return sys_chroot(rootfs);
}

static char *format_image_label(const struct oyuha_image_ref *ref)
{
    const char *sep = starts_with(ref->ref, "sha256:") ? "@" : ":";
    unsigned long lreg = cstr_len(ref->registry);
    unsigned long lrepo = cstr_len(ref->repo);
    unsigned long lsep = cstr_len(sep);
    unsigned long lref = cstr_len(ref->ref);
    char *out = (char *)malloc(lreg + 1 + lrepo + lsep + lref + 1);
    unsigned long i, p = 0;

    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < lreg; i++) out[p++] = ref->registry[i];
    out[p++] = '/';
    for (i = 0; i < lrepo; i++) out[p++] = ref->repo[i];
    for (i = 0; i < lsep; i++) out[p++] = sep[i];
    for (i = 0; i < lref; i++) out[p++] = ref->ref[i];
    out[p] = '\0';
    return out;
}

static char *abs_path(const char *path)
{
    char cwd[4096];
    long r;

    if (!path || path[0] == '\0') {
        return (char *)0;
    }
    if (path[0] == '/') {
        return str_dup(path);
    }
    r = sys_getcwd(cwd, sizeof(cwd));
    if (r < 0) {
        return str_dup(path);
    }
    /* Strip leading "./" when joining with cwd */
    while (path[0] == '.' && path[1] == '/') {
        path += 2;
    }
    if (path[0] == '\0' || (path[0] == '.' && path[1] == '\0')) {
        return str_dup(cwd);
    }
    return join_path(cwd, path);
}

static int has_overlay_bad_char(const char *s)
{
    unsigned long i;
    for (i = 0; s[i] != '\0'; i++) {
        if (s[i] == ',' || s[i] == ':') {
            return 1;
        }
    }
    return 0;
}

/* Mount rootless overlayfs (requires Linux >= 5.11 for userxattr).
 * Keeps image rootfs (lower) strictly immutable; all writes go to upper. */
static int mount_overlay(const char *lower, const char *upper,
                         const char *work, const char *merged)
{
    const char *p1 = "lowerdir=";
    const char *p2 = ",upperdir=";
    const char *p3 = ",workdir=";
    const char *p4 = ",userxattr";
    unsigned long len;
    char *opts;
    unsigned long pos = 0;
    unsigned long i;
    long r;

    if (has_overlay_bad_char(lower) ||
        has_overlay_bad_char(upper) ||
        has_overlay_bad_char(work)) {
        eprint("oyuha: overlayfs path must not contain ',' or ':'\n");
        return -1;
    }

    len = cstr_len(p1) + cstr_len(lower) +
          cstr_len(p2) + cstr_len(upper) +
          cstr_len(p3) + cstr_len(work) +
          cstr_len(p4);
    opts = (char *)malloc(len + 1);
    if (!opts) {
        return -1;
    }
    for (i = 0; p1[i]; i++) opts[pos++] = p1[i];
    for (i = 0; lower[i]; i++) opts[pos++] = lower[i];
    for (i = 0; p2[i]; i++) opts[pos++] = p2[i];
    for (i = 0; upper[i]; i++) opts[pos++] = upper[i];
    for (i = 0; p3[i]; i++) opts[pos++] = p3[i];
    for (i = 0; work[i]; i++) opts[pos++] = work[i];
    for (i = 0; p4[i]; i++) opts[pos++] = p4[i];
    opts[pos] = '\0';

    r = sys_mount("overlay", merged, "overlay", 0, opts);
    free(opts);
    if (r < 0) {
        eprint("oyuha: overlayfs mount failed (requires Linux >= 5.11, errno ");
        eprint_long(-r);
        eprint(")\n");
        return -1;
    }
    return 0;
}

static char **build_vol_specs(const struct volume_mount *vols, unsigned long vol_len)
{
    char **specs;
    unsigned long i;

    if (vol_len == 0) {
        return (char **)0;
    }
    specs = (char **)calloc(vol_len, sizeof(char *));
    if (!specs) {
        return (char **)0;
    }
    for (i = 0; i < vol_len; i++) {
        char *asrc = abs_path(vols[i].src);
        const char *mode = vols[i].read_only ? ":ro" : ":rw";
        unsigned long ls, ld, lm;
        char *s;
        unsigned long p = 0, j;

        if (!asrc) {
            free_str_list(specs, vol_len);
            return (char **)0;
        }
        ls = cstr_len(asrc);
        ld = cstr_len(vols[i].dst);
        lm = cstr_len(mode);
        s = (char *)malloc(ls + 1 + 1 + ld + lm + 1);
        if (!s) {
            free(asrc);
            free_str_list(specs, vol_len);
            return (char **)0;
        }
        for (j = 0; j < ls; j++) s[p++] = asrc[j];
        s[p++] = ':';
        s[p++] = '/';
        for (j = 0; j < ld; j++) s[p++] = vols[i].dst[j];
        for (j = 0; j < lm; j++) s[p++] = mode[j];
        s[p] = '\0';
        free(asrc);
        specs[i] = s;
    }
    return specs;
}

static int run_container(struct state_container *ct, const char *cache_dir,
                         int override_argc, char **override_argv)
{
    char **envp = (char **)0;
    unsigned long env_len = 0, env_cap = 0;
    char **cmd_argv = (char **)0;
    unsigned long cmd_len = 0, cmd_cap = 0;
    struct volume_mount *vols = (struct volume_mount *)0;
    unsigned long vol_len = 0, vol_cap = 0;
    char *workdir = (char *)0;
    char *pasta_bin = (char *)0;
    struct json_value *cfg_doc = (struct json_value *)0;
    int net_mode = NET_HOST;
    const char *hostname = ct->hostname ? ct->hostname : "oyuha";
    const char *lower = ct->rootfs;
    const char *merged = ct->merged_dir;
    unsigned long host_uid, host_gid;
    long ns_flags;
    long pid;
    int status = 0;
    int rc = 1;
    int in_pasta_wrapper = 0;
    unsigned long k;

    if (ct->net) {
        if (streq(ct->net, "none")) {
            net_mode = NET_NONE;
        } else if (streq(ct->net, "pasta")) {
            net_mode = NET_PASTA;
        }
    }

    if (!path_exists(lower)) {
        eprint("oyuha: rootfs not found: ");
        eprint(lower);
        eprint("\n");
        return 1;
    }

    for (k = 0; k < ct->vol_count; k++) {
        if (parse_and_push_volume(&vols, &vol_len, &vol_cap, ct->vols[k]) != 0) {
            free_volumes(vols, vol_len);
            return 1;
        }
    }
    for (k = 0; k < vol_len; k++) {
        if (!path_exists(vols[k].src)) {
            eprint("oyuha: volume source not found: ");
            eprint(vols[k].src);
            eprint("\n");
            free_volumes(vols, vol_len);
            return 1;
        }
    }

    if (ct->config && ct->config[0] != '\0') {
        unsigned long cfg_len = 0;
        char *cfg_buf = read_file_all(ct->config, &cfg_len);
        if (cfg_buf) {
            cfg_doc = json_parse(cfg_buf, cfg_len);
            free(cfg_buf);
        }
    }

    if (cfg_doc) {
        const struct json_value *inner = json_get(cfg_doc, "config");
        const struct json_value *sec = inner ? inner : cfg_doc;
        const struct json_value *jenv = json_get(sec, "Env");
        const struct json_value *jwd  = json_get(sec, "WorkingDir");
        const struct json_value *jep  = json_get(sec, "Entrypoint");
        const struct json_value *jcmd = json_get(sec, "Cmd");

        if (jenv && jenv->type == JSON_ARRAY) {
            for (k = 0; k < jenv->v.arr.len; k++) {
                const struct json_value *it = json_at(jenv, k);
                if (it && it->type == JSON_STRING) {
                    push_str(&envp, &env_len, &env_cap, str_dup(it->v.str.ptr));
                }
            }
        }
        if (jwd && jwd->type == JSON_STRING && jwd->v.str.len > 0) {
            workdir = str_dup(jwd->v.str.ptr);
        }
        if (override_argc == 0 && ct->argc == 0) {
            if (jep && jep->type == JSON_ARRAY) {
                for (k = 0; k < jep->v.arr.len; k++) {
                    const struct json_value *it = json_at(jep, k);
                    if (it && it->type == JSON_STRING) {
                        push_str(&cmd_argv, &cmd_len, &cmd_cap, str_dup(it->v.str.ptr));
                    }
                }
            }
            if (jcmd && jcmd->type == JSON_ARRAY) {
                for (k = 0; k < jcmd->v.arr.len; k++) {
                    const struct json_value *it = json_at(jcmd, k);
                    if (it && it->type == JSON_STRING) {
                        push_str(&cmd_argv, &cmd_len, &cmd_cap, str_dup(it->v.str.ptr));
                    }
                }
            }
        }
        json_free(cfg_doc);
    }

    if (override_argc > 0) {
        int i;
        for (i = 0; i < override_argc; i++) {
            push_str(&cmd_argv, &cmd_len, &cmd_cap, str_dup(override_argv[i]));
        }
    } else {
        for (k = 0; k < ct->argc; k++) {
            push_str(&cmd_argv, &cmd_len, &cmd_cap, str_dup(ct->argv[k]));
        }
    }
    if (cmd_len == 0) {
        push_str(&cmd_argv, &cmd_len, &cmd_cap, str_dup("/bin/sh"));
    }

    /* Persist effective argv if not yet saved (e.g. from OCI Entrypoint/Cmd or default /bin/sh) */
    if (ct->argc == 0 && cmd_len > 0) {
        free_str_list(ct->argv, ct->argc);
        ct->argv = (char **)calloc(cmd_len, sizeof(char *));
        if (ct->argv) {
            ct->argc = cmd_len;
            for (k = 0; k < cmd_len; k++) {
                ct->argv[k] = str_dup(cmd_argv[k]);
            }
        }
    }

    if (!has_env_key(envp, env_len, "PATH")) {
        push_str(&envp, &env_len, &env_cap,
                 str_dup("PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"));
    }
    if (!has_env_key(envp, env_len, "HOME")) {
        push_str(&envp, &env_len, &env_cap, str_dup("HOME=/root"));
    }
    if (!has_env_key(envp, env_len, "TERM")) {
        const char *hterm = host_env_val("TERM");
        const char *tval = hterm ? hterm : "xterm";
        unsigned long tlen = cstr_len(tval);
        char *tentry = (char *)malloc(5 + tlen + 1);
        if (tentry) {
            tentry[0] = 'T'; tentry[1] = 'E'; tentry[2] = 'R'; tentry[3] = 'M'; tentry[4] = '=';
            for (k = 0; k < tlen; k++) tentry[5 + k] = tval[k];
            tentry[5 + tlen] = '\0';
            push_str(&envp, &env_len, &env_cap, tentry);
        }
    }
    if (!workdir) {
        workdir = str_dup("/");
    }

    host_uid = (unsigned long)sys_getuid();
    host_gid = (unsigned long)sys_getgid();

    ns_flags = CLONE_NEWNS | CLONE_NEWCGROUP | CLONE_NEWUTS | CLONE_NEWIPC | CLONE_NEWPID;
    if (host_uid != 0) {
        ns_flags |= CLONE_NEWUSER;
    }
    if (net_mode == NET_NONE || net_mode == NET_PASTA) {
        ns_flags |= CLONE_NEWNET;
    }

    if (net_mode == NET_PASTA) {
        int ready_pipe[2];
        int go_pipe[2];
        long setup_pid;
        char sig = 'E';

        /* Resolve/cache pasta while parent is still on the host network */
        pasta_bin = pasta_resolve(cache_dir);
        if (!pasta_bin) {
            goto out;
        }
        if (sys_pipe2(ready_pipe, 0) < 0) {
            eprint("oyuha: pipe2 failed\n");
            goto out;
        }
        if (sys_pipe2(go_pipe, 0) < 0) {
            (void)close(ready_pipe[0]);
            (void)close(ready_pipe[1]);
            eprint("oyuha: pipe2 failed\n");
            goto out;
        }

        setup_pid = sys_fork();
        if (setup_pid < 0) {
            (void)close(ready_pipe[0]);
            (void)close(ready_pipe[1]);
            (void)close(go_pipe[0]);
            (void)close(go_pipe[1]);
            eprint("oyuha: fork failed\n");
            goto out;
        }

        if (setup_pid > 0) {
            /* Host parent: stays in host userns + host netns and attaches pasta */
            int p_ok = 0;
            (void)close(ready_pipe[1]);
            (void)close(go_pipe[0]);

            if (read(ready_pipe[0], &sig, 1) == 1 && sig == 'R') {
                if (pasta_attach(pasta_bin, setup_pid) == 0) {
                    p_ok = 1;
                } else {
                    eprint("oyuha: pasta failed to configure container network\n");
                }
            }
            (void)close(ready_pipe[0]);

            sig = p_ok ? 'G' : 'E';
            (void)write(go_pipe[1], &sig, 1);
            (void)close(go_pipe[1]);

            ct->pid = setup_pid;
            ct->running = 1;
            ct->has_exit_code = 0;
            (void)state_save_container(ct);

            while (sys_wait4(setup_pid, &status, 0, (void *)0) < 0) {
                /* retry if interrupted */
            }
            if ((status & 0x7F) == 0) {
                rc = (status >> 8) & 0xFF;
            } else {
                rc = 128 + (status & 0x7F);
            }

            ct->running = 0;
            ct->pid = 0;
            ct->has_exit_code = 1;
            ct->exit_code = rc;
            (void)state_save_container(ct);
            goto out;
        }

        /* Wrapper child: enters new user+net ns, signals host parent, waits for pasta */
        in_pasta_wrapper = 1;
        (void)close(ready_pipe[0]);
        (void)close(go_pipe[1]);

        if (sys_unshare(ns_flags) < 0) {
            eprint("oyuha: unshare failed (rootless requires unprivileged user namespaces)\n");
            eprint("  check: sysctl kernel.unprivileged_userns_clone\n");
            eprint("  check: sysctl kernel.apparmor_restrict_unprivileged_userns\n");
            sig = 'E';
            (void)write(ready_pipe[1], &sig, 1);
            (void)close(ready_pipe[1]);
            (void)close(go_pipe[0]);
            sys_exit(125);
        }
        if (host_uid != 0) {
            (void)write_proc_file("/proc/self/setgroups", "deny\n");
            if (write_id_map("/proc/self/uid_map", host_uid) != 0 ||
                write_id_map("/proc/self/gid_map", host_gid) != 0) {
                eprint("oyuha: failed to write uid_map/gid_map\n");
                sig = 'E';
                (void)write(ready_pipe[1], &sig, 1);
                (void)close(ready_pipe[1]);
                (void)close(go_pipe[0]);
                sys_exit(125);
            }
        }

        sig = 'R';
        (void)write(ready_pipe[1], &sig, 1);
        (void)close(ready_pipe[1]);

        sig = 'E';
        if (read(go_pipe[0], &sig, 1) != 1 || sig != 'G') {
            (void)close(go_pipe[0]);
            sys_exit(125);
        }
        (void)close(go_pipe[0]);
    } else {
        if (sys_unshare(ns_flags) < 0) {
            eprint("oyuha: unshare failed (rootless requires unprivileged user namespaces)\n");
            eprint("  check: sysctl kernel.unprivileged_userns_clone\n");
            eprint("  check: sysctl kernel.apparmor_restrict_unprivileged_userns\n");
            goto out;
        }

        if (host_uid != 0) {
            (void)write_proc_file("/proc/self/setgroups", "deny\n");
            if (write_id_map("/proc/self/uid_map", host_uid) != 0 ||
                write_id_map("/proc/self/gid_map", host_gid) != 0) {
                eprint("oyuha: failed to write uid_map/gid_map\n");
                goto out;
            }
        }
    }

    pid = sys_fork();
    if (pid < 0) {
        eprint("oyuha: fork failed\n");
        if (in_pasta_wrapper) {
            sys_exit(125);
        }
        goto out;
    }

    if (pid == 0) {
        int child_rc;
        const char *path_env = get_env_val(envp, env_len, "PATH");

        (void)sys_sethostname(hostname, cstr_len(hostname));

        if (net_mode == NET_NONE || net_mode == NET_PASTA) {
            (void)bring_up_loopback();
        }

        /* Isolate mount propagation before mounting overlayfs onto merged/ */
        (void)sys_mount((const char *)0, "/", (const char *)0, MS_REC | MS_PRIVATE, (const void *)0);

        if (mount_overlay(lower, ct->upper_dir, ct->work_dir, merged) < 0) {
            sys_exit(125);
        }

        setup_mounts(merged);

        if (setup_volumes(merged, vols, vol_len) < 0) {
            sys_exit(125);
        }

        if (switch_root(merged) < 0) {
            eprint("oyuha: pivot_root/chroot failed\n");
            sys_exit(125);
        }
        if (sys_chdir(workdir) < 0) {
            if (sys_chdir("/") < 0) {
                eprint("oyuha: chdir failed\n");
                sys_exit(125);
            }
        }

        /* Prevent gaining new privileges via setuid or file capabilities */
        (void)sys_prctl(PR_SET_NO_NEW_PRIVS, 1UL, 0UL, 0UL, 0UL);

        child_rc = exec_in_path(cmd_argv, envp, path_env);
        eprint("oyuha: failed to execute: ");
        eprint(cmd_argv[0]);
        eprint(" (exit ");
        eprint_long(child_rc);
        eprint(")\n");
        sys_exit(child_rc);
    }

    if (in_pasta_wrapper) {
        while (sys_wait4(pid, &status, 0, (void *)0) < 0) {
            /* retry if interrupted */
        }
        if ((status & 0x7F) == 0) {
            rc = (status >> 8) & 0xFF;
        } else {
            rc = 128 + (status & 0x7F);
        }
        sys_exit(rc);
    }

    ct->pid = pid;
    ct->running = 1;
    ct->has_exit_code = 0;
    (void)state_save_container(ct);

    while (sys_wait4(pid, &status, 0, (void *)0) < 0) {
        /* retry if interrupted */
    }
    if ((status & 0x7F) == 0) {
        rc = (status >> 8) & 0xFF;
    } else {
        rc = 128 + (status & 0x7F);
    }

    /* Persist container state and writable upper/ layer across exits */
    ct->running = 0;
    ct->pid = 0;
    ct->has_exit_code = 1;
    ct->exit_code = rc;
    (void)state_save_container(ct);

out:
    free(pasta_bin);
    free_volumes(vols, vol_len);
    free_str_list(envp, env_len);
    free_str_list(cmd_argv, cmd_len);
    free(workdir);
    return rc;
}

static int create_and_run(const char *cache_dir, const char *image_label,
                          const char *rootfs_path, const char *config_path,
                          int net_mode, const char *hostname,
                          const struct volume_mount *vols, unsigned long vol_len,
                          int cmd_argc, char **cmd_argv,
                          int create_only, int auto_rm)
{
    char *abs_cache = abs_path(cache_dir);
    char *abs_root = abs_path(rootfs_path);
    char *abs_cfg = config_path ? abs_path(config_path) : (char *)0;
    char **vol_specs = build_vol_specs(vols, vol_len);
    struct state_container ct;
    int rc = 1;

    if (!abs_cache || !abs_root || (config_path && !abs_cfg) || (vol_len > 0 && !vol_specs)) {
        free_str_list(vol_specs, vol_len);
        free(abs_cfg);
        free(abs_root);
        free(abs_cache);
        return 1;
    }

    if (state_init_container(abs_cache, image_label, abs_root, abs_cfg,
                             net_mode_str(net_mode),
                             hostname,
                             (unsigned long)cmd_argc, cmd_argv,
                             vol_specs, vol_len, &ct) != 0) {
        eprint("oyuha: failed to initialize container directory\n");
        free_str_list(vol_specs, vol_len);
        free(abs_cfg);
        free(abs_root);
        free(abs_cache);
        return 1;
    }

    free_str_list(vol_specs, vol_len);
    free(abs_cfg);
    free(abs_root);

    if (create_only) {
        unsigned long idlen = cstr_len(ct.id);
        (void)write(STDOUT_FD, ct.id, idlen);
        (void)write(STDOUT_FD, "\n", 1);
        state_free_container(&ct);
        free(abs_cache);
        return 0;
    }

    rc = run_container(&ct, abs_cache, 0, (char **)0);
    if (auto_rm) {
        (void)state_rm_container(abs_cache, ct.id, 1);
    }
    state_free_container(&ct);
    free(abs_cache);
    return rc;
}

int main(void)
{
    int argc = std_argc();
    char **argv = std_argv();
    int i = 1;
    int create_only = 0;
    int auto_rm = 0;
    int net_mode = NET_HOST;
    int force_pull = 0;
    const char *hostname = (const char *)0;
    const char *config_path = (const char *)0;
    const char *cache_arg = (const char *)0;
    struct volume_mount *vols = (struct volume_mount *)0;
    unsigned long vol_len = 0, vol_cap = 0;
    const char *target;

    if (argc < 2) {
        print_usage(STDERR_FD);
        return 1;
    }

    if (streq(argv[1], "-h") || streq(argv[1], "--help")) {
        print_usage(STDOUT_FD);
        return 0;
    }

    if (streq(argv[1], "has")) {
        if (argc < 3) {
            eprint("usage: oyuha has <rootfs_dir>\n");
            return 1;
        }
        return path_exists(argv[2]) ? 0 : 1;
    }

    if (streq(argv[1], "images")) {
        const char *carg = (const char *)0;
        char *cdir;
        int rc;
        int j = 2;

        while (j < argc) {
            if (streq(argv[j], "--cache") && j + 1 < argc) {
                carg = argv[j + 1];
                j += 2;
            } else if (streq(argv[j], "-h") || streq(argv[j], "--help")) {
                print_usage(STDOUT_FD);
                return 0;
            } else {
                eprint("oyuha: unknown option: ");
                eprint(argv[j]);
                eprint("\n");
                return 1;
            }
        }
        cdir = carg ? str_dup(carg) : default_cache_dir();
        if (!cdir) {
            return 1;
        }
        rc = state_list_images(cdir);
        free(cdir);
        return (rc == 0) ? 0 : 1;
    }

    if (streq(argv[1], "ps")) {
        const char *carg = (const char *)0;
        int show_all = 0;
        int quiet = 0;
        char *cdir;
        int rc;
        int j = 2;

        while (j < argc) {
            const char *a = argv[j];
            if (streq(a, "--cache") && j + 1 < argc) {
                carg = argv[j + 1];
                j += 2;
            } else if (streq(a, "-a") || streq(a, "--all")) {
                show_all = 1;
                j++;
            } else if (streq(a, "-q") || streq(a, "--quiet")) {
                quiet = 1;
                j++;
            } else if (streq(a, "-aq") || streq(a, "-qa")) {
                show_all = 1;
                quiet = 1;
                j++;
            } else if (streq(a, "-h") || streq(a, "--help")) {
                print_usage(STDOUT_FD);
                return 0;
            } else {
                eprint("oyuha: unknown option: ");
                eprint(a);
                eprint("\n");
                return 1;
            }
        }
        cdir = carg ? str_dup(carg) : default_cache_dir();
        if (!cdir) {
            return 1;
        }
        rc = state_list_containers(cdir, show_all, quiet);
        free(cdir);
        return (rc == 0) ? 0 : 1;
    }

    if (streq(argv[1], "stop")) {
        const char *carg = (const char *)0;
        const char *cid = (const char *)0;
        char *cdir;
        int rc;
        int j = 2;

        while (j < argc) {
            if (streq(argv[j], "--cache") && j + 1 < argc) {
                carg = argv[j + 1];
                j += 2;
            } else if (streq(argv[j], "-h") || streq(argv[j], "--help")) {
                print_usage(STDOUT_FD);
                return 0;
            } else if (starts_with(argv[j], "-")) {
                eprint("oyuha: unknown option: ");
                eprint(argv[j]);
                eprint("\n");
                return 1;
            } else {
                cid = argv[j++];
                break;
            }
        }
        if (!cid || j < argc) {
            eprint("usage: oyuha stop [--cache DIR] <id>\n");
            return 1;
        }
        cdir = carg ? str_dup(carg) : default_cache_dir();
        if (!cdir) {
            return 1;
        }
        rc = state_stop_container(cdir, cid);
        free(cdir);
        if (rc != 0) {
            eprint("oyuha: container not found: ");
            eprint(cid);
            eprint("\n");
            return 1;
        }
        return 0;
    }

    if (streq(argv[1], "start")) {
        const char *carg = (const char *)0;
        const char *cid = (const char *)0;
        char *cdir;
        struct state_container ct;
        int rc;
        int j = 2;

        while (j < argc) {
            if (streq(argv[j], "--cache") && j + 1 < argc) {
                carg = argv[j + 1];
                j += 2;
            } else if (streq(argv[j], "-h") || streq(argv[j], "--help")) {
                print_usage(STDOUT_FD);
                return 0;
            } else if (starts_with(argv[j], "-")) {
                eprint("oyuha: unknown option: ");
                eprint(argv[j]);
                eprint("\n");
                return 1;
            } else {
                cid = argv[j++];
                break;
            }
        }
        if (!cid) {
            eprint("usage: oyuha start [--cache DIR] <id> [cmd [args...]]\n");
            return 1;
        }
        cdir = carg ? str_dup(carg) : default_cache_dir();
        if (!cdir) {
            return 1;
        }
        if (state_load_container(cdir, cid, &ct) != 0) {
            eprint("oyuha: container not found: ");
            eprint(cid);
            eprint("\n");
            free(cdir);
            return 1;
        }
        if (ct.running) {
            eprint("oyuha: container already running: ");
            eprint(cid);
            eprint("\n");
            free(cdir);
            state_free_container(&ct);
            return 1;
        }
        rc = run_container(&ct, cdir, argc - j, argv + j);
        free(cdir);
        state_free_container(&ct);
        return rc;
    }

    if (streq(argv[1], "rm")) {
        const char *carg = (const char *)0;
        int force_rm = 0;
        char *cdir;
        int rc = 0;
        int removed_any = 0;
        int j = 2;

        while (j < argc) {
            const char *a = argv[j];
            if (streq(a, "--cache") && j + 1 < argc) {
                carg = argv[j + 1];
                j += 2;
            } else if (streq(a, "-f") || streq(a, "--force")) {
                force_rm = 1;
                j++;
            } else if (streq(a, "-h") || streq(a, "--help")) {
                print_usage(STDOUT_FD);
                return 0;
            } else if (starts_with(a, "-")) {
                eprint("oyuha: unknown option: ");
                eprint(a);
                eprint("\n");
                return 1;
            } else {
                break;
            }
        }
        if (j >= argc) {
            eprint("usage: oyuha rm [--cache DIR] [-f|--force] <id> [id...]\n");
            return 1;
        }
        cdir = carg ? str_dup(carg) : default_cache_dir();
        if (!cdir) {
            return 1;
        }
        while (j < argc) {
            int r = state_rm_container(cdir, argv[j], force_rm);
            if (r == -2) {
                eprint("oyuha: container is running (use -f to force): ");
                eprint(argv[j]);
                eprint("\n");
                rc = 1;
            } else if (r != 0) {
                eprint("oyuha: container not found: ");
                eprint(argv[j]);
                eprint("\n");
                rc = 1;
            }
            removed_any = 1;
            j++;
        }
        free(cdir);
        return removed_any ? rc : 1;
    }

    if (streq(argv[1], "create")) {
        create_only = 1;
        i = 2;
    } else if (streq(argv[1], "run")) {
        i = 2;
    }

    while (i < argc) {
        const char *a = argv[i];
        if (streq(a, "--net=host")) {
            net_mode = NET_HOST;
            i++;
        } else if (streq(a, "--net=none")) {
            net_mode = NET_NONE;
            i++;
        } else if (streq(a, "--net=pasta")) {
            net_mode = NET_PASTA;
            i++;
        } else if (streq(a, "--net") && i + 1 < argc) {
            if (streq(argv[i + 1], "host")) {
                net_mode = NET_HOST;
            } else if (streq(argv[i + 1], "none")) {
                net_mode = NET_NONE;
            } else if (streq(argv[i + 1], "pasta")) {
                net_mode = NET_PASTA;
            } else {
                eprint("oyuha: unsupported --net mode (use host, none, or pasta)\n");
                free_volumes(vols, vol_len);
                return 1;
            }
            i += 2;
        } else if (streq(a, "--cache") && i + 1 < argc) {
            cache_arg = argv[i + 1];
            i += 2;
        } else if (streq(a, "--pull")) {
            force_pull = 1;
            i++;
        } else if (streq(a, "--rm")) {
            auto_rm = 1;
            i++;
        } else if (streq(a, "--hostname") && i + 1 < argc) {
            hostname = argv[i + 1];
            i += 2;
        } else if (streq(a, "--config") && i + 1 < argc) {
            config_path = argv[i + 1];
            i += 2;
        } else if ((streq(a, "-v") || streq(a, "--volume")) && i + 1 < argc) {
            if (parse_and_push_volume(&vols, &vol_len, &vol_cap, argv[i + 1]) != 0) {
                free_volumes(vols, vol_len);
                return 1;
            }
            i += 2;
        } else if (starts_with(a, "--volume=")) {
            if (parse_and_push_volume(&vols, &vol_len, &vol_cap, a + 9) != 0) {
                free_volumes(vols, vol_len);
                return 1;
            }
            i++;
        } else if (streq(a, "-h") || streq(a, "--help")) {
            free_volumes(vols, vol_len);
            print_usage(STDOUT_FD);
            return 0;
        } else if (streq(a, "--")) {
            i++;
            break;
        } else if (starts_with(a, "-")) {
            free_volumes(vols, vol_len);
            eprint("oyuha: unknown option: ");
            eprint(a);
            eprint("\n");
            return 1;
        } else {
            break;
        }
    }

    if (i >= argc) {
        free_volumes(vols, vol_len);
        print_usage(STDERR_FD);
        return 1;
    }

    target = argv[i++];

    /* Local rootfs tarball (.tar, .tar.gz, .tgz): extract once keyed by SHA-256 */
    if (is_local_tarball(target)) {
        const char *hn = hostname ? hostname : "oyuha";
        char hex[SHA256_HEX_SIZE];
        char *cache_dir = cache_arg ? str_dup(cache_arg) : default_cache_dir();
        char *key;
        char *images_dir;
        char *img_dir;
        char *rootfs_dir;
        char *ready_path;
        int rc = 1;

        if (!cache_dir) {
            free_volumes(vols, vol_len);
            return 1;
        }
        if (sha256_file_hex(target, hex) != 0) {
            eprint("oyuha: failed to hash tarball: ");
            eprint(target);
            eprint("\n");
            free(cache_dir);
            free_volumes(vols, vol_len);
            return 1;
        }

        key = (char *)malloc(4 + cstr_len(hex) + 1);
        if (key) {
            unsigned long k;
            key[0] = 't'; key[1] = 'a'; key[2] = 'r'; key[3] = '_';
            for (k = 0; hex[k] != '\0'; k++) key[4 + k] = hex[k];
            key[4 + k] = '\0';
        }
        images_dir = join_path(cache_dir, "images");
        img_dir = (images_dir && key) ? join_path(images_dir, key) : (char *)0;
        rootfs_dir = img_dir ? join_path(img_dir, "rootfs") : (char *)0;
        ready_path = img_dir ? join_path(img_dir, ".ready") : (char *)0;

        if (images_dir && img_dir && rootfs_dir && ready_path) {
            if (force_pull || !path_exists(ready_path)) {
                const char *layers[1] = { target };
                if (unpack_image_layers((const char *)0, layers, 1, img_dir) != 0) {
                    eprint("oyuha: failed to extract tarball: ");
                    eprint(target);
                    eprint("\n");
                    goto tar_out;
                }
                (void)state_write_image_ref(img_dir, target);
            }
            rc = create_and_run(cache_dir, target, rootfs_dir, config_path,
                                net_mode, hn, vols, vol_len, argc - i, argv + i,
                                create_only, auto_rm);
        }

tar_out:
        free(ready_path);
        free(rootfs_dir);
        free(img_dir);
        free(images_dir);
        free(key);
        free(cache_dir);
        free_volumes(vols, vol_len);
        return rc;
    }

    /* Direct local rootfs path */
    if (path_exists(target)) {
        const char *hn = hostname ? hostname : "oyuha";
        char *cdir = cache_arg ? str_dup(cache_arg) : default_cache_dir();
        int rc = 1;
        if (cdir) {
            rc = create_and_run(cdir, target, target, config_path,
                                net_mode, hn, vols, vol_len, argc - i, argv + i,
                                create_only, auto_rm);
            free(cdir);
        }
        free_volumes(vols, vol_len);
        return rc;
    }

    /* Remote image reference: check cache, pull on miss with curl/wget, then run */
    {
        struct oyuha_image_ref ref;
        char *cache_dir = cache_arg ? str_dup(cache_arg) : default_cache_dir();
        char *images_dir;
        char *img_dir;
        char *rootfs_dir;
        char *ready_path;
        char *cfg_path;
        char *img_label;
        int rc;

        if (!cache_dir) {
            free_volumes(vols, vol_len);
            return 1;
        }
        if (image_ref_parse(target, &ref) != 0) {
            eprint("oyuha: invalid image reference: ");
            eprint(target);
            eprint("\n");
            free(cache_dir);
            free_volumes(vols, vol_len);
            return 1;
        }

        images_dir = join_path(cache_dir, "images");
        img_dir = images_dir ? join_path(images_dir, ref.safe_key) : (char *)0;
        rootfs_dir = img_dir ? join_path(img_dir, "rootfs") : (char *)0;
        ready_path = img_dir ? join_path(img_dir, ".ready") : (char *)0;
        cfg_path = img_dir ? join_path(img_dir, "config.json") : (char *)0;
        img_label = format_image_label(&ref);
        if (!images_dir || !img_dir || !rootfs_dir || !ready_path || !cfg_path || !img_label) {
            free(img_label); free(cfg_path); free(ready_path); free(rootfs_dir);
            free(img_dir); free(images_dir); free(cache_dir);
            free_volumes(vols, vol_len);
            image_ref_free(&ref);
            return 1;
        }

        if (force_pull || !path_exists(ready_path)) {
            if (pull_image(&ref, cache_dir, img_dir) != 0) {
                free(img_label); free(cfg_path); free(ready_path); free(rootfs_dir);
                free(img_dir); free(images_dir); free(cache_dir);
                free_volumes(vols, vol_len);
                image_ref_free(&ref);
                return 1;
            }
            (void)state_write_image_ref(img_dir, img_label);
        }

        rc = create_and_run(cache_dir, img_label, rootfs_dir,
                            config_path ? config_path : cfg_path,
                            net_mode, hostname ? hostname : ref.hostname,
                            vols, vol_len, argc - i, argv + i,
                            create_only, auto_rm);

        free(img_label);
        free(cfg_path);
        free(ready_path);
        free(rootfs_dir);
        free(img_dir);
        free(images_dir);
        free(cache_dir);
        free_volumes(vols, vol_len);
        image_ref_free(&ref);
        return rc;
    }
}

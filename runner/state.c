#include "state.h"
#include "std.h"
#include "syscall/syscall.h"

#define ERR_ENOENT (-2)
#define ERR_ESRCH  (-3)
#define ERR_EPERM  (-1)
#define ERR_EEXIST (-17)
#define ERR_EISDIR (-21)

/* Linux UAPI linux_dirent64 layout (identical on amd64, arm64, i386) */
struct state_dirent64 {
    unsigned long long d_ino;
    long long          d_off;
    unsigned short     d_reclen;
    unsigned char      d_type;
    char               d_name[1];
};

struct sleep_ts {
    long tv_sec;
    long tv_nsec;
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

static int is_valid_id(const char *id)
{
    unsigned long i;
    if (!id || id[0] == '\0' || streq(id, ".") || streq(id, "..")) {
        return 0;
    }
    for (i = 0; id[i] != '\0'; i++) {
        char c = id[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return 0;
        }
    }
    return 1;
}

static void write_all(long fd, const char *s, unsigned long len)
{
    unsigned long w = 0;
    while (w < len) {
        long n = write(fd, s + w, len - w);
        if (n <= 0) {
            break;
        }
        w += (unsigned long)n;
    }
}

static void print_pad(const char *s, unsigned long width)
{
    unsigned long len = cstr_len(s);
    write_all(STDOUT_FD, s, len);
    if (len < width) {
        unsigned long rem = width - len;
        while (rem > 0) {
            write_all(STDOUT_FD, " ", 1);
            rem--;
        }
    } else {
        write_all(STDOUT_FD, "  ", 2);
    }
}

static char *dup_s(const char *s)
{
    unsigned long len;
    char *p;
    unsigned long i;
    if (!s) {
        return (char *)0;
    }
    len = cstr_len(s);
    p = (char *)malloc(len + 1);
    if (!p) {
        return (char *)0;
    }
    for (i = 0; i < len; i++) {
        p[i] = s[i];
    }
    p[len] = '\0';
    return p;
}

static char *dup_n(const char *s, unsigned long len)
{
    char *p = (char *)malloc(len + 1);
    unsigned long i;
    if (!p) {
        return (char *)0;
    }
    for (i = 0; i < len; i++) {
        p[i] = s[i];
    }
    p[len] = '\0';
    return p;
}

static char *join_path(const char *a, const char *b)
{
    unsigned long la = cstr_len(a);
    unsigned long lb = cstr_len(b);
    int need_slash = (la > 0 && a[la - 1] != '/' && lb > 0);
    char *out = (char *)malloc(la + (unsigned long)need_slash + lb + 1);
    unsigned long i, p = 0;
    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < la; i++) out[p++] = a[i];
    if (need_slash) out[p++] = '/';
    for (i = 0; i < lb; i++) out[p++] = b[i];
    out[p] = '\0';
    return out;
}

static int mkdir_p(const char *dir)
{
    char *tmp = dup_s(dir);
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

static char *read_text_file(const char *path, unsigned long max_bytes)
{
    long fd = open(path, O_RDONLY, 0);
    char *buf;
    unsigned long got = 0;

    if (fd < 0) {
        return (char *)0;
    }
    buf = (char *)malloc(max_bytes + 1);
    if (!buf) {
        (void)close(fd);
        return (char *)0;
    }
    while (got < max_bytes) {
        long n = read(fd, buf + got, max_bytes - got);
        if (n <= 0) {
            break;
        }
        got += (unsigned long)n;
    }
    (void)close(fd);
    buf[got] = '\0';
    return buf;
}

static void trim_trailing_nl(char *s)
{
    unsigned long len = cstr_len(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) {
        s[--len] = '\0';
    }
}

static void format_long(long v, char *buf)
{
    char tmp[32];
    unsigned long n = 0;
    unsigned long i = 0;
    unsigned long uv;

    if (v < 0) {
        buf[i++] = '-';
        uv = (unsigned long)(-(v + 1)) + 1UL;
    } else {
        uv = (unsigned long)v;
    }
    if (uv == 0) {
        buf[i++] = '0';
        buf[i] = '\0';
        return;
    }
    while (uv > 0) {
        tmp[n++] = (char)('0' + (uv % 10UL));
        uv /= 10UL;
    }
    while (n > 0) {
        buf[i++] = tmp[--n];
    }
    buf[i] = '\0';
}

static int parse_long_str(const char *s, long *out)
{
    long val = 0;
    unsigned long i = 0;
    int neg = 0;
    if (!s || s[0] == '\0') {
        return -1;
    }
    if (s[0] == '-') {
        neg = 1;
        i = 1;
        if (s[i] == '\0') {
            return -1;
        }
    }
    while (s[i] != '\0') {
        if (s[i] < '0' || s[i] > '9') {
            return -1;
        }
        if (val > 214748364L) {
            return -1;
        }
        val = val * 10L + (long)(s[i] - '0');
        i++;
    }
    *out = neg ? -val : val;
    return 0;
}

static void write_kv_line(long fd, const char *key, const char *val)
{
    unsigned long i;
    write_all(fd, key, cstr_len(key));
    write_all(fd, "=", 1);
    if (val) {
        for (i = 0; val[i] != '\0'; i++) {
            char c = (val[i] == '\n' || val[i] == '\r') ? ' ' : val[i];
            write_all(fd, &c, 1);
        }
    }
    write_all(fd, "\n", 1);
}

static int push_str_arr(char ***arr, unsigned long *len, unsigned long *cap, char *s)
{
    if (!s) {
        return -1;
    }
    if (*len == *cap) {
        unsigned long ncap = (*cap == 0) ? 4 : (*cap * 2);
        char **na = (char **)realloc(*arr, ncap * sizeof(char *));
        if (!na) {
            free(s);
            return -1;
        }
        *arr = na;
        *cap = ncap;
    }
    (*arr)[(*len)++] = s;
    return 0;
}

static void free_str_arr(char **arr, unsigned long len)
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

static void zero_container(struct state_container *c)
{
    unsigned long i;
    unsigned char *p = (unsigned char *)c;
    for (i = 0; i < sizeof(*c); i++) {
        p[i] = 0;
    }
}

static int check_pid_alive(long pid)
{
    long kr;
    if (pid <= 0) {
        return 0;
    }
    kr = sys_kill(pid, 0);
    return (kr == 0 || kr == ERR_EPERM) ? 1 : 0;
}

static void fmt_hex_u(unsigned long v, unsigned int digits, char *out)
{
    static const char hex[] = "0123456789abcdef";
    unsigned int i;
    for (i = 0; i < digits; i++) {
        unsigned int shift = (digits - 1U - i) * 4U;
        out[i] = hex[(v >> shift) & 0xFUL];
    }
}

static char *generate_unique_id(const char *croot)
{
    unsigned long now = 0;
    unsigned long pid = (unsigned long)sys_getpid();
    unsigned long attempt;
    char id[13];

    (void)get_unix_time(&now);
    for (attempt = 0; attempt < 256; attempt++) {
        char *cand_dir;
        fmt_hex_u(now, 8, id);
        fmt_hex_u((pid ^ (attempt * 2654435761UL)) & 0xFFFFUL, 4, id + 8);
        id[12] = '\0';
        cand_dir = join_path(croot, id);
        if (!cand_dir) {
            return (char *)0;
        }
        if (sys_faccessat(AT_FDCWD, cand_dir, F_OK, 0) != 0) {
            free(cand_dir);
            return dup_s(id);
        }
        free(cand_dir);
    }
    return (char *)0;
}

static char *join_argv_str(char *const *argv, unsigned long argc)
{
    unsigned long total = 0;
    unsigned long i, pos = 0;
    char *out;

    if (!argv || argc == 0) {
        return dup_s("");
    }
    for (i = 0; i < argc; i++) {
        if (i > 0) total++;
        if (argv[i]) total += cstr_len(argv[i]);
    }
    out = (char *)malloc(total + 1);
    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < argc; i++) {
        unsigned long j;
        if (i > 0) out[pos++] = ' ';
        if (argv[i]) {
            for (j = 0; argv[i][j] != '\0'; j++) {
                out[pos++] = argv[i][j];
            }
        }
    }
    out[pos] = '\0';
    return out;
}

int state_write_image_ref(const char *img_dir, const char *image_name)
{
    char *path;
    long fd;
    if (!img_dir || !image_name || image_name[0] == '\0') {
        return -1;
    }
    path = join_path(img_dir, "ref");
    if (!path) {
        return -1;
    }
    (void)sys_unlinkat(AT_FDCWD, path, 0);
    fd = create(path, 0644);
    free(path);
    if (fd < 0) {
        return -1;
    }
    write_all(fd, image_name, cstr_len(image_name));
    write_all(fd, "\n", 1);
    (void)close(fd);
    return 0;
}

int state_list_images(const char *cache_dir)
{
    char *images_dir;
    unsigned char dbuf[4096];
    long fd;
    long nread;

    print_pad("IMAGE", 46);
    write_all(STDOUT_FD, "STATUS\n", 7);

    if (!cache_dir) {
        return 0;
    }
    images_dir = join_path(cache_dir, "images");
    if (!images_dir) {
        return -1;
    }
    fd = open(images_dir, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) {
        free(images_dir);
        return (fd == ERR_ENOENT) ? 0 : -1;
    }

    while ((nread = sys_getdents64(fd, dbuf, sizeof(dbuf))) > 0) {
        long pos = 0;
        while (pos < nread) {
            const struct state_dirent64 *d = (const struct state_dirent64 *)(dbuf + pos);
            const char *name = d->d_name;
            if (!streq(name, ".") && !streq(name, "..") && name[0] != '.') {
                char *img_dir = join_path(images_dir, name);
                if (img_dir) {
                    char *ready_path = join_path(img_dir, ".ready");
                    char *ref_path = join_path(img_dir, "ref");
                    char *ref_text = ref_path ? read_text_file(ref_path, 512) : (char *)0;
                    const char *label = name;
                    const char *status = "partial";

                    if (ready_path && sys_faccessat(AT_FDCWD, ready_path, F_OK, 0) == 0) {
                        status = "ready";
                    }
                    if (ref_text) {
                        trim_trailing_nl(ref_text);
                        if (ref_text[0] != '\0') {
                            label = ref_text;
                        }
                    }

                    print_pad(label, 46);
                    write_all(STDOUT_FD, status, cstr_len(status));
                    write_all(STDOUT_FD, "\n", 1);

                    free(ref_text);
                    free(ref_path);
                    free(ready_path);
                    free(img_dir);
                }
            }
            pos += (long)d->d_reclen;
        }
    }

    (void)close(fd);
    free(images_dir);
    return (nread < 0) ? -1 : 0;
}

static int populate_container_paths(const char *croot, const char *id,
                                    struct state_container *c)
{
    c->id = dup_s(id);
    c->dir = c->id ? join_path(croot, c->id) : (char *)0;
    c->upper_dir = c->dir ? join_path(c->dir, "upper") : (char *)0;
    c->work_dir = c->dir ? join_path(c->dir, "work") : (char *)0;
    c->merged_dir = c->dir ? join_path(c->dir, "merged") : (char *)0;
    c->state_file = c->dir ? join_path(c->dir, "state") : (char *)0;
    return (c->id && c->dir && c->upper_dir && c->work_dir &&
            c->merged_dir && c->state_file) ? 0 : -1;
}

int state_init_container(const char *cache_dir,
                         const char *image, const char *rootfs,
                         const char *config, const char *net_mode,
                         const char *hostname,
                         unsigned long argc, char *const *argv,
                         char *const *vols, unsigned long vol_count,
                         struct state_container *out)
{
    char *croot;
    char *id;
    unsigned long i;
    unsigned long argv_cap = 0;
    unsigned long vol_cap = 0;

    zero_container(out);
    if (!cache_dir || !rootfs) {
        return -1;
    }
    croot = join_path(cache_dir, "containers");
    if (!croot) {
        return -1;
    }
    if (mkdir_p(croot) != 0) {
        free(croot);
        return -1;
    }
    id = generate_unique_id(croot);
    if (!id) {
        free(croot);
        return -1;
    }

    if (populate_container_paths(croot, id, out) != 0) {
        free(id);
        free(croot);
        state_free_container(out);
        return -1;
    }
    free(id);
    free(croot);

    if (mkdir_p(out->upper_dir) != 0 ||
        mkdir_p(out->work_dir) != 0 ||
        mkdir_p(out->merged_dir) != 0) {
        state_free_container(out);
        return -1;
    }

    out->image = dup_s(image ? image : rootfs);
    out->rootfs = dup_s(rootfs);
    out->config = config ? dup_s(config) : (char *)0;
    out->net = dup_s(net_mode ? net_mode : "host");
    out->hostname = dup_s(hostname ? hostname : "oyuha");
    if (!out->image || !out->rootfs || !out->net || !out->hostname ||
        (config && !out->config)) {
        state_free_container(out);
        return -1;
    }

    for (i = 0; i < argc; i++) {
        if (push_str_arr(&out->argv, &out->argc, &argv_cap, dup_s(argv[i])) != 0) {
            state_free_container(out);
            return -1;
        }
    }
    for (i = 0; i < vol_count; i++) {
        if (push_str_arr(&out->vols, &out->vol_count, &vol_cap, dup_s(vols[i])) != 0) {
            state_free_container(out);
            return -1;
        }
    }

    out->pid = 0;
    out->running = 0;
    out->has_exit_code = 0;
    out->exit_code = 0;

    if (state_save_container(out) != 0) {
        state_free_container(out);
        return -1;
    }
    return 0;
}

int state_save_container(const struct state_container *c)
{
    char buf[32];
    unsigned long i;
    long fd;

    if (!c || !c->state_file) {
        return -1;
    }
    (void)sys_unlinkat(AT_FDCWD, c->state_file, 0);
    fd = create(c->state_file, 0644);
    if (fd < 0) {
        return -1;
    }

    write_kv_line(fd, "id", c->id);
    format_long(c->running ? c->pid : 0, buf);
    write_kv_line(fd, "pid", buf);
    write_kv_line(fd, "status", c->running ? "running" : "stopped");
    if (c->has_exit_code && !c->running) {
        format_long((long)c->exit_code, buf);
        write_kv_line(fd, "exit_code", buf);
    }
    write_kv_line(fd, "image", c->image);
    write_kv_line(fd, "rootfs", c->rootfs);
    if (c->config && c->config[0] != '\0') {
        write_kv_line(fd, "config", c->config);
    }
    write_kv_line(fd, "net", c->net ? c->net : "host");
    write_kv_line(fd, "hostname", c->hostname ? c->hostname : "oyuha");

    for (i = 0; i < c->argc; i++) {
        write_kv_line(fd, "arg", c->argv[i]);
    }
    for (i = 0; i < c->vol_count; i++) {
        write_kv_line(fd, "vol", c->vols[i]);
    }

    (void)close(fd);
    return 0;
}

int state_load_container(const char *cache_dir, const char *id,
                         struct state_container *out)
{
    char *croot;
    char *text;
    const char *p;
    unsigned long argv_cap = 0;
    unsigned long vol_cap = 0;
    int file_running = 0;

    zero_container(out);
    if (!cache_dir || !is_valid_id(id)) {
        return -1;
    }
    croot = join_path(cache_dir, "containers");
    if (!croot) {
        return -1;
    }
    if (populate_container_paths(croot, id, out) != 0) {
        free(croot);
        state_free_container(out);
        return -1;
    }
    free(croot);

    text = read_text_file(out->state_file, 16384);
    if (!text) {
        state_free_container(out);
        return -1;
    }

    p = text;
    while (*p) {
        const char *line = p;
        const char *end;
        unsigned long llen;
        while (*p && *p != '\n') p++;
        end = p;
        if (*p == '\n') p++;
        llen = (unsigned long)(end - line);
        if (llen == 0) continue;

        if (llen >= 4 && starts_with(line, "pid=")) {
            char *v = dup_n(line + 4, llen - 4);
            if (v) {
                (void)parse_long_str(v, &out->pid);
                free(v);
            }
        } else if (llen >= 7 && starts_with(line, "status=")) {
            if (llen == 14 && starts_with(line + 7, "running")) {
                file_running = 1;
            }
        } else if (llen >= 10 && starts_with(line, "exit_code=")) {
            char *v = dup_n(line + 10, llen - 10);
            long ec = 0;
            if (v && parse_long_str(v, &ec) == 0) {
                out->has_exit_code = 1;
                out->exit_code = (int)ec;
            }
            free(v);
        } else if (llen >= 6 && starts_with(line, "image=")) {
            free(out->image);
            out->image = dup_n(line + 6, llen - 6);
        } else if (llen >= 7 && starts_with(line, "rootfs=")) {
            free(out->rootfs);
            out->rootfs = dup_n(line + 7, llen - 7);
        } else if (llen >= 7 && starts_with(line, "config=")) {
            free(out->config);
            out->config = dup_n(line + 7, llen - 7);
        } else if (llen >= 4 && starts_with(line, "net=")) {
            free(out->net);
            out->net = dup_n(line + 4, llen - 4);
        } else if (llen >= 9 && starts_with(line, "hostname=")) {
            free(out->hostname);
            out->hostname = dup_n(line + 9, llen - 9);
        } else if (llen >= 4 && starts_with(line, "arg=")) {
            (void)push_str_arr(&out->argv, &out->argc, &argv_cap,
                               dup_n(line + 4, llen - 4));
        } else if (llen >= 4 && starts_with(line, "vol=")) {
            (void)push_str_arr(&out->vols, &out->vol_count, &vol_cap,
                               dup_n(line + 4, llen - 4));
        }
    }
    free(text);

    if (file_running && check_pid_alive(out->pid)) {
        out->running = 1;
    } else {
        out->running = 0;
        if (file_running) {
            out->pid = 0;
            (void)state_save_container(out);
        }
    }

    if (!out->rootfs || out->rootfs[0] == '\0') {
        state_free_container(out);
        return -1;
    }
    return 0;
}

void state_free_container(struct state_container *c)
{
    if (!c) {
        return;
    }
    free(c->id);
    free(c->dir);
    free(c->upper_dir);
    free(c->work_dir);
    free(c->merged_dir);
    free(c->state_file);
    free(c->image);
    free(c->rootfs);
    free(c->config);
    free(c->net);
    free(c->hostname);
    free_str_arr(c->argv, c->argc);
    free_str_arr(c->vols, c->vol_count);
    zero_container(c);
}

int state_stop_container(const char *cache_dir, const char *id)
{
    struct state_container c;
    int i;

    if (state_load_container(cache_dir, id, &c) != 0) {
        return -1;
    }
    if (!c.running || c.pid <= 0) {
        c.running = 0;
        c.pid = 0;
        (void)state_save_container(&c);
        state_free_container(&c);
        return 0;
    }

    (void)sys_kill(c.pid, SIGTERM);
    for (i = 0; i < 30; i++) {
        struct sleep_ts ts;
        if (!check_pid_alive(c.pid)) {
            break;
        }
        ts.tv_sec = 0;
        ts.tv_nsec = 100000000L; /* 100ms */
        (void)sys_nanosleep(&ts, (void *)0);
    }
    if (check_pid_alive(c.pid)) {
        (void)sys_kill(c.pid, SIGKILL);
    }

    c.running = 0;
    c.pid = 0;
    (void)state_save_container(&c);
    state_free_container(&c);
    return 0;
}

static int rm_dir_contents(const char *dir_path, int depth);

static int rm_rf_safe(const char *path, int depth)
{
    long r;
    if (depth > 64) {
        return -1;
    }
    /* unlinkat(0) does not follow symlinks; returns EISDIR only on real directories */
    r = sys_unlinkat(AT_FDCWD, path, 0);
    if (r == 0 || r == ERR_ENOENT) {
        return 0;
    }
    if (r == ERR_EISDIR) {
        (void)sys_fchmodat(AT_FDCWD, path, 0755);
        if (rm_dir_contents(path, depth + 1) != 0) {
            return -1;
        }
        r = sys_unlinkat(AT_FDCWD, path, AT_REMOVEDIR);
        return (r == 0 || r == ERR_ENOENT) ? 0 : -1;
    }
    return -1;
}

static int rm_dir_contents(const char *dir_path, int depth)
{
    unsigned char buf[4096];
    long fd;
    long nread;

    if (depth > 64) {
        return -1;
    }
    (void)sys_fchmodat(AT_FDCWD, dir_path, 0755);
    fd = open(dir_path, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) {
        return (fd == ERR_ENOENT) ? 0 : -1;
    }
    while ((nread = sys_getdents64(fd, buf, sizeof(buf))) > 0) {
        long pos = 0;
        while (pos < nread) {
            const struct state_dirent64 *d = (const struct state_dirent64 *)(buf + pos);
            const char *name = d->d_name;
            if (!streq(name, ".") && !streq(name, "..")) {
                char *child = join_path(dir_path, name);
                if (!child) {
                    (void)close(fd);
                    return -1;
                }
                if (rm_rf_safe(child, depth + 1) != 0) {
                    free(child);
                    (void)close(fd);
                    return -1;
                }
                free(child);
            }
            pos += (long)d->d_reclen;
        }
    }
    (void)close(fd);
    return (nread < 0) ? -1 : 0;
}

int state_rm_container(const char *cache_dir, const char *id, int force)
{
    struct state_container c;
    int rc;

    if (!cache_dir || !is_valid_id(id)) {
        return -1;
    }
    if (state_load_container(cache_dir, id, &c) != 0) {
        return -1;
    }
    if (c.running) {
        if (!force) {
            state_free_container(&c);
            return -2;
        }
        state_free_container(&c);
        if (state_stop_container(cache_dir, id) != 0) {
            return -1;
        }
        if (state_load_container(cache_dir, id, &c) != 0) {
            return -1;
        }
    }

    rc = rm_rf_safe(c.dir, 0);
    state_free_container(&c);
    return rc;
}

int state_list_containers(const char *cache_dir, int show_all, int quiet)
{
    char *cdir;
    unsigned char dbuf[4096];
    long fd;
    long nread;

    if (!quiet) {
        print_pad("CONTAINER", 14);
        print_pad("PID", 10);
        print_pad("IMAGE", 44);
        print_pad("NET", 8);
        print_pad("STATUS", 12);
        write_all(STDOUT_FD, "COMMAND\n", 8);
    }

    if (!cache_dir) {
        return 0;
    }
    cdir = join_path(cache_dir, "containers");
    if (!cdir) {
        return -1;
    }
    fd = open(cdir, O_RDONLY | O_DIRECTORY, 0);
    if (fd < 0) {
        free(cdir);
        return (fd == ERR_ENOENT) ? 0 : -1;
    }

    while ((nread = sys_getdents64(fd, dbuf, sizeof(dbuf))) > 0) {
        long pos = 0;
        while (pos < nread) {
            const struct state_dirent64 *d = (const struct state_dirent64 *)(dbuf + pos);
            const char *name = d->d_name;
            if (!streq(name, ".") && !streq(name, "..") && name[0] != '.') {
                struct state_container c;
                if (state_load_container(cache_dir, name, &c) == 0) {
                    if (c.running || show_all) {
                        if (quiet) {
                            write_all(STDOUT_FD, c.id, cstr_len(c.id));
                            write_all(STDOUT_FD, "\n", 1);
                        } else {
                            char pid_buf[32];
                            char status_buf[32];
                            char *cmd_str = join_argv_str(c.argv, c.argc);

                            if (c.running) {
                                format_long(c.pid, pid_buf);
                                status_buf[0] = 'r'; status_buf[1] = 'u'; status_buf[2] = 'n';
                                status_buf[3] = 'n'; status_buf[4] = 'i'; status_buf[5] = 'n';
                                status_buf[6] = 'g'; status_buf[7] = '\0';
                            } else {
                                pid_buf[0] = '-';
                                pid_buf[1] = '\0';
                                if (c.has_exit_code) {
                                    char ebuf[16];
                                    unsigned long k = 0;
                                    const char *pfx = "exited(";
                                    format_long((long)c.exit_code, ebuf);
                                    while (pfx[k]) { status_buf[k] = pfx[k]; k++; }
                                    {
                                        unsigned long j = 0;
                                        while (ebuf[j]) status_buf[k++] = ebuf[j++];
                                    }
                                    status_buf[k++] = ')';
                                    status_buf[k] = '\0';
                                } else {
                                    const char *st = "stopped";
                                    unsigned long k = 0;
                                    while (st[k]) { status_buf[k] = st[k]; k++; }
                                    status_buf[k] = '\0';
                                }
                            }

                            print_pad(c.id, 14);
                            print_pad(pid_buf, 10);
                            print_pad(c.image ? c.image : "", 44);
                            print_pad(c.net ? c.net : "host", 8);
                            print_pad(status_buf, 12);
                            if (cmd_str) {
                                write_all(STDOUT_FD, cmd_str, cstr_len(cmd_str));
                            }
                            write_all(STDOUT_FD, "\n", 1);
                            free(cmd_str);
                        }
                    }
                    state_free_container(&c);
                }
            }
            pos += (long)d->d_reclen;
        }
    }

    (void)close(fd);
    free(cdir);
    return (nread < 0) ? -1 : 0;
}

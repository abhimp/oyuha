#include "state.h"
#include "std.h"
#include "syscall/syscall.h"

#define ERR_ENOENT (-2)
#define ERR_ESRCH  (-3)
#define ERR_EPERM  (-1)
#define ERR_EEXIST (-17)

/* Linux UAPI linux_dirent64 layout (identical on amd64, arm64, i386) */
struct state_dirent64 {
    unsigned long long d_ino;
    long long          d_off;
    unsigned short     d_reclen;
    unsigned char      d_type;
    char               d_name[1];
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
    unsigned long len = cstr_len(s);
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
    if (!s || s[0] == '\0') {
        return -1;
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
    *out = val;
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

/* Re-scan a raw (unmodified) buffer for key= value without mutating newlines. */
static char *dup_kv_value(const char *buf, const char *key)
{
    unsigned long klen = cstr_len(key);
    const char *p = buf;
    while (*p) {
        const char *line = p;
        const char *end;
        while (*p && *p != '\n') p++;
        end = p;
        if (*p == '\n') p++;
        if ((unsigned long)(end - line) > klen &&
            starts_with(line, key) &&
            line[klen] == '=') {
            const char *val = line + klen + 1;
            unsigned long vlen = (unsigned long)(end - val);
            char *out = (char *)malloc(vlen + 1);
            unsigned long i;
            if (!out) return (char *)0;
            for (i = 0; i < vlen; i++) out[i] = val[i];
            out[vlen] = '\0';
            return out;
        }
    }
    return (char *)0;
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

char *state_register_container(const char *cache_dir, long pid,
                               const char *image, const char *net_mode,
                               const char *hostname,
                               unsigned long cmd_argc, char *const *cmd_argv)
{
    char pid_buf[32];
    char *dir;
    char *path;
    long fd;
    unsigned long i;

    if (!cache_dir || pid <= 0) {
        return (char *)0;
    }
    dir = join_path(cache_dir, "containers");
    if (!dir) {
        return (char *)0;
    }
    if (mkdir_p(dir) != 0) {
        free(dir);
        return (char *)0;
    }
    format_long(pid, pid_buf);
    path = join_path(dir, pid_buf);
    free(dir);
    if (!path) {
        return (char *)0;
    }

    (void)sys_unlinkat(AT_FDCWD, path, 0);
    fd = create(path, 0644);
    if (fd < 0) {
        free(path);
        return (char *)0;
    }

    write_kv_line(fd, "pid", pid_buf);
    write_kv_line(fd, "image", image ? image : "");
    write_kv_line(fd, "net", net_mode ? net_mode : "host");
    write_kv_line(fd, "hostname", hostname ? hostname : "oyuha");

    write_all(fd, "cmd=", 4);
    for (i = 0; i < cmd_argc; i++) {
        const char *arg = cmd_argv[i];
        unsigned long j;
        if (i > 0) {
            write_all(fd, " ", 1);
        }
        if (arg) {
            for (j = 0; arg[j] != '\0'; j++) {
                char c = (arg[j] == '\n' || arg[j] == '\r') ? ' ' : arg[j];
                write_all(fd, &c, 1);
            }
        }
    }
    write_all(fd, "\n", 1);

    (void)close(fd);
    return path;
}

void state_remove_container(char *state_path)
{
    if (!state_path) {
        return;
    }
    (void)sys_unlinkat(AT_FDCWD, state_path, 0);
    free(state_path);
}

int state_list_containers(const char *cache_dir)
{
    char *cdir;
    unsigned char dbuf[4096];
    long fd;
    long nread;

    print_pad("PID", 10);
    print_pad("IMAGE", 46);
    print_pad("NET", 8);
    print_pad("STATUS", 10);
    write_all(STDOUT_FD, "COMMAND\n", 8);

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
                char *path = join_path(cdir, name);
                if (path) {
                    char *text = read_text_file(path, 4096);
                    long pid = -1;
                    char *pid_s = text ? dup_kv_value(text, "pid") : (char *)0;
                    int alive = 0;

                    if (pid_s && parse_long_str(pid_s, &pid) == 0 && pid > 0) {
                        long kr = sys_kill(pid, 0);
                        if (kr == 0 || kr == ERR_EPERM) {
                            alive = 1;
                        } else if (kr == ERR_ESRCH) {
                            (void)sys_unlinkat(AT_FDCWD, path, 0);
                        }
                    } else {
                        /* Fallback to filename if file was corrupted */
                        (void)sys_unlinkat(AT_FDCWD, path, 0);
                    }

                    if (alive) {
                        char *image = dup_kv_value(text, "image");
                        char *net = dup_kv_value(text, "net");
                        char *cmd = dup_kv_value(text, "cmd");

                        print_pad(pid_s, 10);
                        print_pad(image ? image : "", 46);
                        print_pad(net ? net : "host", 8);
                        print_pad("running", 10);
                        write_all(STDOUT_FD, cmd ? cmd : "", cmd ? cstr_len(cmd) : 0);
                        write_all(STDOUT_FD, "\n", 1);

                        free(image);
                        free(net);
                        free(cmd);
                    }

                    free(pid_s);
                    free(text);
                    free(path);
                }
            }
            pos += (long)d->d_reclen;
        }
    }

    (void)close(fd);
    free(cdir);
    return (nread < 0) ? -1 : 0;
}

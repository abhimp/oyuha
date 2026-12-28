#include "pasta.h"
#include "http.h"
#include "std.h"
#include "sha/sha256.h"
#include "syscall/syscall.h"

#define ERR_EEXIST (-17)

#define PASTA_BASE_URL \
    "https://github.com/abhimp/pasta-static/releases/download/" PASTA_VERSION "/"

#if defined(__x86_64__)
#define HOST_PASTA_ASSET  "pasta-linux-amd64"
#define HOST_PASTA_SHA256 "1337c55c8a27a95ee0bc2854b98089ca16cf034ff15a592f3f072d129be17a9d"
#elif defined(__aarch64__)
#define HOST_PASTA_ASSET  "pasta-linux-arm64"
#define HOST_PASTA_SHA256 "1762ac6dcccceafb3e2e443b732df34704cdfe4a4bfeae077fe66d660a12a737"
#elif defined(__i386__)
#define HOST_PASTA_ASSET  "pasta-linux-386"
#define HOST_PASTA_SHA256 "94ad4bd06d30f8501b75204d9213fe07f4e404bf72069873ea8d7dff28e31403"
#else
#error "Unsupported architecture for oyuha pasta integration"
#endif

static void log_err(const char *s)
{
    unsigned long len = cstr_len(s);
    unsigned long w = 0;
    while (w < len) {
        long n = write(STDERR_FD, s + w, len - w);
        if (n <= 0) {
            break;
        }
        w += (unsigned long)n;
    }
}

static void log_msg(const char *s)
{
    log_err("[oyuha] ");
    log_err(s);
    log_err("\n");
}

static int streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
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

static char *cat2(const char *a, const char *b)
{
    unsigned long la = cstr_len(a);
    unsigned long lb = cstr_len(b);
    char *out = (char *)malloc(la + lb + 1);
    unsigned long i, p = 0;
    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < la; i++) out[p++] = a[i];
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

static int verify_sha256(const char *path, const char *expected_hex)
{
    unsigned char buf[8192];
    struct sha256_ctx ctx;
    unsigned char sum[SHA256_DIGEST_SIZE];
    char hex[SHA256_HEX_SIZE];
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
    sha256_final(&ctx, sum);
    sha256_hex(sum, hex);
    if (!streq(hex, expected_hex)) {
        log_err("[oyuha] pasta sha256 mismatch (got ");
        log_err(hex);
        log_err(")\n");
        return -1;
    }
    return 0;
}

static void fmt_long(long v, char *buf)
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

const char *pasta_asset_name(void)
{
    return HOST_PASTA_ASSET;
}

const char *pasta_asset_sha256(void)
{
    return HOST_PASTA_SHA256;
}

char *pasta_resolve(const char *cache_dir)
{
    char *found;
    char *bin_dir;
    char *cached_path;
    char *hdr_path;
    char *url;
    enum oyuha_dl_tool tool;
    int status;

    /* 1. Prefer system pasta in $PATH */
    found = find_in_path("pasta");
    if (found) {
        return found;
    }

    if (!cache_dir || cache_dir[0] == '\0') {
        log_err("[oyuha] pasta not found in PATH and no cache directory set\n");
        return (char *)0;
    }

    /* 2. Check cached binary in <cache_dir>/bin/pasta */
    bin_dir = cat2(cache_dir, "/bin");
    cached_path = bin_dir ? cat2(bin_dir, "/pasta") : (char *)0;
    if (!bin_dir || !cached_path) {
        free(cached_path);
        free(bin_dir);
        return (char *)0;
    }
    if (sys_faccessat(AT_FDCWD, cached_path, X_OK, 0) == 0) {
        free(bin_dir);
        return cached_path;
    }

    /* 3. Download pinned static musl binary for host CPU arch */
    tool = http_detect_tool();
    if (tool == OYUHA_DL_NONE) {
        log_err("[oyuha] pasta not found and neither curl nor wget available to download it\n");
        free(cached_path);
        free(bin_dir);
        return (char *)0;
    }

    if (mkdir_p(bin_dir) != 0) {
        log_err("[oyuha] failed to create pasta cache directory\n");
        free(cached_path);
        free(bin_dir);
        return (char *)0;
    }

    hdr_path = cat2(bin_dir, "/.pasta.hdr.tmp");
    url = cat2(PASTA_BASE_URL, HOST_PASTA_ASSET);
    free(bin_dir);
    if (!hdr_path || !url) {
        free(url);
        free(hdr_path);
        free(cached_path);
        return (char *)0;
    }

    log_msg("downloading " HOST_PASTA_ASSET " (" PASTA_VERSION ")");
    status = http_get(tool, url, cached_path, hdr_path, (const char *)0, (const char *)0, (char **)0);
    (void)sys_unlinkat(AT_FDCWD, hdr_path, 0);
    free(hdr_path);
    free(url);

    if (status != 200) {
        (void)sys_unlinkat(AT_FDCWD, cached_path, 0);
        log_err("[oyuha] failed to download pasta\n");
        free(cached_path);
        return (char *)0;
    }

    if (verify_sha256(cached_path, HOST_PASTA_SHA256) != 0) {
        (void)sys_unlinkat(AT_FDCWD, cached_path, 0);
        free(cached_path);
        return (char *)0;
    }

    if (sys_fchmodat(AT_FDCWD, cached_path, 0755) < 0) {
        (void)sys_unlinkat(AT_FDCWD, cached_path, 0);
        log_err("[oyuha] failed to chmod pasta binary\n");
        free(cached_path);
        return (char *)0;
    }

    return cached_path;
}

int pasta_attach(const char *pasta_bin, long target_pid)
{
    char pid_buf[32];
    char *argv[5];
    long pid;
    int status = 0;

    if (!pasta_bin || target_pid <= 0) {
        return -1;
    }

    fmt_long(target_pid, pid_buf);
    argv[0] = (char *)"pasta";
    argv[1] = (char *)"--config-net";
    argv[2] = (char *)"--quiet";
    argv[3] = pid_buf;
    argv[4] = (char *)0;

    pid = sys_fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        (void)sys_execve(pasta_bin, argv, std_envp());
        sys_exit(127);
    }

    while (sys_wait4(pid, &status, 0, (void *)0) < 0) {
        /* retry if interrupted */
    }
    return ((status & 0x7F) == 0 && ((status >> 8) & 0xFF) == 0) ? 0 : -1;
}

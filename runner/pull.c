#include "pull.h"
#include "std.h"
#include "json/json.h"
#include "sha/sha256.h"
#include "tar/tar.h"
#include "syscall/syscall.h"

#define ERR_EEXIST (-17)

#define ACCEPT_MANIFEST \
    "application/vnd.oci.image.index.v1+json," \
    "application/vnd.docker.distribution.manifest.list.v2+json," \
    "application/vnd.oci.image.manifest.v1+json," \
    "application/vnd.docker.distribution.manifest.v2+json"

#if defined(__x86_64__)
#define HOST_OCI_ARCH "amd64"
#elif defined(__aarch64__)
#define HOST_OCI_ARCH "arm64"
#elif defined(__i386__)
#define HOST_OCI_ARCH "386"
#else
#error "Unsupported architecture for oyuha puller"
#endif

static void log_err(const char *s)
{
    unsigned long len = cstr_len(s);
    unsigned long w = 0;
    while (w < len) {
        long n = write(STDERR_FD, s + w, len - w);
        if (n <= 0) break;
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
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

static char to_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int starts_with_ci(const char *s, const char *prefix)
{
    while (*prefix) {
        if (to_lower(*s++) != to_lower(*prefix++)) return 0;
    }
    return 1;
}

static int contains_char(const char *s, unsigned long len, char ch)
{
    unsigned long i;
    for (i = 0; i < len; i++) {
        if (s[i] == ch) return 1;
    }
    return 0;
}

static char *dup_n(const char *s, unsigned long len)
{
    char *p = (char *)malloc(len + 1);
    unsigned long i;
    if (!p) return (char *)0;
    for (i = 0; i < len; i++) p[i] = s[i];
    p[len] = '\0';
    return p;
}

static char *dup_s(const char *s)
{
    return dup_n(s, cstr_len(s));
}

static char *str_cat3(const char *a, const char *b, const char *c)
{
    unsigned long la = cstr_len(a), lb = cstr_len(b), lc = cstr_len(c);
    char *out = (char *)malloc(la + lb + lc + 1);
    unsigned long i, p = 0;
    if (!out) return (char *)0;
    for (i = 0; i < la; i++) out[p++] = a[i];
    for (i = 0; i < lb; i++) out[p++] = b[i];
    for (i = 0; i < lc; i++) out[p++] = c[i];
    out[p] = '\0';
    return out;
}

static char *str_cat5(const char *a, const char *b, const char *c, const char *d, const char *e)
{
    unsigned long la = cstr_len(a), lb = cstr_len(b), lc = cstr_len(c);
    unsigned long ld = cstr_len(d), le = cstr_len(e);
    char *out = (char *)malloc(la + lb + lc + ld + le + 1);
    unsigned long i, p = 0;
    if (!out) return (char *)0;
    for (i = 0; i < la; i++) out[p++] = a[i];
    for (i = 0; i < lb; i++) out[p++] = b[i];
    for (i = 0; i < lc; i++) out[p++] = c[i];
    for (i = 0; i < ld; i++) out[p++] = d[i];
    for (i = 0; i < le; i++) out[p++] = e[i];
    out[p] = '\0';
    return out;
}

static int mkdir_p(const char *dir)
{
    char *tmp = dup_s(dir);
    unsigned long i;
    long r;
    if (!tmp) return -1;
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

static unsigned char *read_file_all(const char *path, unsigned long *out_len)
{
    long fd = open(path, O_RDONLY, 0);
    long sz;
    unsigned char *buf;
    unsigned long got = 0;
    if (fd < 0) return (unsigned char *)0;
    sz = seek(fd, 0, SEEK_END);
    if (sz < 0) { (void)close(fd); return (unsigned char *)0; }
    (void)seek(fd, 0, SEEK_SET);
    buf = (unsigned char *)malloc((unsigned long)sz + 1);
    if (!buf) { (void)close(fd); return (unsigned char *)0; }
    while (got < (unsigned long)sz) {
        long n = read(fd, buf + got, (unsigned long)sz - got);
        if (n <= 0) {
            free(buf);
            (void)close(fd);
            return (unsigned char *)0;
        }
        got += (unsigned long)n;
    }
    buf[got] = '\0';
    (void)close(fd);
    *out_len = got;
    return buf;
}

static int copy_file(const char *src, const char *dst, long mode)
{
    unsigned char buf[8192];
    long sfd = open(src, O_RDONLY, 0);
    long dfd;
    long n;
    if (sfd < 0) return -1;
    (void)sys_unlinkat(AT_FDCWD, dst, 0);
    dfd = create(dst, mode);
    if (dfd < 0) { (void)close(sfd); return -1; }
    while ((n = read(sfd, buf, sizeof(buf))) > 0) {
        unsigned long w = 0;
        while (w < (unsigned long)n) {
            long r = write(dfd, buf + w, (unsigned long)n - w);
            if (r <= 0) {
                (void)close(sfd);
                (void)close(dfd);
                return -1;
            }
            w += (unsigned long)r;
        }
    }
    (void)close(sfd);
    (void)close(dfd);
    return (n < 0) ? -1 : 0;
}

/* --- Image reference parsing --- */

int image_ref_parse(const char *raw, struct oyuha_image_ref *out)
{
    unsigned long len, i;
    const char *rest_end;
    const char *ref_str = "latest";
    const char *reg_str = "registry-1.docker.io";
    const char *repo_start;
    unsigned long repo_len;
    unsigned long slash_pos;
    unsigned long last_slash;
    int has_at = 0;
    unsigned long at_pos = 0;

    out->registry = (char *)0;
    out->repo = (char *)0;
    out->ref = (char *)0;
    out->safe_key = (char *)0;
    out->hostname = (char *)0;

    if (!raw || raw[0] == '\0') return -1;
    len = cstr_len(raw);
    rest_end = raw + len;

    /* Extract @sha256:... before inspecting ':' */
    for (i = 0; i < len; i++) {
        if (raw[i] == '@') {
            has_at = 1;
            at_pos = i;
            break;
        }
    }
    if (has_at) {
        ref_str = raw + at_pos + 1;
        rest_end = raw + at_pos;
    } else {
        /* Split tag on ':' only after the last '/' */
        last_slash = 0;
        for (i = 0; i < len; i++) {
            if (raw[i] == '/') last_slash = i + 1;
        }
        for (i = last_slash; i < len; i++) {
            if (raw[i] == ':') {
                ref_str = raw + i + 1;
                rest_end = raw + i;
                break;
            }
        }
    }

    repo_start = raw;
    repo_len = (unsigned long)(rest_end - raw);
    if (repo_len == 0 || ref_str[0] == '\0') return -1;

    /* Check if first path segment is a registry host ('.', ':', or "localhost") */
    slash_pos = repo_len;
    for (i = 0; i < repo_len; i++) {
        if (raw[i] == '/') {
            slash_pos = i;
            break;
        }
    }
    if (slash_pos < repo_len) {
        int is_host = contains_char(raw, slash_pos, '.') ||
                      contains_char(raw, slash_pos, ':') ||
                      (slash_pos == 9 && starts_with_ci(raw, "localhost"));
        if (is_host) {
            out->registry = dup_n(raw, slash_pos);
            repo_start = raw + slash_pos + 1;
            repo_len = (unsigned long)(rest_end - repo_start);
        }
    }

    if (!out->registry) {
        out->registry = dup_s(reg_str);
    }
    if (!out->registry || repo_len == 0) goto fail;

    /* Normalize Docker Hub aliases and implicit library/ namespace */
    if (streq(out->registry, "docker.io") ||
        streq(out->registry, "index.docker.io") ||
        streq(out->registry, "registry-1.docker.io")) {
        free(out->registry);
        out->registry = dup_s("registry-1.docker.io");
        if (!out->registry) goto fail;
        if (!contains_char(repo_start, repo_len, '/')) {
            char *tmp = dup_n(repo_start, repo_len);
            if (!tmp) goto fail;
            out->repo = str_cat3("library/", tmp, "");
            free(tmp);
        } else {
            out->repo = dup_n(repo_start, repo_len);
        }
    } else {
        out->repo = dup_n(repo_start, repo_len);
    }

    out->ref = dup_s(ref_str);
    if (!out->repo || !out->ref) goto fail;

    /* Safe filesystem cache key */
    out->safe_key = str_cat5(out->registry, "_", out->repo, "_", out->ref);
    if (!out->safe_key) goto fail;
    for (i = 0; out->safe_key[i] != '\0'; i++) {
        char c = out->safe_key[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) out->safe_key[i] = '_';
    }

    /* Hostname from last segment of repo */
    {
        const char *base = out->repo;
        for (i = 0; out->repo[i] != '\0'; i++) {
            if (out->repo[i] == '/' && out->repo[i + 1] != '\0') {
                base = out->repo + i + 1;
            }
        }
        out->hostname = dup_s(base);
        if (!out->hostname) goto fail;
        for (i = 0; out->hostname[i] != '\0'; i++) {
            char c = out->hostname[i];
            int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
            if (!ok) out->hostname[i] = '-';
        }
    }

    return 0;

fail:
    image_ref_free(out);
    return -1;
}

void image_ref_free(struct oyuha_image_ref *ref)
{
    if (!ref) return;
    free(ref->registry);
    free(ref->repo);
    free(ref->ref);
    free(ref->safe_key);
    free(ref->hostname);
    ref->registry = (char *)0;
    ref->repo = (char *)0;
    ref->ref = (char *)0;
    ref->safe_key = (char *)0;
    ref->hostname = (char *)0;
}

/* --- HTTP downloader via curl or wget (no libc, no bash) --- */

enum dl_tool {
    DL_NONE = 0,
    DL_CURL = 1,
    DL_WGET = 2
};

static enum dl_tool detect_downloader(void)
{
    char *p = find_in_path("curl");
    if (p) { free(p); return DL_CURL; }
    p = find_in_path("wget");
    if (p) { free(p); return DL_WGET; }
    return DL_NONE;
}

static int parse_http_headers(const char *hdr_path, char **out_www_auth)
{
    unsigned long len = 0;
    unsigned char *buf = read_file_all(hdr_path, &len);
    int status = 0;
    char *www_auth = (char *)0;
    unsigned long pos = 0;

    if (!buf) {
        if (out_www_auth) *out_www_auth = (char *)0;
        return 0;
    }

    while (pos < len) {
        unsigned long line_start = pos;
        unsigned long line_end;
        unsigned long trim_end;
        const char *line;
        unsigned long llen;

        while (pos < len && buf[pos] != '\n') pos++;
        line_end = pos;
        if (pos < len) pos++;

        trim_end = line_end;
        while (trim_end > line_start && (buf[trim_end - 1] == '\r' || buf[trim_end - 1] == ' ' || buf[trim_end - 1] == '\t')) {
            trim_end--;
        }
        line = (const char *)(buf + line_start);
        llen = trim_end - line_start;

        /* Skip leading spaces emitted by `wget -S` on stderr */
        while (llen > 0 && (*line == ' ' || *line == '\t')) {
            line++;
            llen--;
        }

        /* HTTP/2 status lines (e.g. "HTTP/2 401") are only 10 bytes */
        if (llen >= 10 && starts_with_ci(line, "HTTP/")) {
            unsigned long sp = 0;
            while (sp < llen && line[sp] != ' ') sp++;
            while (sp < llen && line[sp] == ' ') sp++;
            if (sp + 3 <= llen &&
                line[sp] >= '0' && line[sp] <= '9' &&
                line[sp + 1] >= '0' && line[sp + 1] <= '9' &&
                line[sp + 2] >= '0' && line[sp + 2] <= '9') {
                status = (line[sp] - '0') * 100 + (line[sp + 1] - '0') * 10 + (line[sp + 2] - '0');
                /* Reset challenge when entering a new redirect response block */
                free(www_auth);
                www_auth = (char *)0;
            }
        } else if (llen > 17 && starts_with_ci(line, "www-authenticate:")) {
            const char *val = line + 17;
            unsigned long vlen = llen - 17;
            while (vlen > 0 && (*val == ' ' || *val == '\t')) { val++; vlen--; }
            free(www_auth);
            www_auth = dup_n(val, vlen);
        }
    }

    free(buf);
    if (out_www_auth) {
        *out_www_auth = www_auth;
    } else {
        free(www_auth);
    }
    return status;
}

static int http_get(enum dl_tool tool, const char *url, const char *out_path,
                    const char *hdr_path, const char *accept, const char *token,
                    char **out_www_auth)
{
    char *argv[16];
    int argc = 0;
    char *h_accept = (char *)0;
    char *h_auth = (char *)0;
    int status;

    (void)sys_unlinkat(AT_FDCWD, hdr_path, 0);

    if (tool == DL_CURL) {
        argv[argc++] = (char *)"curl";
        argv[argc++] = (char *)"-sS";
        argv[argc++] = (char *)"-L";
        argv[argc++] = (char *)"-D";
        argv[argc++] = (char *)hdr_path;
        argv[argc++] = (char *)"-o";
        argv[argc++] = (char *)out_path;
        if (accept && accept[0] != '\0') {
            h_accept = str_cat3("Accept: ", accept, "");
            argv[argc++] = (char *)"-H";
            argv[argc++] = h_accept;
        }
        if (token && token[0] != '\0') {
            h_auth = str_cat3("Authorization: Bearer ", token, "");
            argv[argc++] = (char *)"-H";
            argv[argc++] = h_auth;
        }
        argv[argc++] = (char *)url;
        argv[argc] = (char *)0;
        (void)exec_cmd(argv, (const char *)0);
    } else {
        argv[argc++] = (char *)"wget";
        argv[argc++] = (char *)"-q";
        argv[argc++] = (char *)"-S";
        argv[argc++] = (char *)"-O";
        argv[argc++] = (char *)out_path;
        if (accept && accept[0] != '\0') {
            h_accept = str_cat3("--header=Accept: ", accept, "");
            argv[argc++] = h_accept;
        }
        if (token && token[0] != '\0') {
            h_auth = str_cat3("--header=Authorization: Bearer ", token, "");
            argv[argc++] = h_auth;
        }
        argv[argc++] = (char *)url;
        argv[argc] = (char *)0;
        (void)exec_cmd(argv, hdr_path);
    }

    free(h_accept);
    free(h_auth);

    status = parse_http_headers(hdr_path, out_www_auth);
    return status;
}

/* --- WWW-Authenticate Bearer token exchange --- */

static char *extract_param(const char *chal, const char *key)
{
    unsigned long klen = cstr_len(key);
    const char *p = chal;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        if (starts_with_ci(p, key) && p[klen] == '=' && p[klen + 1] == '"') {
            const char *val = p + klen + 2;
            const char *end = val;
            while (*end && *end != '"') end++;
            return dup_n(val, (unsigned long)(end - val));
        }
        while (*p && *p != ',') p++;
    }
    return (char *)0;
}

static char *url_encode(const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    unsigned long len = cstr_len(s);
    char *out = (char *)malloc(len * 3 + 1);
    unsigned long i, p = 0;
    if (!out) return (char *)0;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        int unres = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unres) {
            out[p++] = (char)c;
        } else {
            out[p++] = '%';
            out[p++] = hex[c >> 4];
            out[p++] = hex[c & 0x0F];
        }
    }
    out[p] = '\0';
    return out;
}

static char *fetch_bearer_token(enum dl_tool tool, const char *www_auth,
                                const char *tmp_body, const char *tmp_hdr)
{
    char *realm, *service, *scope, *svc_enc = (char *)0, *scp_enc = (char *)0;
    char *url = (char *)0;
    unsigned char *body = (unsigned char *)0;
    unsigned long blen = 0;
    struct json_value *doc;
    const char *tok;
    char *res = (char *)0;
    int status;

    if (!www_auth || !starts_with_ci(www_auth, "bearer ")) {
        return (char *)0;
    }

    realm = extract_param(www_auth + 7, "realm");
    if (!realm) return (char *)0;
    service = extract_param(www_auth + 7, "service");
    scope = extract_param(www_auth + 7, "scope");

    if (service) svc_enc = url_encode(service);
    if (scope) scp_enc = url_encode(scope);

    if (svc_enc && scp_enc) {
        url = str_cat5(realm, "?service=", svc_enc, "&scope=", scp_enc);
    } else if (svc_enc) {
        url = str_cat3(realm, "?service=", svc_enc);
    } else if (scp_enc) {
        url = str_cat3(realm, "?scope=", scp_enc);
    } else {
        url = dup_s(realm);
    }

    free(realm);
    free(service);
    free(scope);
    free(svc_enc);
    free(scp_enc);
    if (!url) return (char *)0;

    status = http_get(tool, url, tmp_body, tmp_hdr, (const char *)0, (const char *)0, (char **)0);
    free(url);
    if (status != 200) return (char *)0;

    body = read_file_all(tmp_body, &blen);
    if (!body) return (char *)0;

    doc = json_parse((const char *)body, blen);
    free(body);
    if (!doc) return (char *)0;

    tok = json_get_str(doc, "token");
    if (!tok) tok = json_get_str(doc, "access_token");
    if (tok && tok[0] != '\0') {
        res = dup_s(tok);
    }
    json_free(doc);
    return res;
}

static int verify_sha256_file(const char *path, const char *digest)
{
    unsigned char buf[8192];
    struct sha256_ctx ctx;
    unsigned char sum[SHA256_DIGEST_SIZE];
    char hex[SHA256_HEX_SIZE];
    long fd;
    long n;

    if (!starts_with_ci(digest, "sha256:")) {
        return 0; /* non-sha256 digest skipped */
    }
    fd = open(path, O_RDONLY, 0);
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
    if (!streq(hex, digest + 7)) {
        log_err("[oyuha] sha256 mismatch for ");
        log_err(digest);
        log_err("\n");
        return -1;
    }
    return 0;
}

static char *digest_to_blob_path(const char *blobs_dir, const char *digest)
{
    char *san = dup_s(digest);
    char *out;
    unsigned long i;
    if (!san) return (char *)0;
    for (i = 0; san[i] != '\0'; i++) {
        if (san[i] == ':') san[i] = '_';
    }
    out = str_cat3(blobs_dir, "/", san);
    free(san);
    return out;
}

static char *fetch_blob(enum dl_tool tool, const struct oyuha_image_ref *ref,
                        const char *blobs_dir, const char *digest,
                        char **token_io, const char *tmp_hdr)
{
    char *blob_path = digest_to_blob_path(blobs_dir, digest);
    char *url;
    char *www_auth = (char *)0;
    int status;

    if (!blob_path) return (char *)0;

    if (sys_faccessat(AT_FDCWD, blob_path, F_OK, 0) == 0) {
        if (verify_sha256_file(blob_path, digest) == 0) {
            return blob_path;
        }
        (void)sys_unlinkat(AT_FDCWD, blob_path, 0);
    }

    url = str_cat5("https://", ref->registry, "/v2/", ref->repo, "/blobs/");
    if (!url) { free(blob_path); return (char *)0; }
    {
        char *full = str_cat3(url, digest, "");
        free(url);
        url = full;
    }
    if (!url) { free(blob_path); return (char *)0; }

    status = http_get(tool, url, blob_path, tmp_hdr, (const char *)0, *token_io, &www_auth);
    if (status == 401 && www_auth) {
        char *tmp_tok_body = str_cat3(blobs_dir, "/.tok.tmp", "");
        char *new_tok = tmp_tok_body ? fetch_bearer_token(tool, www_auth, tmp_tok_body, tmp_hdr) : (char *)0;
        if (tmp_tok_body) {
            (void)sys_unlinkat(AT_FDCWD, tmp_tok_body, 0);
            free(tmp_tok_body);
        }
        if (new_tok) {
            free(*token_io);
            *token_io = new_tok;
            free(www_auth);
            www_auth = (char *)0;
            status = http_get(tool, url, blob_path, tmp_hdr, (const char *)0, *token_io, &www_auth);
        }
    }
    free(www_auth);
    free(url);

    if (status != 200) {
        (void)sys_unlinkat(AT_FDCWD, blob_path, 0);
        log_err("[oyuha] failed to fetch blob ");
        log_err(digest);
        log_err("\n");
        free(blob_path);
        return (char *)0;
    }

    if (verify_sha256_file(blob_path, digest) != 0) {
        (void)sys_unlinkat(AT_FDCWD, blob_path, 0);
        free(blob_path);
        return (char *)0;
    }

    return blob_path;
}

int pull_image(const struct oyuha_image_ref *ref, const char *cache_dir, const char *img_dir)
{
    enum dl_tool tool = detect_downloader();
    char *blobs_dir = (char *)0;
    char *rootfs_dir = (char *)0;
    char *cfg_dst = (char *)0;
    char *tmp_hdr = (char *)0;
    char *tmp_body = (char *)0;
    char *url = (char *)0;
    char *www_auth = (char *)0;
    char *token = (char *)0;
    unsigned char *manifest_buf = (unsigned char *)0;
    unsigned long manifest_len = 0;
    struct json_value *doc = (struct json_value *)0;
    const struct json_value *manifests;
    const struct json_value *layers;
    const char *cfg_digest;
    char *cfg_blob = (char *)0;
    unsigned long i;
    int status;
    int rc = -1;

    if (tool == DL_NONE) {
        log_err("[oyuha] neither curl nor wget found in PATH\n");
        return -1;
    }

    blobs_dir  = str_cat3(cache_dir, "/blobs", "");
    rootfs_dir = str_cat3(img_dir, "/rootfs", "");
    cfg_dst    = str_cat3(img_dir, "/config.json", "");
    tmp_hdr    = str_cat3(cache_dir, "/.hdr.tmp", "");
    tmp_body   = str_cat3(cache_dir, "/.body.tmp", "");
    if (!blobs_dir || !rootfs_dir || !cfg_dst || !tmp_hdr || !tmp_body) goto out;

    if (mkdir_p(blobs_dir) != 0 || mkdir_p(rootfs_dir) != 0) {
        log_err("[oyuha] failed to create cache directories\n");
        goto out;
    }

    {
        char *base_url = str_cat5("https://", ref->registry, "/v2/", ref->repo, "/manifests/");
        if (!base_url) goto out;
        url = str_cat3(base_url, ref->ref, "");
        free(base_url);
        if (!url) goto out;
    }

    log_msg(ref->repo);
    status = http_get(tool, url, tmp_body, tmp_hdr, ACCEPT_MANIFEST, token, &www_auth);
    if (status == 401 && www_auth) {
        char *tmp_tok = str_cat3(cache_dir, "/.tok.tmp", "");
        token = tmp_tok ? fetch_bearer_token(tool, www_auth, tmp_tok, tmp_hdr) : (char *)0;
        if (tmp_tok) {
            (void)sys_unlinkat(AT_FDCWD, tmp_tok, 0);
            free(tmp_tok);
        }
        if (!token) {
            log_err("[oyuha] registry auth failed\n");
            goto out;
        }
        free(www_auth);
        www_auth = (char *)0;
        status = http_get(tool, url, tmp_body, tmp_hdr, ACCEPT_MANIFEST, token, &www_auth);
    }
    if (status != 200) {
        char sbuf[16];
        sbuf[0] = (char)('0' + ((status / 100) % 10));
        sbuf[1] = (char)('0' + ((status / 10) % 10));
        sbuf[2] = (char)('0' + (status % 10));
        sbuf[3] = '\0';
        log_err("[oyuha] failed to fetch manifest (HTTP ");
        log_err(sbuf);
        log_err(")\n");
        goto out;
    }

    manifest_buf = read_file_all(tmp_body, &manifest_len);
    if (!manifest_buf) goto out;
    doc = json_parse((const char *)manifest_buf, manifest_len);
    free(manifest_buf);
    manifest_buf = (unsigned char *)0;
    if (!doc) {
        log_err("[oyuha] invalid manifest JSON\n");
        goto out;
    }

    /* Resolve multi-arch OCI index / Docker manifest list */
    manifests = json_get(doc, "manifests");
    if (manifests && manifests->type == JSON_ARRAY) {
        const char *plat_digest = (const char *)0;
        char *plat_copy;
        for (i = 0; i < manifests->v.arr.len; i++) {
            const struct json_value *m = json_at(manifests, i);
            const struct json_value *p = json_get(m, "platform");
            const char *os = json_get_str(p, "os");
            const char *arch = json_get_str(p, "architecture");
            if (os && arch && streq(os, "linux") && streq(arch, HOST_OCI_ARCH)) {
                plat_digest = json_get_str(m, "digest");
                break;
            }
        }
        if (!plat_digest) {
            log_err("[oyuha] no linux/" HOST_OCI_ARCH " manifest found\n");
            goto out;
        }
        plat_copy = dup_s(plat_digest);
        json_free(doc);
        doc = (struct json_value *)0;
        if (!plat_copy) goto out;

        free(url);
        {
            char *base_url = str_cat5("https://", ref->registry, "/v2/", ref->repo, "/manifests/");
            url = base_url ? str_cat3(base_url, plat_copy, "") : (char *)0;
            free(base_url);
        }
        free(plat_copy);
        if (!url) goto out;

        free(www_auth);
        www_auth = (char *)0;
        status = http_get(tool, url, tmp_body, tmp_hdr, ACCEPT_MANIFEST, token, &www_auth);
        if (status != 200) {
            log_err("[oyuha] failed to fetch platform manifest\n");
            goto out;
        }
        manifest_buf = read_file_all(tmp_body, &manifest_len);
        if (!manifest_buf) goto out;
        doc = json_parse((const char *)manifest_buf, manifest_len);
        free(manifest_buf);
        manifest_buf = (unsigned char *)0;
        if (!doc) goto out;
    }

    cfg_digest = json_get_str(json_get(doc, "config"), "digest");
    if (!cfg_digest) {
        log_err("[oyuha] manifest missing config.digest\n");
        goto out;
    }
    cfg_blob = fetch_blob(tool, ref, blobs_dir, cfg_digest, &token, tmp_hdr);
    if (!cfg_blob) goto out;
    if (copy_file(cfg_blob, cfg_dst, 0644) != 0) {
        log_err("[oyuha] failed to save config.json\n");
        goto out;
    }

    layers = json_get(doc, "layers");
    if (!layers || layers->type != JSON_ARRAY || layers->v.arr.len == 0) {
        log_err("[oyuha] manifest has no layers\n");
        goto out;
    }

    for (i = 0; i < layers->v.arr.len; i++) {
        const char *ldig = json_get_str(json_at(layers, i), "digest");
        char *lblob;
        unsigned char *ldata;
        unsigned long llen = 0;
        int trc;

        if (!ldig) goto out;
        log_msg(ldig);

        lblob = fetch_blob(tool, ref, blobs_dir, ldig, &token, tmp_hdr);
        if (!lblob) goto out;

        ldata = read_file_all(lblob, &llen);
        free(lblob);
        if (!ldata) {
            log_err("[oyuha] failed to read layer blob\n");
            goto out;
        }

        trc = tar_extract_auto(ldata, llen, rootfs_dir);
        free(ldata);
        if (trc != TAR_OK) {
            log_err("[oyuha] failed to extract layer\n");
            goto out;
        }
    }

    /* Copy host DNS files for host-network resolution */
    {
        char *etc_dir = str_cat3(rootfs_dir, "/etc", "");
        char *dst_resolv = str_cat3(rootfs_dir, "/etc/resolv.conf", "");
        char *dst_hosts = str_cat3(rootfs_dir, "/etc/hosts", "");
        if (etc_dir && dst_resolv && dst_hosts) {
            (void)mkdir_p(etc_dir);
            (void)copy_file("/etc/resolv.conf", dst_resolv, 0644);
            (void)copy_file("/etc/hosts", dst_hosts, 0644);
        }
        free(etc_dir);
        free(dst_resolv);
        free(dst_hosts);
    }

    /* Mark image cache entry complete only after all layers extracted cleanly */
    {
        char *ready = str_cat3(img_dir, "/.ready", "");
        if (ready) {
            long rfd = create(ready, 0644);
            if (rfd >= 0) (void)close(rfd);
            free(ready);
        }
    }

    rc = 0;

out:
    if (tmp_hdr) (void)sys_unlinkat(AT_FDCWD, tmp_hdr, 0);
    if (tmp_body) (void)sys_unlinkat(AT_FDCWD, tmp_body, 0);
    free(cfg_blob);
    json_free(doc);
    free(manifest_buf);
    free(token);
    free(www_auth);
    free(url);
    free(tmp_body);
    free(tmp_hdr);
    free(cfg_dst);
    free(rootfs_dir);
    free(blobs_dir);
    return rc;
}

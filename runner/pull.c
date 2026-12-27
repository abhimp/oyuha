#include "pull.h"
#include "http.h"
#include "unpack.h"
#include "std.h"
#include "json/json.h"
#include "sha/sha256.h"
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

static void log_http_status_err(const char *what, int status)
{
    char sbuf[4];
    sbuf[0] = (char)('0' + ((status / 100) % 10));
    sbuf[1] = (char)('0' + ((status / 10) % 10));
    sbuf[2] = (char)('0' + (status % 10));
    sbuf[3] = '\0';
    log_err("[oyuha] ");
    log_err(what);
    log_err(" (HTTP ");
    log_err(sbuf);
    log_err(")\n");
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

static char *make_registry_url(const struct oyuha_image_ref *ref, const char *kind, const char *tail)
{
    char *base = str_cat5(ref->scheme, "://", ref->registry, "/v2/", ref->repo);
    char *mid;
    char *full;
    if (!base) return (char *)0;
    mid = str_cat3(base, "/", kind);
    free(base);
    if (!mid) return (char *)0;
    full = str_cat3(mid, "/", tail);
    free(mid);
    return full;
}

/* --- Image reference parsing (Docker Hub shorthand isolated below) --- */

static int is_local_registry(const char *host)
{
    return streq(host, "localhost") ||
           starts_with_ci(host, "localhost:") ||
           streq(host, "127.0.0.1") ||
           starts_with_ci(host, "127.0.0.1:");
}

/* Docker Hub defaults: docker.io / index.docker.io -> registry-1.docker.io
 * and single-segment repos (e.g. "ubuntu") -> "library/ubuntu". */
static int normalize_docker_hub_ref(struct oyuha_image_ref *out,
                                    const char *repo_start,
                                    unsigned long repo_len)
{
    if (!streq(out->registry, "docker.io") &&
        !streq(out->registry, "index.docker.io") &&
        !streq(out->registry, "registry-1.docker.io")) {
        return 0; /* not Docker Hub */
    }

    free(out->registry);
    out->registry = dup_s("registry-1.docker.io");
    if (!out->registry) {
        return -1;
    }
    if (!contains_char(repo_start, repo_len, '/')) {
        char *tmp = dup_n(repo_start, repo_len);
        if (!tmp) return -1;
        out->repo = str_cat3("library/", tmp, "");
        free(tmp);
    } else {
        out->repo = dup_n(repo_start, repo_len);
    }
    return out->repo ? 1 : -1;
}

int image_ref_parse(const char *raw, struct oyuha_image_ref *out)
{
    const char *p;
    const char *explicit_scheme = (const char *)0;
    unsigned long len, i;
    const char *rest_end;
    const char *ref_str = "latest";
    const char *repo_start;
    unsigned long repo_len;
    unsigned long slash_pos;
    unsigned long last_slash;
    int has_at = 0;
    unsigned long at_pos = 0;
    int norm_rc;

    out->scheme = (char *)0;
    out->registry = (char *)0;
    out->repo = (char *)0;
    out->ref = (char *)0;
    out->safe_key = (char *)0;
    out->hostname = (char *)0;

    if (!raw || raw[0] == '\0') return -1;

    p = raw;
    if (starts_with_ci(p, "https://")) {
        explicit_scheme = "https";
        p += 8;
    } else if (starts_with_ci(p, "http://")) {
        explicit_scheme = "http";
        p += 7;
    }

    len = cstr_len(p);
    if (len == 0) return -1;
    rest_end = p + len;

    /* Extract @sha256:... before inspecting ':' */
    for (i = 0; i < len; i++) {
        if (p[i] == '@') {
            has_at = 1;
            at_pos = i;
            break;
        }
    }
    if (has_at) {
        ref_str = p + at_pos + 1;
        rest_end = p + at_pos;
    } else {
        /* Split tag on ':' only after the last '/' */
        last_slash = 0;
        for (i = 0; i < len; i++) {
            if (p[i] == '/') last_slash = i + 1;
        }
        for (i = last_slash; i < len; i++) {
            if (p[i] == ':') {
                ref_str = p + i + 1;
                rest_end = p + i;
                break;
            }
        }
    }

    repo_start = p;
    repo_len = (unsigned long)(rest_end - p);
    if (repo_len == 0 || ref_str[0] == '\0') return -1;

    /* Check if first path segment is a registry host ('.', ':', or "localhost") */
    slash_pos = repo_len;
    for (i = 0; i < repo_len; i++) {
        if (p[i] == '/') {
            slash_pos = i;
            break;
        }
    }
    if (slash_pos < repo_len) {
        int is_host = explicit_scheme != (const char *)0 ||
                      contains_char(p, slash_pos, '.') ||
                      contains_char(p, slash_pos, ':') ||
                      (slash_pos == 9 && starts_with_ci(p, "localhost"));
        if (is_host) {
            out->registry = dup_n(p, slash_pos);
            repo_start = p + slash_pos + 1;
            repo_len = (unsigned long)(rest_end - repo_start);
        }
    }

    if (!out->registry) {
        out->registry = dup_s("registry-1.docker.io");
    }
    if (!out->registry || repo_len == 0) goto fail;

    norm_rc = normalize_docker_hub_ref(out, repo_start, repo_len);
    if (norm_rc < 0) goto fail;
    if (norm_rc == 0) {
        out->repo = dup_n(repo_start, repo_len);
    }

    if (explicit_scheme) {
        out->scheme = dup_s(explicit_scheme);
    } else if (is_local_registry(out->registry)) {
        out->scheme = dup_s("http");
    } else {
        out->scheme = dup_s("https");
    }

    out->ref = dup_s(ref_str);
    if (!out->scheme || !out->repo || !out->ref) goto fail;

    /* Safe filesystem cache key (kept scheme-free for compatibility with existing cache) */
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
    free(ref->scheme);
    free(ref->registry);
    free(ref->repo);
    free(ref->ref);
    free(ref->safe_key);
    free(ref->hostname);
    ref->scheme = (char *)0;
    ref->registry = (char *)0;
    ref->repo = (char *)0;
    ref->ref = (char *)0;
    ref->safe_key = (char *)0;
    ref->hostname = (char *)0;
}

/* --- OCI Registry Bearer token exchange & authenticated GET --- */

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

static char *fetch_bearer_token(enum oyuha_dl_tool tool, const char *www_auth,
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

static int registry_get(enum oyuha_dl_tool tool, const char *url,
                        const char *out_path, const char *tmp_hdr, const char *tmp_tok,
                        const char *accept, char **token_io)
{
    char *www_auth = (char *)0;
    int status = http_get(tool, url, out_path, tmp_hdr, accept, *token_io, &www_auth);

    if (status == 401 && www_auth) {
        char *new_tok = fetch_bearer_token(tool, www_auth, tmp_tok, tmp_hdr);
        (void)sys_unlinkat(AT_FDCWD, tmp_tok, 0);
        if (new_tok) {
            free(*token_io);
            *token_io = new_tok;
            free(www_auth);
            www_auth = (char *)0;
            status = http_get(tool, url, out_path, tmp_hdr, accept, *token_io, &www_auth);
        }
    }

    free(www_auth);
    return status;
}

/* --- Content-addressed blob cache & digest verification --- */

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

static char *fetch_blob(enum oyuha_dl_tool tool, const struct oyuha_image_ref *ref,
                        const char *blobs_dir, const char *digest,
                        char **token_io, const char *tmp_hdr, const char *tmp_tok)
{
    char *blob_path = digest_to_blob_path(blobs_dir, digest);
    char *url;
    int status;

    if (!blob_path) return (char *)0;

    if (sys_faccessat(AT_FDCWD, blob_path, F_OK, 0) == 0) {
        if (verify_sha256_file(blob_path, digest) == 0) {
            return blob_path;
        }
        (void)sys_unlinkat(AT_FDCWD, blob_path, 0);
    }

    url = make_registry_url(ref, "blobs", digest);
    if (!url) {
        free(blob_path);
        return (char *)0;
    }

    status = registry_get(tool, url, blob_path, tmp_hdr, tmp_tok, (const char *)0, token_io);
    free(url);

    if (status != 200) {
        (void)sys_unlinkat(AT_FDCWD, blob_path, 0);
        log_http_status_err("failed to fetch blob", status);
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

/* --- OCI Distribution v2 image puller --- */

int pull_image(const struct oyuha_image_ref *ref, const char *cache_dir, const char *img_dir)
{
    enum oyuha_dl_tool tool = http_detect_tool();
    char *blobs_dir = (char *)0;
    char *tmp_hdr = (char *)0;
    char *tmp_body = (char *)0;
    char *tmp_tok = (char *)0;
    char *url = (char *)0;
    char *token = (char *)0;
    unsigned char *manifest_buf = (unsigned char *)0;
    unsigned long manifest_len = 0;
    struct json_value *doc = (struct json_value *)0;
    const struct json_value *manifests;
    const struct json_value *layers;
    const char *cfg_digest;
    char *cfg_blob = (char *)0;
    char **layer_blobs = (char **)0;
    unsigned long layer_count = 0;
    unsigned long i;
    int status;
    int rc = -1;

    if (tool == OYUHA_DL_NONE) {
        log_err("[oyuha] neither curl nor wget found in PATH\n");
        return -1;
    }

    blobs_dir = str_cat3(cache_dir, "/blobs", "");
    tmp_hdr   = str_cat3(cache_dir, "/.hdr.tmp", "");
    tmp_body  = str_cat3(cache_dir, "/.body.tmp", "");
    tmp_tok   = str_cat3(cache_dir, "/.tok.tmp", "");
    if (!blobs_dir || !tmp_hdr || !tmp_body || !tmp_tok) goto out;

    if (mkdir_p(blobs_dir) != 0) {
        log_err("[oyuha] failed to create cache directories\n");
        goto out;
    }

    url = make_registry_url(ref, "manifests", ref->ref);
    if (!url) goto out;

    log_msg(ref->repo);
    status = registry_get(tool, url, tmp_body, tmp_hdr, tmp_tok, ACCEPT_MANIFEST, &token);
    if (status != 200) {
        log_http_status_err("failed to fetch manifest", status);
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

    /* Resolve multi-arch OCI index / manifest list */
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
        url = make_registry_url(ref, "manifests", plat_copy);
        free(plat_copy);
        if (!url) goto out;

        status = registry_get(tool, url, tmp_body, tmp_hdr, tmp_tok, ACCEPT_MANIFEST, &token);
        if (status != 200) {
            log_http_status_err("failed to fetch platform manifest", status);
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
    cfg_blob = fetch_blob(tool, ref, blobs_dir, cfg_digest, &token, tmp_hdr, tmp_tok);
    if (!cfg_blob) goto out;

    layers = json_get(doc, "layers");
    if (!layers || layers->type != JSON_ARRAY || layers->v.arr.len == 0) {
        log_err("[oyuha] manifest has no layers\n");
        goto out;
    }

    layer_count = layers->v.arr.len;
    layer_blobs = (char **)calloc(layer_count, sizeof(char *));
    if (!layer_blobs) goto out;

    for (i = 0; i < layer_count; i++) {
        const char *ldig = json_get_str(json_at(layers, i), "digest");
        if (!ldig) goto out;
        log_msg(ldig);
        layer_blobs[i] = fetch_blob(tool, ref, blobs_dir, ldig, &token, tmp_hdr, tmp_tok);
        if (!layer_blobs[i]) goto out;
    }

    if (unpack_image_layers(cfg_blob, (const char *const *)layer_blobs, layer_count, img_dir) != 0) {
        log_err("[oyuha] failed to unpack image layers\n");
        goto out;
    }

    rc = 0;

out:
    if (tmp_hdr) (void)sys_unlinkat(AT_FDCWD, tmp_hdr, 0);
    if (tmp_body) (void)sys_unlinkat(AT_FDCWD, tmp_body, 0);
    if (tmp_tok) (void)sys_unlinkat(AT_FDCWD, tmp_tok, 0);
    if (layer_blobs) {
        for (i = 0; i < layer_count; i++) {
            free(layer_blobs[i]);
        }
        free(layer_blobs);
    }
    free(cfg_blob);
    json_free(doc);
    free(manifest_buf);
    free(token);
    free(url);
    free(tmp_tok);
    free(tmp_body);
    free(tmp_hdr);
    free(blobs_dir);
    return rc;
}

#include "http.h"
#include "std.h"
#include "syscall/syscall.h"

static char to_lower_ch(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int starts_with_ci(const char *s, const char *prefix)
{
    while (*prefix) {
        if (to_lower_ch(*s++) != to_lower_ch(*prefix++)) {
            return 0;
        }
    }
    return 1;
}

static char *dup_range(const char *s, unsigned long len)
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

static unsigned char *read_hdr_file(const char *path, unsigned long *out_len)
{
    long fd = open(path, O_RDONLY, 0);
    long sz;
    unsigned char *buf;
    unsigned long got = 0;

    if (fd < 0) {
        return (unsigned char *)0;
    }
    sz = seek(fd, 0, SEEK_END);
    if (sz < 0) {
        (void)close(fd);
        return (unsigned char *)0;
    }
    (void)seek(fd, 0, SEEK_SET);
    buf = (unsigned char *)malloc((unsigned long)sz + 1);
    if (!buf) {
        (void)close(fd);
        return (unsigned char *)0;
    }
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

enum oyuha_dl_tool http_detect_tool(void)
{
    char *p = find_in_path("curl");
    if (p) {
        free(p);
        return OYUHA_DL_CURL;
    }
    p = find_in_path("wget");
    if (p) {
        free(p);
        return OYUHA_DL_WGET;
    }
    return OYUHA_DL_NONE;
}

int http_parse_headers(const char *hdr_path, char **out_www_auth)
{
    unsigned long len = 0;
    unsigned char *buf = read_hdr_file(hdr_path, &len);
    int status = 0;
    char *www_auth = (char *)0;
    unsigned long pos = 0;

    if (!buf) {
        if (out_www_auth) {
            *out_www_auth = (char *)0;
        }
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
        while (trim_end > line_start &&
               (buf[trim_end - 1] == '\r' || buf[trim_end - 1] == ' ' || buf[trim_end - 1] == '\t')) {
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
            while (vlen > 0 && (*val == ' ' || *val == '\t')) {
                val++;
                vlen--;
            }
            free(www_auth);
            www_auth = dup_range(val, vlen);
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

int http_get(enum oyuha_dl_tool tool, const char *url, const char *out_path,
             const char *hdr_path, const char *accept, const char *bearer_token,
             char **out_www_auth)
{
    char *argv[16];
    int argc = 0;
    char *h_accept = (char *)0;
    char *h_auth = (char *)0;

    (void)sys_unlinkat(AT_FDCWD, hdr_path, 0);

    if (tool == OYUHA_DL_CURL) {
        argv[argc++] = (char *)"curl";
        argv[argc++] = (char *)"-sS";
        argv[argc++] = (char *)"-L";
        argv[argc++] = (char *)"-D";
        argv[argc++] = (char *)hdr_path;
        argv[argc++] = (char *)"-o";
        argv[argc++] = (char *)out_path;
        if (accept && accept[0] != '\0') {
            h_accept = cat2("Accept: ", accept);
            argv[argc++] = (char *)"-H";
            argv[argc++] = h_accept;
        }
        if (bearer_token && bearer_token[0] != '\0') {
            h_auth = cat2("Authorization: Bearer ", bearer_token);
            argv[argc++] = (char *)"-H";
            argv[argc++] = h_auth;
        }
        argv[argc++] = (char *)url;
        argv[argc] = (char *)0;
        (void)exec_cmd(argv, (const char *)0);
    } else if (tool == OYUHA_DL_WGET) {
        argv[argc++] = (char *)"wget";
        argv[argc++] = (char *)"-q";
        argv[argc++] = (char *)"-S";
        argv[argc++] = (char *)"-O";
        argv[argc++] = (char *)out_path;
        if (accept && accept[0] != '\0') {
            h_accept = cat2("--header=Accept: ", accept);
            argv[argc++] = h_accept;
        }
        if (bearer_token && bearer_token[0] != '\0') {
            h_auth = cat2("--header=Authorization: Bearer ", bearer_token);
            argv[argc++] = h_auth;
        }
        argv[argc++] = (char *)url;
        argv[argc] = (char *)0;
        (void)exec_cmd(argv, hdr_path);
    } else {
        if (out_www_auth) {
            *out_www_auth = (char *)0;
        }
        return 0;
    }

    free(h_accept);
    free(h_auth);

    return http_parse_headers(hdr_path, out_www_auth);
}

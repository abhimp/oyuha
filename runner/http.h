#ifndef OYUHA_HTTP_H
#define OYUHA_HTTP_H

enum oyuha_dl_tool {
    OYUHA_DL_NONE = 0,
    OYUHA_DL_CURL = 1,
    OYUHA_DL_WGET = 2
};

/* Locate curl (preferred) or wget in PATH. */
enum oyuha_dl_tool http_detect_tool(void);

/* Parse the final HTTP response block in hdr_path (handling redirects and wget -S indentation).
 * If out_www_auth is non-NULL, receives a malloc'd copy of the WWW-Authenticate header or NULL.
 * Returns the HTTP status code (e.g. 200, 401), or 0 if unavailable/unparseable. */
int http_parse_headers(const char *hdr_path, char **out_www_auth);

/* Perform an HTTP(S) GET to out_path, writing response headers to hdr_path.
 * Optional accept and bearer_token may be NULL or empty.
 * Returns the HTTP status code, or 0 on transport/parse failure. */
int http_get(enum oyuha_dl_tool tool, const char *url, const char *out_path,
             const char *hdr_path, const char *accept, const char *bearer_token,
             char **out_www_auth);

#endif /* OYUHA_HTTP_H */

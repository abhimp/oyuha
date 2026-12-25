#ifndef LIB_JSON_H
#define LIB_JSON_H

enum json_type {
    JSON_NULL   = 0,
    JSON_BOOL   = 1,
    JSON_NUMBER = 2,
    JSON_STRING = 3,
    JSON_ARRAY  = 4,
    JSON_OBJECT = 5
};

struct json_value {
    enum json_type type;
    union {
        int b; /* JSON_BOOL: 0 or 1 */
        struct {
            char *ptr; /* NUL-terminated raw number text */
            unsigned long len;
        } num;
        struct {
            char *ptr; /* NUL-terminated unescaped UTF-8 string */
            unsigned long len;
        } str;
        struct {
            struct json_value **items;
            unsigned long len;
            unsigned long cap;
        } arr;
        struct {
            char **keys;
            unsigned long *key_lens;
            struct json_value **vals;
            unsigned long len;
            unsigned long cap;
        } obj;
    } v;
};

/* Parse a JSON buffer of length `len` (need not be NUL-terminated).
 * Returns a heap-allocated tree on success, or NULL on syntax error / OOM. */
struct json_value *json_parse(const char *src, unsigned long len);

/* Recursively free a value returned by json_parse (NULL-safe). */
void json_free(struct json_value *val);

/* Lookup helpers (return NULL if type mismatch or missing key/index). */
const struct json_value *json_get(const struct json_value *obj, const char *key);
const char *json_get_str(const struct json_value *obj, const char *key);
const struct json_value *json_at(const struct json_value *arr, unsigned long idx);

/* Convert a JSON_NUMBER integer into native `long`. Returns 0 on success, -1 on error. */
int json_to_long(const struct json_value *val, long *out);

#endif /* LIB_JSON_H */

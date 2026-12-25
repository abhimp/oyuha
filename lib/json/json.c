#include "json.h"
#include "std.h"

#define JSON_MAX_DEPTH 128

struct json_parser {
    const char *src;
    unsigned long len;
    unsigned long pos;
    int depth;
};

static int is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int is_digit(char c) {
    return c >= '0' && c <= '9';
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int json_streq_n(const char *a, unsigned long alen, const char *b) {
    unsigned long i = 0;
    while (i < alen && b[i] != '\0') {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return i == alen && b[i] == '\0';
}

static void skip_ws(struct json_parser *p) {
    while (p->pos < p->len && is_ws(p->src[p->pos])) {
        p->pos++;
    }
}

static struct json_value *new_val(enum json_type type) {
    struct json_value *v = (struct json_value *)calloc(1, sizeof(struct json_value));
    if (v) {
        v->type = type;
    }
    return v;
}

static int buf_append(char **buf, unsigned long *len, unsigned long *cap, char ch) {
    if (*len + 1 >= *cap) {
        unsigned long ncap = (*cap == 0) ? 32 : (*cap * 2);
        char *nb;
        if (ncap <= *cap) {
            return -1;
        }
        nb = (char *)realloc(*buf, ncap);
        if (!nb) {
            return -1;
        }
        *buf = nb;
        *cap = ncap;
    }
    (*buf)[(*len)++] = ch;
    return 0;
}

static int append_utf8(char **buf, unsigned long *len, unsigned long *cap, unsigned long cp) {
    if (cp <= 0x7FUL) {
        return buf_append(buf, len, cap, (char)cp);
    }
    if (cp <= 0x7FFUL) {
        if (buf_append(buf, len, cap, (char)(0xC0UL | (cp >> 6))) != 0) return -1;
        return buf_append(buf, len, cap, (char)(0x80UL | (cp & 0x3FUL)));
    }
    if (cp <= 0xFFFFUL) {
        if (buf_append(buf, len, cap, (char)(0xE0UL | (cp >> 12))) != 0) return -1;
        if (buf_append(buf, len, cap, (char)(0x80UL | ((cp >> 6) & 0x3FUL))) != 0) return -1;
        return buf_append(buf, len, cap, (char)(0x80UL | (cp & 0x3FUL)));
    }
    if (cp <= 0x10FFFFUL) {
        if (buf_append(buf, len, cap, (char)(0xF0UL | (cp >> 18))) != 0) return -1;
        if (buf_append(buf, len, cap, (char)(0x80UL | ((cp >> 12) & 0x3FUL))) != 0) return -1;
        if (buf_append(buf, len, cap, (char)(0x80UL | ((cp >> 6) & 0x3FUL))) != 0) return -1;
        return buf_append(buf, len, cap, (char)(0x80UL | (cp & 0x3FUL)));
    }
    return -1;
}

static int parse_hex4(struct json_parser *p, unsigned long *out) {
    unsigned long val = 0;
    int i;
    if (p->pos + 4 > p->len) {
        return -1;
    }
    for (i = 0; i < 4; i++) {
        int d = hex_val(p->src[p->pos + (unsigned long)i]);
        if (d < 0) {
            return -1;
        }
        val = (val << 4) | (unsigned long)d;
    }
    p->pos += 4;
    *out = val;
    return 0;
}

static int parse_raw_string(struct json_parser *p, char **out_ptr, unsigned long *out_len) {
    char *buf = (char *)0;
    unsigned long len = 0;
    unsigned long cap = 0;

    if (p->pos >= p->len || p->src[p->pos] != '"') {
        return -1;
    }
    p->pos++; /* skip opening '"' */

    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->src[p->pos++];
        if (c == '"') {
            if (buf_append(&buf, &len, &cap, '\0') != 0) {
                free(buf);
                return -1;
            }
            *out_ptr = buf;
            *out_len = len - 1; /* exclude NUL */
            return 0;
        }
        if (c < 0x20) {
            free(buf);
            return -1;
        }
        if (c == '\\') {
            char esc;
            if (p->pos >= p->len) {
                free(buf);
                return -1;
            }
            esc = p->src[p->pos++];
            switch (esc) {
                case '"':  if (buf_append(&buf, &len, &cap, '"') != 0) goto fail; break;
                case '\\': if (buf_append(&buf, &len, &cap, '\\') != 0) goto fail; break;
                case '/':  if (buf_append(&buf, &len, &cap, '/') != 0) goto fail; break;
                case 'b':  if (buf_append(&buf, &len, &cap, '\b') != 0) goto fail; break;
                case 'f':  if (buf_append(&buf, &len, &cap, '\f') != 0) goto fail; break;
                case 'n':  if (buf_append(&buf, &len, &cap, '\n') != 0) goto fail; break;
                case 'r':  if (buf_append(&buf, &len, &cap, '\r') != 0) goto fail; break;
                case 't':  if (buf_append(&buf, &len, &cap, '\t') != 0) goto fail; break;
                case 'u': {
                    unsigned long cp;
                    if (parse_hex4(p, &cp) != 0) goto fail;
                    if (cp >= 0xD800UL && cp <= 0xDBFFUL) {
                        unsigned long lo;
                        if (p->pos + 2 > p->len ||
                            p->src[p->pos] != '\\' || p->src[p->pos + 1] != 'u') {
                            goto fail;
                        }
                        p->pos += 2;
                        if (parse_hex4(p, &lo) != 0 || lo < 0xDC00UL || lo > 0xDFFFUL) {
                            goto fail;
                        }
                        cp = 0x10000UL + (((cp - 0xD800UL) << 10) | (lo - 0xDC00UL));
                    } else if (cp >= 0xDC00UL && cp <= 0xDFFFUL) {
                        goto fail; /* unexpected low surrogate */
                    }
                    if (append_utf8(&buf, &len, &cap, cp) != 0) goto fail;
                    break;
                }
                default:
                    goto fail;
            }
        } else {
            if (buf_append(&buf, &len, &cap, (char)c) != 0) {
                goto fail;
            }
        }
    }

fail:
    free(buf);
    return -1;
}

static struct json_value *parse_value(struct json_parser *p);

static struct json_value *parse_literal(struct json_parser *p, const char *lit,
                                        enum json_type type, int bval) {
    unsigned long i = 0;
    struct json_value *v;
    while (lit[i] != '\0') {
        if (p->pos + i >= p->len || p->src[p->pos + i] != lit[i]) {
            return (struct json_value *)0;
        }
        i++;
    }
    p->pos += i;
    v = new_val(type);
    if (!v) {
        return (struct json_value *)0;
    }
    if (type == JSON_BOOL) {
        v->v.b = bval;
    }
    return v;
}

static struct json_value *parse_number(struct json_parser *p) {
    unsigned long start = p->pos;
    unsigned long nlen;
    unsigned long i;
    char *copy;
    struct json_value *v;

    if (p->pos < p->len && p->src[p->pos] == '-') {
        p->pos++;
    }
    if (p->pos >= p->len) {
        return (struct json_value *)0;
    }
    if (p->src[p->pos] == '0') {
        p->pos++;
    } else if (is_digit(p->src[p->pos])) {
        while (p->pos < p->len && is_digit(p->src[p->pos])) {
            p->pos++;
        }
    } else {
        return (struct json_value *)0;
    }

    if (p->pos < p->len && p->src[p->pos] == '.') {
        p->pos++;
        if (p->pos >= p->len || !is_digit(p->src[p->pos])) {
            return (struct json_value *)0;
        }
        while (p->pos < p->len && is_digit(p->src[p->pos])) {
            p->pos++;
        }
    }

    if (p->pos < p->len && (p->src[p->pos] == 'e' || p->src[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len && (p->src[p->pos] == '+' || p->src[p->pos] == '-')) {
            p->pos++;
        }
        if (p->pos >= p->len || !is_digit(p->src[p->pos])) {
            return (struct json_value *)0;
        }
        while (p->pos < p->len && is_digit(p->src[p->pos])) {
            p->pos++;
        }
    }

    nlen = p->pos - start;
    copy = (char *)malloc(nlen + 1);
    if (!copy) {
        return (struct json_value *)0;
    }
    for (i = 0; i < nlen; i++) {
        copy[i] = p->src[start + i];
    }
    copy[nlen] = '\0';

    v = new_val(JSON_NUMBER);
    if (!v) {
        free(copy);
        return (struct json_value *)0;
    }
    v->v.num.ptr = copy;
    v->v.num.len = nlen;
    return v;
}

static struct json_value *parse_string(struct json_parser *p) {
    char *s = (char *)0;
    unsigned long slen = 0;
    struct json_value *v;

    if (parse_raw_string(p, &s, &slen) != 0) {
        return (struct json_value *)0;
    }
    v = new_val(JSON_STRING);
    if (!v) {
        free(s);
        return (struct json_value *)0;
    }
    v->v.str.ptr = s;
    v->v.str.len = slen;
    return v;
}

static struct json_value *parse_array(struct json_parser *p) {
    struct json_value *arr;

    if (p->depth >= JSON_MAX_DEPTH) {
        return (struct json_value *)0;
    }
    p->depth++;
    p->pos++; /* skip '[' */

    arr = new_val(JSON_ARRAY);
    if (!arr) {
        p->depth--;
        return (struct json_value *)0;
    }

    skip_ws(p);
    if (p->pos < p->len && p->src[p->pos] == ']') {
        p->pos++;
        p->depth--;
        return arr;
    }

    for (;;) {
        struct json_value *item;
        skip_ws(p);
        item = parse_value(p);
        if (!item) {
            goto fail;
        }
        if (arr->v.arr.len == arr->v.arr.cap) {
            unsigned long ncap = (arr->v.arr.cap == 0) ? 8 : (arr->v.arr.cap * 2);
            struct json_value **ni;
            if (ncap <= arr->v.arr.cap ||
                ncap > (~0UL) / sizeof(struct json_value *)) {
                json_free(item);
                goto fail;
            }
            ni = (struct json_value **)realloc(arr->v.arr.items,
                                               ncap * sizeof(struct json_value *));
            if (!ni) {
                json_free(item);
                goto fail;
            }
            arr->v.arr.items = ni;
            arr->v.arr.cap = ncap;
        }
        arr->v.arr.items[arr->v.arr.len++] = item;

        skip_ws(p);
        if (p->pos >= p->len) {
            goto fail;
        }
        if (p->src[p->pos] == ']') {
            p->pos++;
            p->depth--;
            return arr;
        }
        if (p->src[p->pos] != ',') {
            goto fail;
        }
        p->pos++;
    }

fail:
    p->depth--;
    json_free(arr);
    return (struct json_value *)0;
}

static struct json_value *parse_object(struct json_parser *p) {
    struct json_value *obj;

    if (p->depth >= JSON_MAX_DEPTH) {
        return (struct json_value *)0;
    }
    p->depth++;
    p->pos++; /* skip '{' */

    obj = new_val(JSON_OBJECT);
    if (!obj) {
        p->depth--;
        return (struct json_value *)0;
    }

    skip_ws(p);
    if (p->pos < p->len && p->src[p->pos] == '}') {
        p->pos++;
        p->depth--;
        return obj;
    }

    for (;;) {
        char *key = (char *)0;
        unsigned long klen = 0;
        struct json_value *val = (struct json_value *)0;

        skip_ws(p);
        if (parse_raw_string(p, &key, &klen) != 0) {
            goto fail;
        }

        skip_ws(p);
        if (p->pos >= p->len || p->src[p->pos] != ':') {
            free(key);
            goto fail;
        }
        p->pos++;

        skip_ws(p);
        val = parse_value(p);
        if (!val) {
            free(key);
            goto fail;
        }

        if (obj->v.obj.len == obj->v.obj.cap) {
            unsigned long ncap = (obj->v.obj.cap == 0) ? 8 : (obj->v.obj.cap * 2);
            char **nkeys;
            unsigned long *nklens;
            struct json_value **nvals;
            if (ncap <= obj->v.obj.cap ||
                ncap > (~0UL) / sizeof(struct json_value *)) {
                free(key);
                json_free(val);
                goto fail;
            }
            nkeys = (char **)realloc(obj->v.obj.keys, ncap * sizeof(char *));
            if (!nkeys) {
                free(key);
                json_free(val);
                goto fail;
            }
            obj->v.obj.keys = nkeys;

            nklens = (unsigned long *)realloc(obj->v.obj.key_lens, ncap * sizeof(unsigned long));
            if (!nklens) {
                free(key);
                json_free(val);
                goto fail;
            }
            obj->v.obj.key_lens = nklens;

            nvals = (struct json_value **)realloc(obj->v.obj.vals,
                                                  ncap * sizeof(struct json_value *));
            if (!nvals) {
                free(key);
                json_free(val);
                goto fail;
            }
            obj->v.obj.vals = nvals;
            obj->v.obj.cap = ncap;
        }

        obj->v.obj.keys[obj->v.obj.len] = key;
        obj->v.obj.key_lens[obj->v.obj.len] = klen;
        obj->v.obj.vals[obj->v.obj.len] = val;
        obj->v.obj.len++;

        skip_ws(p);
        if (p->pos >= p->len) {
            goto fail;
        }
        if (p->src[p->pos] == '}') {
            p->pos++;
            p->depth--;
            return obj;
        }
        if (p->src[p->pos] != ',') {
            goto fail;
        }
        p->pos++;
    }

fail:
    p->depth--;
    json_free(obj);
    return (struct json_value *)0;
}

static struct json_value *parse_value(struct json_parser *p) {
    skip_ws(p);
    if (p->pos >= p->len) {
        return (struct json_value *)0;
    }
    switch (p->src[p->pos]) {
        case 'n': return parse_literal(p, "null", JSON_NULL, 0);
        case 't': return parse_literal(p, "true", JSON_BOOL, 1);
        case 'f': return parse_literal(p, "false", JSON_BOOL, 0);
        case '"': return parse_string(p);
        case '[': return parse_array(p);
        case '{': return parse_object(p);
        default:
            if (p->src[p->pos] == '-' || is_digit(p->src[p->pos])) {
                return parse_number(p);
            }
            return (struct json_value *)0;
    }
}

struct json_value *json_parse(const char *src, unsigned long len) {
    struct json_parser p;
    struct json_value *root;

    if (!src) {
        return (struct json_value *)0;
    }

    p.src = src;
    p.len = len;
    p.pos = 0;
    p.depth = 0;

    root = parse_value(&p);
    if (!root) {
        return (struct json_value *)0;
    }

    skip_ws(&p);
    if (p.pos != p.len) {
        json_free(root);
        return (struct json_value *)0;
    }

    return root;
}

void json_free(struct json_value *val) {
    unsigned long i;
    if (!val) {
        return;
    }
    switch (val->type) {
        case JSON_NUMBER:
            free(val->v.num.ptr);
            break;
        case JSON_STRING:
            free(val->v.str.ptr);
            break;
        case JSON_ARRAY:
            for (i = 0; i < val->v.arr.len; i++) {
                json_free(val->v.arr.items[i]);
            }
            free(val->v.arr.items);
            break;
        case JSON_OBJECT:
            for (i = 0; i < val->v.obj.len; i++) {
                free(val->v.obj.keys[i]);
                json_free(val->v.obj.vals[i]);
            }
            free(val->v.obj.keys);
            free(val->v.obj.key_lens);
            free(val->v.obj.vals);
            break;
        case JSON_NULL:
        case JSON_BOOL:
            break;
    }
    free(val);
}

const struct json_value *json_get(const struct json_value *obj, const char *key) {
    unsigned long i;
    if (!obj || obj->type != JSON_OBJECT || !key) {
        return (const struct json_value *)0;
    }
    for (i = 0; i < obj->v.obj.len; i++) {
        if (json_streq_n(obj->v.obj.keys[i], obj->v.obj.key_lens[i], key)) {
            return obj->v.obj.vals[i];
        }
    }
    return (const struct json_value *)0;
}

const char *json_get_str(const struct json_value *obj, const char *key) {
    const struct json_value *v = json_get(obj, key);
    if (!v || v->type != JSON_STRING) {
        return (const char *)0;
    }
    return v->v.str.ptr;
}

const struct json_value *json_at(const struct json_value *arr, unsigned long idx) {
    if (!arr || arr->type != JSON_ARRAY || idx >= arr->v.arr.len) {
        return (const struct json_value *)0;
    }
    return arr->v.arr.items[idx];
}

int json_to_long(const struct json_value *val, long *out) {
    const char *s;
    unsigned long i = 0;
    unsigned long acc = 0;
    unsigned long limit;
    int neg = 0;

    if (!val || val->type != JSON_NUMBER || !out || val->v.num.len == 0) {
        return -1;
    }
    s = val->v.num.ptr;
    if (s[i] == '-') {
        neg = 1;
        i++;
    }
    if (i >= val->v.num.len) {
        return -1;
    }

    limit = neg ? ((unsigned long)(~0UL >> 1) + 1UL) : (~0UL >> 1);
    while (i < val->v.num.len) {
        unsigned long d;
        if (!is_digit(s[i])) {
            return -1; /* reject fractional/exponent numbers */
        }
        d = (unsigned long)(s[i] - '0');
        if (acc > (limit - d) / 10UL) {
            return -1; /* overflow */
        }
        acc = acc * 10UL + d;
        i++;
    }

    *out = neg ? (long)(0UL - acc) : (long)acc;
    return 0;
}

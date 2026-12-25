#include "gzip.h"
#include "std.h"

#define MAXBITS   15
#define MAXLCODES 286
#define MAXDCODES 30
#define MAXCODES  (MAXLCODES + MAXDCODES)
#define FIXLCODES 288

/* --- CRC-32 (IEEE 802.3, reflected polynomial 0xedb88320) --- */

unsigned int crc32_update(unsigned int crc, const void *data, unsigned long len) {
    const unsigned char *p = (const unsigned char *)data;
    unsigned long i;
    int b;
    crc = ~crc;
    for (i = 0; i < len; i++) {
        crc ^= (unsigned int)p[i];
        for (b = 0; b < 8; b++) {
            unsigned int mask = (unsigned int)(-(int)(crc & 1U));
            crc = (crc >> 1) ^ (0xedb88320U & mask);
        }
    }
    return ~crc;
}

unsigned int crc32_sum(const void *data, unsigned long len) {
    return crc32_update(0U, data, len);
}

int gzip_is_gzip(const void *data, unsigned long len) {
    const unsigned char *p = (const unsigned char *)data;
    return data && len >= 2 && p[0] == 0x1f && p[1] == 0x8b;
}

/* --- Growing output buffer --- */

struct outbuf {
    unsigned char *data;
    unsigned long  len;
    unsigned long  cap;
};

static int outbuf_reserve(struct outbuf *ob, unsigned long extra) {
    unsigned long need;
    unsigned long ncap;
    unsigned char *nb;

    if (extra > (~0UL) - ob->len) {
        return GZIP_ERR_NOMEM;
    }
    need = ob->len + extra;
    if (need <= ob->cap) {
        return GZIP_OK;
    }

    ncap = (ob->cap == 0) ? 4096UL : ob->cap;
    while (ncap < need) {
        if (ncap > (~0UL) / 2UL) {
            ncap = need;
            break;
        }
        ncap *= 2UL;
    }

    nb = (unsigned char *)realloc(ob->data, ncap);
    if (!nb) {
        return GZIP_ERR_NOMEM;
    }
    ob->data = nb;
    ob->cap = ncap;
    return GZIP_OK;
}

static int outbuf_push(struct outbuf *ob, unsigned char byte) {
    if (ob->len == ob->cap) {
        int rc = outbuf_reserve(ob, 1);
        if (rc != GZIP_OK) {
            return rc;
        }
    }
    ob->data[ob->len++] = byte;
    return GZIP_OK;
}

/* --- Bitstream reader (LSB-first per RFC 1951) --- */

struct bit_reader {
    const unsigned char *in;
    unsigned long in_len;
    unsigned long in_pos;
    unsigned int  bitbuf;
    int           bitcnt;
};

static int read_bits(struct bit_reader *br, int need, unsigned int *out) {
    unsigned int val = br->bitbuf;
    while (br->bitcnt < need) {
        if (br->in_pos >= br->in_len) {
            return GZIP_ERR_DATA;
        }
        val |= (unsigned int)br->in[br->in_pos++] << br->bitcnt;
        br->bitcnt += 8;
    }
    br->bitbuf = val >> need;
    br->bitcnt -= need;
    *out = val & ((1U << need) - 1U);
    return GZIP_OK;
}

static void align_byte(struct bit_reader *br) {
    br->bitbuf = 0;
    br->bitcnt = 0;
}

/* --- Canonical Huffman table (puff.c algorithm) --- */

struct huff {
    short count[MAXBITS + 1];
    short *symbol;
};

/* Returns 0 (complete), >0 (incomplete), or <0 (oversubscribed). */
static int huff_build(struct huff *h, const short *lengths, int n) {
    int offs[MAXBITS + 1];
    int len;
    int sym;
    int left;

    for (len = 0; len <= MAXBITS; len++) {
        h->count[len] = 0;
    }
    for (sym = 0; sym < n; sym++) {
        if (lengths[sym] < 0 || lengths[sym] > MAXBITS) {
            return -1;
        }
        h->count[lengths[sym]]++;
    }
    if (h->count[0] == n) {
        return 0; /* all symbols have length 0 (unused tree) */
    }

    left = 1;
    for (len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) {
            return left; /* over-subscribed */
        }
    }

    offs[1] = 0;
    for (len = 1; len < MAXBITS; len++) {
        offs[len + 1] = offs[len] + h->count[len];
    }

    for (sym = 0; sym < n; sym++) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = (short)sym;
        }
    }
    return left;
}

static int huff_decode(struct bit_reader *br, const struct huff *h, int *out_sym) {
    int len;
    int code = 0;
    int first = 0;
    int index = 0;
    unsigned int bitbuf = br->bitbuf;
    int left = br->bitcnt;
    const short *next = h->count + 1;

    for (len = 1; len <= MAXBITS; len++) {
        int count;
        if (left == 0) {
            if (br->in_pos >= br->in_len) {
                return GZIP_ERR_DATA;
            }
            bitbuf = br->in[br->in_pos++];
            left = 8;
        }
        code |= (int)(bitbuf & 1U);
        bitbuf >>= 1;
        left--;

        count = *next++;
        if (code - count < first) {
            br->bitbuf = bitbuf;
            br->bitcnt = left;
            *out_sym = h->symbol[index + (code - first)];
            return GZIP_OK;
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }

    return GZIP_ERR_DATA;
}

/* --- DEFLATE block decoders --- */

static const short len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const short len_ext[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const short dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577
};
static const short dist_ext[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};
static const short code_order[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
};

static int decode_codes(struct bit_reader *br, struct outbuf *ob,
                        unsigned long base_out,
                        const struct huff *lencode, const struct huff *distcode) {
    for (;;) {
        int sym;
        int rc = huff_decode(br, lencode, &sym);
        if (rc != GZIP_OK) {
            return rc;
        }
        if (sym < 0) {
            return GZIP_ERR_DATA;
        }
        if (sym < 256) {
            rc = outbuf_push(ob, (unsigned char)sym);
            if (rc != GZIP_OK) {
                return rc;
            }
        } else if (sym == 256) {
            return GZIP_OK; /* end of block */
        } else {
            unsigned int extra = 0;
            unsigned long length;
            unsigned long dist;
            unsigned long i;
            int dsym;

            sym -= 257;
            if (sym >= 29) {
                return GZIP_ERR_DATA;
            }
            if (len_ext[sym] > 0) {
                rc = read_bits(br, len_ext[sym], &extra);
                if (rc != GZIP_OK) {
                    return rc;
                }
            }
            length = (unsigned long)len_base[sym] + (unsigned long)extra;

            rc = huff_decode(br, distcode, &dsym);
            if (rc != GZIP_OK) {
                return rc;
            }
            if (dsym < 0 || dsym >= 30) {
                return GZIP_ERR_DATA;
            }
            extra = 0;
            if (dist_ext[dsym] > 0) {
                rc = read_bits(br, dist_ext[dsym], &extra);
                if (rc != GZIP_OK) {
                    return rc;
                }
            }
            dist = (unsigned long)dist_base[dsym] + (unsigned long)extra;
            if (dist == 0 || dist > ob->len - base_out) {
                return GZIP_ERR_DATA;
            }

            rc = outbuf_reserve(ob, length);
            if (rc != GZIP_OK) {
                return rc;
            }
            /* Byte-by-byte copy correctly handles overlapping LZ77 matches */
            for (i = 0; i < length; i++) {
                ob->data[ob->len] = ob->data[ob->len - dist];
                ob->len++;
            }
        }
    }
}

static int decode_stored(struct bit_reader *br, struct outbuf *ob) {
    unsigned int len, nlen;
    unsigned long i;
    int rc;

    align_byte(br);
    if (br->in_pos + 4 > br->in_len) {
        return GZIP_ERR_DATA;
    }
    len  = (unsigned int)br->in[br->in_pos] | ((unsigned int)br->in[br->in_pos + 1] << 8);
    nlen = (unsigned int)br->in[br->in_pos + 2] | ((unsigned int)br->in[br->in_pos + 3] << 8);
    br->in_pos += 4;

    if ((len ^ 0xFFFFU) != nlen) {
        return GZIP_ERR_DATA;
    }
    if (br->in_pos + len > br->in_len) {
        return GZIP_ERR_DATA;
    }

    rc = outbuf_reserve(ob, len);
    if (rc != GZIP_OK) {
        return rc;
    }
    for (i = 0; i < len; i++) {
        ob->data[ob->len++] = br->in[br->in_pos++];
    }
    return GZIP_OK;
}

static int decode_fixed(struct bit_reader *br, struct outbuf *ob, unsigned long base_out) {
    short lsym[FIXLCODES];
    short dsym[MAXDCODES];
    short lengths[FIXLCODES];
    struct huff lencode, distcode;
    int sym;

    lencode.symbol = lsym;
    distcode.symbol = dsym;

    for (sym = 0; sym < 144; sym++) lengths[sym] = 8;
    for (; sym < 256; sym++)        lengths[sym] = 9;
    for (; sym < 280; sym++)        lengths[sym] = 7;
    for (; sym < FIXLCODES; sym++)  lengths[sym] = 8;
    huff_build(&lencode, lengths, FIXLCODES);

    for (sym = 0; sym < MAXDCODES; sym++) lengths[sym] = 5;
    huff_build(&distcode, lengths, MAXDCODES);

    return decode_codes(br, ob, base_out, &lencode, &distcode);
}

static int decode_dynamic(struct bit_reader *br, struct outbuf *ob, unsigned long base_out) {
    unsigned int nlen, ndist, ncode;
    short lengths[MAXCODES];
    short lsym[MAXLCODES];
    short dsym[MAXDCODES];
    struct huff lencode, distcode;
    unsigned int idx;
    int err;

    lencode.symbol = lsym;
    distcode.symbol = dsym;

    if (read_bits(br, 5, &nlen) != GZIP_OK ||
        read_bits(br, 5, &ndist) != GZIP_OK ||
        read_bits(br, 4, &ncode) != GZIP_OK) {
        return GZIP_ERR_DATA;
    }
    nlen += 257;
    ndist += 1;
    ncode += 4;

    if (nlen > MAXLCODES || ndist > MAXDCODES) {
        return GZIP_ERR_DATA;
    }

    for (idx = 0; idx < ncode; idx++) {
        unsigned int v;
        if (read_bits(br, 3, &v) != GZIP_OK) {
            return GZIP_ERR_DATA;
        }
        lengths[code_order[idx]] = (short)v;
    }
    for (; idx < 19; idx++) {
        lengths[code_order[idx]] = 0;
    }

    err = huff_build(&lencode, lengths, 19);
    if (err != 0) {
        return GZIP_ERR_DATA;
    }

    idx = 0;
    while (idx < nlen + ndist) {
        int sym;
        int rc = huff_decode(br, &lencode, &sym);
        if (rc != GZIP_OK) {
            return rc;
        }
        if (sym < 16) {
            lengths[idx++] = (short)sym;
        } else {
            short rep_val = 0;
            unsigned int rep_len = 0;
            unsigned int extra = 0;

            if (sym == 16) {
                if (idx == 0) {
                    return GZIP_ERR_DATA;
                }
                rep_val = lengths[idx - 1];
                if (read_bits(br, 2, &extra) != GZIP_OK) {
                    return GZIP_ERR_DATA;
                }
                rep_len = 3 + extra;
            } else if (sym == 17) {
                if (read_bits(br, 3, &extra) != GZIP_OK) {
                    return GZIP_ERR_DATA;
                }
                rep_len = 3 + extra;
            } else if (sym == 18) {
                if (read_bits(br, 7, &extra) != GZIP_OK) {
                    return GZIP_ERR_DATA;
                }
                rep_len = 11 + extra;
            } else {
                return GZIP_ERR_DATA;
            }

            if (idx + rep_len > nlen + ndist) {
                return GZIP_ERR_DATA;
            }
            while (rep_len-- > 0) {
                lengths[idx++] = rep_val;
            }
        }
    }

    if (lengths[256] == 0) {
        return GZIP_ERR_DATA; /* end-of-block symbol must be present */
    }

    err = huff_build(&lencode, lengths, (int)nlen);
    if (err != 0 && (err < 0 || (int)nlen != lencode.count[0] + lencode.count[1])) {
        return GZIP_ERR_DATA;
    }

    err = huff_build(&distcode, lengths + nlen, (int)ndist);
    if (err != 0 && (err < 0 || (int)ndist != distcode.count[0] + distcode.count[1])) {
        return GZIP_ERR_DATA;
    }

    return decode_codes(br, ob, base_out, &lencode, &distcode);
}

static int inflate_stream(struct bit_reader *br, struct outbuf *ob, unsigned long base_out) {
    unsigned int bfinal = 0;
    do {
        unsigned int btype;
        int rc;
        if (read_bits(br, 1, &bfinal) != GZIP_OK ||
            read_bits(br, 2, &btype) != GZIP_OK) {
            return GZIP_ERR_DATA;
        }
        if (btype == 0) {
            rc = decode_stored(br, ob);
        } else if (btype == 1) {
            rc = decode_fixed(br, ob, base_out);
        } else if (btype == 2) {
            rc = decode_dynamic(br, ob, base_out);
        } else {
            return GZIP_ERR_DATA;
        }
        if (rc != GZIP_OK) {
            return rc;
        }
    } while (!bfinal);
    return GZIP_OK;
}

int deflate_inflate(const void *src, unsigned long src_len,
                    unsigned char **out_buf, unsigned long *out_len) {
    struct bit_reader br;
    struct outbuf ob;
    int rc;

    if (!src || !out_buf || !out_len) {
        return GZIP_ERR_FORMAT;
    }

    br.in = (const unsigned char *)src;
    br.in_len = src_len;
    br.in_pos = 0;
    br.bitbuf = 0;
    br.bitcnt = 0;

    ob.data = (unsigned char *)0;
    ob.len = 0;
    ob.cap = 0;

    rc = inflate_stream(&br, &ob, 0);
    if (rc != GZIP_OK) {
        free(ob.data);
        *out_buf = (unsigned char *)0;
        *out_len = 0;
        return rc;
    }

    *out_buf = ob.data;
    *out_len = ob.len;
    return GZIP_OK;
}

static unsigned int load_le32(const unsigned char *p) {
    return (unsigned int)p[0] |
           ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) |
           ((unsigned int)p[3] << 24);
}

int gzip_decompress(const void *src, unsigned long src_len,
                    unsigned char **out_buf, unsigned long *out_len) {
    const unsigned char *in = (const unsigned char *)src;
    unsigned long pos = 0;
    struct outbuf ob;
    int rc = GZIP_OK;

    if (!src || !out_buf || !out_len || src_len < 18) {
        return GZIP_ERR_FORMAT;
    }

    ob.data = (unsigned char *)0;
    ob.len = 0;
    ob.cap = 0;

    /* Loop to support concatenated multi-member gzip streams (RFC 1952) */
    while (pos < src_len) {
        unsigned char flg;
        unsigned long member_start;
        struct bit_reader br;
        unsigned int want_crc, want_size, got_crc, got_size;

        if (pos + 10 > src_len) {
            rc = GZIP_ERR_FORMAT;
            goto fail;
        }
        if (in[pos] != 0x1f || in[pos + 1] != 0x8b || in[pos + 2] != 8) {
            rc = GZIP_ERR_FORMAT;
            goto fail;
        }
        flg = in[pos + 3];
        if (flg & 0xE0) { /* reserved flags must be zero */
            rc = GZIP_ERR_FORMAT;
            goto fail;
        }
        pos += 10; /* skip fixed header (ID1, ID2, CM, FLG, MTIME, XFL, OS) */

        if (flg & 0x04) { /* FEXTRA */
            unsigned long xlen;
            if (pos + 2 > src_len) {
                rc = GZIP_ERR_FORMAT;
                goto fail;
            }
            xlen = (unsigned long)in[pos] | ((unsigned long)in[pos + 1] << 8);
            pos += 2;
            if (pos + xlen > src_len) {
                rc = GZIP_ERR_FORMAT;
                goto fail;
            }
            pos += xlen;
        }
        if (flg & 0x08) { /* FNAME */
            while (pos < src_len && in[pos] != 0) pos++;
            if (pos >= src_len) {
                rc = GZIP_ERR_FORMAT;
                goto fail;
            }
            pos++;
        }
        if (flg & 0x10) { /* FCOMMENT */
            while (pos < src_len && in[pos] != 0) pos++;
            if (pos >= src_len) {
                rc = GZIP_ERR_FORMAT;
                goto fail;
            }
            pos++;
        }
        if (flg & 0x02) { /* FHCRC */
            if (pos + 2 > src_len) {
                rc = GZIP_ERR_FORMAT;
                goto fail;
            }
            pos += 2;
        }

        member_start = ob.len;
        br.in = in;
        br.in_len = src_len;
        br.in_pos = pos;
        br.bitbuf = 0;
        br.bitcnt = 0;

        rc = inflate_stream(&br, &ob, member_start);
        if (rc != GZIP_OK) {
            goto fail;
        }

        align_byte(&br);
        pos = br.in_pos;
        if (pos + 8 > src_len) {
            rc = GZIP_ERR_DATA;
            goto fail;
        }

        want_crc = load_le32(in + pos);
        want_size = load_le32(in + pos + 4);
        pos += 8;

        got_size = (unsigned int)((ob.len - member_start) & 0xFFFFFFFFUL);
        got_crc = crc32_sum(ob.data + member_start, ob.len - member_start);
        if (got_crc != want_crc || got_size != want_size) {
            rc = GZIP_ERR_CRC;
            goto fail;
        }
    }

    *out_buf = ob.data;
    *out_len = ob.len;
    return GZIP_OK;

fail:
    free(ob.data);
    *out_buf = (unsigned char *)0;
    *out_len = 0;
    return rc;
}

#ifndef LIB_SHA256_H
#define LIB_SHA256_H

#define SHA256_DIGEST_SIZE 32
#define SHA256_BLOCK_SIZE  64
#define SHA256_HEX_SIZE    65 /* 64 lowercase hex chars + NUL */

struct sha256_ctx {
    unsigned int  state[8];
    unsigned int  len_lo; /* total message bytes (low 32 bits) */
    unsigned int  len_hi; /* total message bytes (high 32 bits) */
    unsigned char buf[SHA256_BLOCK_SIZE];
    unsigned long buf_len;
};

void sha256_init(struct sha256_ctx *ctx);
void sha256_update(struct sha256_ctx *ctx, const void *data, unsigned long len);
void sha256_final(struct sha256_ctx *ctx, unsigned char out[SHA256_DIGEST_SIZE]);

/* Convenience one-shot helpers */
void sha256_sum(const void *data, unsigned long len, unsigned char out[SHA256_DIGEST_SIZE]);
void sha256_hex(const unsigned char digest[SHA256_DIGEST_SIZE], char out[SHA256_HEX_SIZE]);

#endif /* LIB_SHA256_H */

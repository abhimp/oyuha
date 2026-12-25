#ifndef LIB_TAR_GZIP_H
#define LIB_TAR_GZIP_H

#define GZIP_OK         0
#define GZIP_ERR_FORMAT (-1)
#define GZIP_ERR_DATA   (-2)
#define GZIP_ERR_CRC    (-3)
#define GZIP_ERR_NOMEM  (-4)

/* Standard IEEE 802.3 CRC-32 (used by gzip trailers) */
unsigned int crc32_update(unsigned int crc, const void *data, unsigned long len);
unsigned int crc32_sum(const void *data, unsigned long len);

/* Check whether buffer starts with gzip magic bytes (0x1f, 0x8b). */
int gzip_is_gzip(const void *data, unsigned long len);

/* Decompress a raw DEFLATE stream (RFC 1951).
 * Allocates *out_buf via malloc/realloc; caller frees with free(*out_buf).
 * Returns GZIP_OK on success or a negative GZIP_ERR_* code. */
int deflate_inflate(const void *src, unsigned long src_len,
                    unsigned char **out_buf, unsigned long *out_len);

/* Decompress a single- or multi-member gzip stream (RFC 1952) with CRC32 and
 * ISIZE verification. Allocates *out_buf via malloc/realloc; caller frees
 * with free(*out_buf). Returns GZIP_OK on success or a negative GZIP_ERR_*. */
int gzip_decompress(const void *src, unsigned long src_len,
                    unsigned char **out_buf, unsigned long *out_len);

#endif /* LIB_TAR_GZIP_H */

#ifndef LIB_TAR_TAR_H
#define LIB_TAR_TAR_H

#define TAR_OK         0
#define TAR_ERR_FORMAT (-1)
#define TAR_ERR_PATH   (-2)
#define TAR_ERR_IO     (-3)
#define TAR_ERR_NOMEM  (-4)
#define TAR_ERR_GZIP   (-5)

enum tar_entry_type {
    TAR_REG     = 0,
    TAR_LINK    = 1,
    TAR_SYMLINK = 2,
    TAR_CHAR    = 3,
    TAR_BLOCK   = 4,
    TAR_DIR     = 5,
    TAR_FIFO    = 6
};

struct tar_entry {
    const char          *name;     /* resolved path (ustar prefix / GNU L / PAX path) */
    const char          *linkname; /* resolved link target (GNU K / PAX linkpath) */
    enum tar_entry_type  type;
    unsigned long        mode;
    unsigned long        size;
    const unsigned char *data;     /* payload slice inside input buffer */
};

/* Callback invoked for each entry. Return 0 to continue, non-zero to abort. */
typedef int (*tar_entry_cb)(const struct tar_entry *entry, void *user);

/* Iterate through an uncompressed POSIX ustar / GNU / PAX tar archive in memory. */
int tar_iterate(const void *data, unsigned long len, tar_entry_cb cb, void *user);

/* Extract an uncompressed tar archive into `dest_dir` (rootless-safe: skips
 * char/block devices and FIFOs, handles .wh.<name> whiteouts, rejects traversal). */
int tar_extract(const void *data, unsigned long len, const char *dest_dir);

/* Decompress a gzip-compressed tar archive (.tar.gz) and extract into `dest_dir`. */
int tar_extract_gzip(const void *gz_data, unsigned long gz_len, const char *dest_dir);

/* Auto-detect gzip magic (1f 8b) vs raw tar and extract into `dest_dir`. */
int tar_extract_auto(const void *data, unsigned long len, const char *dest_dir);

#endif /* LIB_TAR_TAR_H */

#ifndef OYUHA_PULL_H
#define OYUHA_PULL_H

struct oyuha_image_ref {
    char *registry;
    char *repo;
    char *ref;
    char *safe_key;
    char *hostname;
};

/* Parse an image reference (e.g. ubuntu:noble, ghcr.io/org/app:v1, img@sha256:...).
 * Caller frees with image_ref_free(). Returns 0 on success, -1 on error. */
int image_ref_parse(const char *raw, struct oyuha_image_ref *out);
void image_ref_free(struct oyuha_image_ref *ref);

/* Download and unpack a remote OCI/Docker image into `<cache_dir>/images/<safe_key>/`.
 * Uses `curl` or `wget` (whichever is found in PATH) via exec_cmd(), parses JSON
 * with libjson.a, verifies SHA-256 with libsha.a, and extracts layers with libtar.a.
 * Returns 0 on success, -1 on error. */
int pull_image(const struct oyuha_image_ref *ref, const char *cache_dir, const char *img_dir);

#endif /* OYUHA_PULL_H */

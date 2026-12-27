#ifndef OYUHA_PULL_H
#define OYUHA_PULL_H

struct oyuha_image_ref {
    char *scheme;
    char *registry;
    char *repo;
    char *ref;
    char *safe_key;
    char *hostname;
};

/* Parse an OCI image reference (e.g. ubuntu:noble, ghcr.io/org/app:v1,
 * localhost:5000/app:dev, http://reg:5000/app:1, img@sha256:...).
 * Caller frees with image_ref_free(). Returns 0 on success, -1 on error. */
int image_ref_parse(const char *raw, struct oyuha_image_ref *out);
void image_ref_free(struct oyuha_image_ref *ref);

/* Download an OCI Distribution v2 image into <cache_dir>/blobs/ and unpack it
 * into <img_dir>/ via unpack_image_layers(). Uses curl or wget via http.h,
 * parses JSON with libjson.a, and verifies SHA-256 digests with libsha.a.
 * Returns 0 on success, -1 on error. */
int pull_image(const struct oyuha_image_ref *ref, const char *cache_dir, const char *img_dir);

#endif /* OYUHA_PULL_H */

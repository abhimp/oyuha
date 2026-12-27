#ifndef OYUHA_UNPACK_H
#define OYUHA_UNPACK_H

/* Extract a single tar or tar.gz archive file into rootfs_dir.
 * Reusable for both OCI layers and direct rootfs tarballs.
 * Returns 0 on success, -1 on error. */
int unpack_tarball(const char *tar_path, const char *rootfs_dir);

/* Unpack an OCI image from local files into img_dir:
 * copies config_path to <img_dir>/config.json, extracts layer_paths[] in order
 * into <img_dir>/rootfs/, copies host DNS files, and writes <img_dir>/.ready.
 * config_path may be NULL when unpacking a plain rootfs without OCI config.
 * Returns 0 on success, -1 on error. */
int unpack_image_layers(const char *config_path,
                        const char *const *layer_paths,
                        unsigned long layer_count,
                        const char *img_dir);

#endif /* OYUHA_UNPACK_H */

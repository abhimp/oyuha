#ifndef OYUHA_PASTA_H
#define OYUHA_PASTA_H

#define PASTA_VERSION "2026_12_23.4f22a85"

/* Return the release asset filename and pinned SHA-256 for the host CPU arch. */
const char *pasta_asset_name(void);
const char *pasta_asset_sha256(void);

/* Locate `pasta` in order:
 *   1. $PATH (find_in_path("pasta"))
 *   2. <cache_dir>/bin/pasta (if executable)
 *   3. Download pinned static musl binary from abhimp/pasta-static GitHub Release,
 *      verify SHA-256, chmod 0755, and save to <cache_dir>/bin/pasta.
 * Returns a malloc'd path on success, or NULL on error. */
char *pasta_resolve(const char *cache_dir);

/* Attach `pasta` to target_pid's network namespace from the host namespace.
 * Runs `pasta --config-net --quiet <target_pid>` and waits for setup to complete.
 * Returns 0 on success, -1 on error. */
int pasta_attach(const char *pasta_bin, long target_pid);

#endif /* OYUHA_PASTA_H */

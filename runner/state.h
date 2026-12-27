#ifndef OYUHA_STATE_H
#define OYUHA_STATE_H

/* Persist the canonical image reference inside <img_dir>/ref so `oyuha images`
 * can display the original registry/repo:tag rather than the sanitized cache key.
 * Returns 0 on success, -1 on error. */
int state_write_image_ref(const char *img_dir, const char *image_name);

/* List cached images under <cache_dir>/images/ to stdout.
 * Returns 0 on success (including when the directory does not yet exist). */
int state_list_images(const char *cache_dir);

/* Record a running container under <cache_dir>/containers/<pid>.
 * Returns a malloc'd state file path to pass to state_remove_container(),
 * or NULL on best-effort failure. */
char *state_register_container(const char *cache_dir, long pid,
                               const char *image, const char *net_mode,
                               const char *hostname,
                               unsigned long cmd_argc, char *const *cmd_argv);

/* Remove and free a container state file created by state_register_container(). */
void state_remove_container(char *state_path);

/* List running containers under <cache_dir>/containers/ to stdout.
 * Stale entries whose host PID no longer exists are removed automatically.
 * Returns 0 on success (including when the directory does not yet exist). */
int state_list_containers(const char *cache_dir);

#endif /* OYUHA_STATE_H */

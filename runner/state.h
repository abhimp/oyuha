#ifndef OYUHA_STATE_H
#define OYUHA_STATE_H

struct state_container {
    char *id;
    char *dir;         /* <cache_dir>/containers/<id> */
    char *upper_dir;   /* <dir>/upper (persistent writable overlay layer) */
    char *work_dir;    /* <dir>/work (overlayfs workdir) */
    char *merged_dir;  /* <dir>/merged (mountpoint inside container net/mnt ns) */
    char *state_file;  /* <dir>/state */
    char *image;
    char *rootfs;      /* lowerdir (immutable image/dir rootfs) */
    char *config;      /* optional OCI config.json path */
    char *net;         /* "host" or "none" */
    char *hostname;
    char **argv;       /* exact command argv */
    unsigned long argc;
    char **vols;       /* raw "host:container[:ro|rw]" specs */
    unsigned long vol_count;
    long pid;
    int running;
    int has_exit_code;
    int exit_code;
};

/* Persist the canonical image reference inside <img_dir>/ref so `oyuha images`
 * can display the original registry/repo:tag rather than the sanitized cache key. */
int state_write_image_ref(const char *img_dir, const char *image_name);

/* List cached images under <cache_dir>/images/ to stdout. */
int state_list_images(const char *cache_dir);

/* Populate a new container struct with a unique ID and create <id>/{upper,work,merged}.
 * Writes the initial state file. Returns 0 on success, -1 on error. */
int state_init_container(const char *cache_dir,
                         const char *image, const char *rootfs,
                         const char *config, const char *net_mode,
                         const char *hostname,
                         unsigned long argc, char *const *argv,
                         char *const *vols, unsigned long vol_count,
                         struct state_container *out);

/* Write/update <id>/state on disk. Returns 0 on success, -1 on error. */
int state_save_container(const struct state_container *c);

/* Load an existing container by ID (checks host PID liveness via kill(pid, 0)).
 * Returns 0 on success, -1 if not found or invalid. */
int state_load_container(const char *cache_dir, const char *id,
                         struct state_container *out);

/* Free all heap fields of a state_container. */
void state_free_container(struct state_container *c);

/* Stop a running container (SIGTERM, wait up to 3s, then SIGKILL) and mark stopped.
 * Does NOT delete the container directory or upper/. Returns 0 on success, -1 on error. */
int state_stop_container(const char *cache_dir, const char *id);

/* Remove a container directory (including state, upper/, work/, merged/).
 * If the container is running, fails with -2 unless force != 0 (stops it first).
 * Returns 0 on success, -1 if not found/IO error, -2 if running and !force. */
int state_rm_container(const char *cache_dir, const char *id, int force);

/* List containers under <cache_dir>/containers/.
 * show_all: include stopped/exited containers.
 * quiet: print container IDs only.
 * Reconciles stale running entries (whose PID exited) to stopped without deleting data. */
int state_list_containers(const char *cache_dir, int show_all, int quiet);

#endif /* OYUHA_STATE_H */

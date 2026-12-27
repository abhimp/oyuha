#include "unpack.h"
#include "std.h"
#include "tar/tar.h"
#include "syscall/syscall.h"

#define ERR_EEXIST (-17)

static char *dup_s(const char *s)
{
    unsigned long len = cstr_len(s);
    char *p = (char *)malloc(len + 1);
    unsigned long i;
    if (!p) {
        return (char *)0;
    }
    for (i = 0; i < len; i++) {
        p[i] = s[i];
    }
    p[len] = '\0';
    return p;
}

static char *cat2(const char *a, const char *b)
{
    unsigned long la = cstr_len(a);
    unsigned long lb = cstr_len(b);
    char *out = (char *)malloc(la + lb + 1);
    unsigned long i, p = 0;
    if (!out) {
        return (char *)0;
    }
    for (i = 0; i < la; i++) out[p++] = a[i];
    for (i = 0; i < lb; i++) out[p++] = b[i];
    out[p] = '\0';
    return out;
}

static int mkdir_p(const char *dir)
{
    char *tmp = dup_s(dir);
    unsigned long i;
    long r;

    if (!tmp) {
        return -1;
    }
    for (i = 1; tmp[i] != '\0'; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            r = sys_mkdirat(AT_FDCWD, tmp, 0755);
            tmp[i] = '/';
            if (r < 0 && r != ERR_EEXIST) {
                free(tmp);
                return -1;
            }
        }
    }
    r = sys_mkdirat(AT_FDCWD, tmp, 0755);
    free(tmp);
    return (r < 0 && r != ERR_EEXIST) ? -1 : 0;
}

static unsigned char *read_file_all(const char *path, unsigned long *out_len)
{
    long fd = open(path, O_RDONLY, 0);
    long sz;
    unsigned char *buf;
    unsigned long got = 0;

    if (fd < 0) {
        return (unsigned char *)0;
    }
    sz = seek(fd, 0, SEEK_END);
    if (sz < 0) {
        (void)close(fd);
        return (unsigned char *)0;
    }
    (void)seek(fd, 0, SEEK_SET);
    buf = (unsigned char *)malloc((unsigned long)sz + 1);
    if (!buf) {
        (void)close(fd);
        return (unsigned char *)0;
    }
    while (got < (unsigned long)sz) {
        long n = read(fd, buf + got, (unsigned long)sz - got);
        if (n <= 0) {
            free(buf);
            (void)close(fd);
            return (unsigned char *)0;
        }
        got += (unsigned long)n;
    }
    buf[got] = '\0';
    (void)close(fd);
    *out_len = got;
    return buf;
}

static int copy_file(const char *src, const char *dst, long mode)
{
    unsigned char buf[8192];
    long sfd = open(src, O_RDONLY, 0);
    long dfd;
    long n;

    if (sfd < 0) {
        return -1;
    }
    (void)sys_unlinkat(AT_FDCWD, dst, 0);
    dfd = create(dst, mode);
    if (dfd < 0) {
        (void)close(sfd);
        return -1;
    }
    while ((n = read(sfd, buf, sizeof(buf))) > 0) {
        unsigned long w = 0;
        while (w < (unsigned long)n) {
            long r = write(dfd, buf + w, (unsigned long)n - w);
            if (r <= 0) {
                (void)close(sfd);
                (void)close(dfd);
                return -1;
            }
            w += (unsigned long)r;
        }
    }
    (void)close(sfd);
    (void)close(dfd);
    return (n < 0) ? -1 : 0;
}

static void copy_host_dns(const char *rootfs_dir)
{
    char *etc_dir = cat2(rootfs_dir, "/etc");
    char *dst_resolv = cat2(rootfs_dir, "/etc/resolv.conf");
    char *dst_hosts = cat2(rootfs_dir, "/etc/hosts");

    if (etc_dir && dst_resolv && dst_hosts) {
        (void)mkdir_p(etc_dir);
        (void)copy_file("/etc/resolv.conf", dst_resolv, 0644);
        (void)copy_file("/etc/hosts", dst_hosts, 0644);
    }
    free(etc_dir);
    free(dst_resolv);
    free(dst_hosts);
}

static int write_ready_marker(const char *img_dir)
{
    char *ready = cat2(img_dir, "/.ready");
    long rfd;

    if (!ready) {
        return -1;
    }
    rfd = create(ready, 0644);
    free(ready);
    if (rfd < 0) {
        return -1;
    }
    (void)close(rfd);
    return 0;
}

int unpack_tarball(const char *tar_path, const char *rootfs_dir)
{
    unsigned long len = 0;
    unsigned char *data;
    int trc;

    if (!tar_path || !rootfs_dir || rootfs_dir[0] == '\0') {
        return -1;
    }
    data = read_file_all(tar_path, &len);
    if (!data) {
        return -1;
    }
    trc = tar_extract_auto(data, len, rootfs_dir);
    free(data);
    return (trc == TAR_OK) ? 0 : -1;
}

int unpack_image_layers(const char *config_path,
                        const char *const *layer_paths,
                        unsigned long layer_count,
                        const char *img_dir)
{
    char *rootfs_dir = (char *)0;
    char *cfg_dst = (char *)0;
    unsigned long i;
    int rc = -1;

    if (!img_dir || img_dir[0] == '\0') {
        return -1;
    }
    if (layer_count > 0 && !layer_paths) {
        return -1;
    }

    rootfs_dir = cat2(img_dir, "/rootfs");
    if (!rootfs_dir || mkdir_p(rootfs_dir) != 0) {
        goto out;
    }

    if (config_path) {
        cfg_dst = cat2(img_dir, "/config.json");
        if (!cfg_dst || copy_file(config_path, cfg_dst, 0644) != 0) {
            goto out;
        }
    }

    for (i = 0; i < layer_count; i++) {
        if (!layer_paths[i] || unpack_tarball(layer_paths[i], rootfs_dir) != 0) {
            goto out;
        }
    }

    copy_host_dns(rootfs_dir);
    if (write_ready_marker(img_dir) != 0) {
        goto out;
    }

    rc = 0;

out:
    free(cfg_dst);
    free(rootfs_dir);
    return rc;
}

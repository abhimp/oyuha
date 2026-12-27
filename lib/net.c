#include "net.h"
#include "std.h"
#include "syscall/syscall.h"

static void ifreq_init(struct ifreq *ifr, const char *ifname)
{
    unsigned char *raw = (unsigned char *)ifr;
    unsigned long i;

    for (i = 0; i < sizeof(*ifr); i++) {
        raw[i] = 0;
    }
    for (i = 0; i < IFNAMSIZ - 1 && ifname[i] != '\0'; i++) {
        ifr->ifr_name[i] = ifname[i];
    }
}

int net_if_get_flags(const char *ifname, short *out_flags)
{
    struct ifreq ifr;
    long fd;

    if (!ifname || ifname[0] == '\0' || !out_flags) {
        return -1;
    }

    ifreq_init(&ifr, ifname);
    fd = sys_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (sys_ioctl(fd, SIOCGIFFLAGS, &ifr) < 0) {
        (void)close(fd);
        return -1;
    }
    (void)close(fd);
    *out_flags = ifr.ifr_flags;
    return 0;
}

int net_if_set_flags(const char *ifname, short flags)
{
    struct ifreq ifr;
    long fd;

    if (!ifname || ifname[0] == '\0') {
        return -1;
    }

    ifreq_init(&ifr, ifname);
    ifr.ifr_flags = flags;

    fd = sys_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (sys_ioctl(fd, SIOCSIFFLAGS, &ifr) < 0) {
        (void)close(fd);
        return -1;
    }
    (void)close(fd);
    return 0;
}

int net_if_up(const char *ifname)
{
    struct ifreq ifr;
    long fd;

    if (!ifname || ifname[0] == '\0') {
        return -1;
    }

    ifreq_init(&ifr, ifname);
    fd = sys_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (sys_ioctl(fd, SIOCGIFFLAGS, &ifr) < 0) {
        (void)close(fd);
        return -1;
    }
    ifr.ifr_flags = (short)(ifr.ifr_flags | IFF_UP);
    if (sys_ioctl(fd, SIOCSIFFLAGS, &ifr) < 0) {
        (void)close(fd);
        return -1;
    }
    (void)close(fd);
    return 0;
}

int net_if_down(const char *ifname)
{
    struct ifreq ifr;
    long fd;

    if (!ifname || ifname[0] == '\0') {
        return -1;
    }

    ifreq_init(&ifr, ifname);
    fd = sys_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (sys_ioctl(fd, SIOCGIFFLAGS, &ifr) < 0) {
        (void)close(fd);
        return -1;
    }
    ifr.ifr_flags = (short)(ifr.ifr_flags & (short)~IFF_UP);
    if (sys_ioctl(fd, SIOCSIFFLAGS, &ifr) < 0) {
        (void)close(fd);
        return -1;
    }
    (void)close(fd);
    return 0;
}

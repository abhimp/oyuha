#ifndef LIB_NET_H
#define LIB_NET_H

#define IFNAMSIZ 16

struct sockaddr {
    unsigned short sa_family;
    char           sa_data[14];
};

struct sockaddr_in {
    unsigned short sin_family;
    unsigned short sin_port;   /* network byte order */
    unsigned int   sin_addr;   /* network byte order */
    unsigned char  sin_zero[8];
};

/* Matches Linux UAPI struct ifreq: 40 bytes on LP64, 32 bytes on ILP32 */
struct ifreq {
    char ifr_name[IFNAMSIZ];
    union {
        struct sockaddr ifru_addr;
        short           ifru_flags;
        int             ifru_mtu;
        int             ifru_ifindex;
        void           *ifru_data;
        unsigned char   ifru_pad[2 * sizeof(unsigned long) + 8];
    } ifr_ifru;
};

#define ifr_addr    ifr_ifru.ifru_addr
#define ifr_flags   ifr_ifru.ifru_flags
#define ifr_mtu     ifr_ifru.ifru_mtu
#define ifr_ifindex ifr_ifru.ifru_ifindex
#define ifr_data    ifr_ifru.ifru_data

/* Network interface helpers (return 0 on success, -1 on error) */
int net_if_get_flags(const char *ifname, short *out_flags);
int net_if_set_flags(const char *ifname, short flags);
int net_if_up(const char *ifname);
int net_if_down(const char *ifname);

#endif /* LIB_NET_H */

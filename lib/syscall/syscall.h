#ifndef LIB_SYSCALL_H
#define LIB_SYSCALL_H

/* Standard file descriptors */
#define STDIN_FD  0
#define STDOUT_FD 1
#define STDERR_FD 2

/* Special directory fd and flags for *at() syscalls */
#define AT_FDCWD     (-100)
#define AT_REMOVEDIR 0x200
#define F_OK         0
#define X_OK         1

/* Memory protection & mapping flags for sys_mmap */
#define PROT_READ     0x1
#define PROT_WRITE    0x2
#define MAP_PRIVATE   0x02
#define MAP_ANONYMOUS 0x20

/* Namespace flags for sys_unshare / sys_clone */
#define CLONE_NEWNS     0x00020000
#define CLONE_NEWCGROUP 0x02000000
#define CLONE_NEWUTS    0x04000000
#define CLONE_NEWIPC    0x08000000
#define CLONE_NEWUSER   0x10000000
#define CLONE_NEWPID    0x20000000
#define CLONE_NEWNET    0x40000000
#define SIGKILL       9
#define SIGTERM       15
#define SIGCHLD       17

/* Mount flags for sys_mount / sys_umount2 */
#define MS_RDONLY     1UL
#define MS_REMOUNT    32UL
#define MS_BIND       4096UL
#define MS_REC        16384UL
#define MS_PRIVATE    (1UL << 18)
#define MS_SLAVE      (1UL << 19)
#define MNT_DETACH    2

/* prctl option */
#define PR_SET_NO_NEW_PRIVS 38

/* Directory entry type for getdents64 */
#define DT_DIR        4

/* Socket / interface flags for loopback bring-up */
#define AF_INET       2
#define SOCK_DGRAM    2
#define SIOCGIFFLAGS  0x8913
#define SIOCSIFFLAGS  0x8914
#define IFF_UP        0x1

/* Low-level syscall entry points */
long syscall0(long num);
long syscall1(long num, long a1);
long syscall2(long num, long a1, long a2);
long syscall3(long num, long a1, long a2, long a3);
long syscall4(long num, long a1, long a2, long a3, long a4);
long syscall5(long num, long a1, long a2, long a3, long a4, long a5);
long syscall6(long num, long a1, long a2, long a3, long a4, long a5, long a6);

/* Typed syscall wrappers */
long sys_read(long fd, void *buf, unsigned long len);
long sys_write(long fd, const void *buf, unsigned long len);
#if defined(__x86_64__) || defined(__i386__)
long sys_open(const char *path, long flags, long mode);
#endif
long sys_openat(long dirfd, const char *path, long flags, long mode);
long sys_mkdirat(long dirfd, const char *path, long mode);
long sys_unlinkat(long dirfd, const char *path, long flags);
long sys_linkat(long olddirfd, const char *oldpath, long newdirfd, const char *newpath, long flags);
long sys_symlinkat(const char *target, long newdirfd, const char *linkpath);
long sys_readlinkat(long dirfd, const char *path, char *buf, unsigned long bufsiz);
long sys_getdents64(long fd, void *dirp, unsigned long count);
long sys_fchmodat(long dirfd, const char *path, long mode);
long sys_faccessat(long dirfd, const char *path, long mode, long flags);
long sys_dup3(long oldfd, long newfd, long flags);
long sys_pipe2(int fds[2], long flags);
long sys_close(long fd);
long sys_lseek(long fd, long offset, long whence);
long sys_mmap(void *addr, unsigned long len, long prot, long flags, long fd, long offset);
long sys_munmap(void *addr, unsigned long len);
long sys_getpid(void);
long sys_getuid(void);
long sys_getgid(void);
long sys_fork(void);
long sys_execve(const char *path, char *const argv[], char *const envp[]);
long sys_wait4(long pid, int *status, long options, void *rusage);
long sys_kill(long pid, long sig);
long sys_nanosleep(const void *req, void *rem);
long sys_getcwd(char *buf, unsigned long size);
long sys_chdir(const char *path);
long sys_chroot(const char *path);
long sys_pivot_root(const char *new_root, const char *put_old);
long sys_prctl(long option, unsigned long arg2, unsigned long arg3,
               unsigned long arg4, unsigned long arg5);
long sys_mount(const char *src, const char *target, const char *fstype,
               unsigned long flags, const void *data);
long sys_umount2(const char *target, long flags);
long sys_sethostname(const char *name, unsigned long len);
long sys_unshare(long flags);
long sys_socket(long domain, long type, long protocol);
long sys_ioctl(long fd, unsigned long request, void *arg);
__attribute__((noreturn)) void sys_exit(long code);
__attribute__((noreturn)) void sys_exit_group(long code);

#endif /* LIB_SYSCALL_H */

#include "syscall.h"

#define LIB_SYSCALL_IMPL
#if defined(__x86_64__)
#include "syscall_amd64.h"
#elif defined(__aarch64__)
#include "syscall_arm64.h"
#elif defined(__i386__)
#include "syscall_x86.h"
#else
#error "Unsupported architecture for lib/syscall/syscall.c"
#endif
#undef LIB_SYSCALL_IMPL

long sys_read(long fd, void *buf, unsigned long len)
{
    return syscall3(SYS_read, fd, (long)buf, (long)len);
}

long sys_write(long fd, const void *buf, unsigned long len)
{
    return syscall3(SYS_write, fd, (long)buf, (long)len);
}

#ifdef SYS_open
long sys_open(const char *path, long flags, long mode)
{
    return syscall3(SYS_open, (long)path, flags, mode);
}
#endif

long sys_openat(long dirfd, const char *path, long flags, long mode)
{
    return syscall4(SYS_openat, dirfd, (long)path, flags, mode);
}

long sys_mkdirat(long dirfd, const char *path, long mode)
{
    return syscall3(SYS_mkdirat, dirfd, (long)path, mode);
}

long sys_unlinkat(long dirfd, const char *path, long flags)
{
    return syscall3(SYS_unlinkat, dirfd, (long)path, flags);
}

long sys_linkat(long olddirfd, const char *oldpath, long newdirfd, const char *newpath, long flags)
{
    return syscall5(SYS_linkat, olddirfd, (long)oldpath, newdirfd, (long)newpath, flags);
}

long sys_symlinkat(const char *target, long newdirfd, const char *linkpath)
{
    return syscall3(SYS_symlinkat, (long)target, newdirfd, (long)linkpath);
}

long sys_readlinkat(long dirfd, const char *path, char *buf, unsigned long bufsiz)
{
    return syscall4(SYS_readlinkat, dirfd, (long)path, (long)buf, (long)bufsiz);
}

long sys_getdents64(long fd, void *dirp, unsigned long count)
{
    return syscall3(SYS_getdents64, fd, (long)dirp, (long)count);
}

long sys_fchmodat(long dirfd, const char *path, long mode)
{
    return syscall3(SYS_fchmodat, dirfd, (long)path, mode);
}

long sys_faccessat(long dirfd, const char *path, long mode, long flags)
{
    return syscall4(SYS_faccessat, dirfd, (long)path, mode, flags);
}

long sys_dup3(long oldfd, long newfd, long flags)
{
    return syscall3(SYS_dup3, oldfd, newfd, flags);
}

long sys_pipe2(int fds[2], long flags)
{
    return syscall2(SYS_pipe2, (long)fds, flags);
}

long sys_close(long fd)
{
    return syscall1(SYS_close, fd);
}

long sys_lseek(long fd, long offset, long whence)
{
    return syscall3(SYS_lseek, fd, offset, whence);
}

long sys_mmap(void *addr, unsigned long len, long prot, long flags, long fd, long offset)
{
#if defined(SYS_mmap2)
    return syscall6(SYS_mmap2, (long)addr, (long)len, prot, flags, fd, offset >> 12);
#else
    return syscall6(SYS_mmap, (long)addr, (long)len, prot, flags, fd, offset);
#endif
}

long sys_munmap(void *addr, unsigned long len)
{
    return syscall2(SYS_munmap, (long)addr, (long)len);
}

long sys_getpid(void)
{
    return syscall0(SYS_getpid);
}

long sys_getuid(void)
{
    return syscall0(SYS_getuid);
}

long sys_getgid(void)
{
    return syscall0(SYS_getgid);
}

long sys_fork(void)
{
#if defined(SYS_fork)
    return syscall0(SYS_fork);
#else
    return syscall5(SYS_clone, SIGCHLD, 0, 0, 0, 0);
#endif
}

long sys_execve(const char *path, char *const argv[], char *const envp[])
{
    return syscall3(SYS_execve, (long)path, (long)argv, (long)envp);
}

long sys_wait4(long pid, int *status, long options, void *rusage)
{
    return syscall4(SYS_wait4, pid, (long)status, options, (long)rusage);
}

long sys_kill(long pid, long sig)
{
    return syscall2(SYS_kill, pid, sig);
}

long sys_nanosleep(const void *req, void *rem)
{
    return syscall2(SYS_nanosleep, (long)req, (long)rem);
}

long sys_getcwd(char *buf, unsigned long size)
{
    return syscall2(SYS_getcwd, (long)buf, (long)size);
}

long sys_chdir(const char *path)
{
    return syscall1(SYS_chdir, (long)path);
}

long sys_chroot(const char *path)
{
    return syscall1(SYS_chroot, (long)path);
}

long sys_pivot_root(const char *new_root, const char *put_old)
{
    return syscall2(SYS_pivot_root, (long)new_root, (long)put_old);
}

long sys_prctl(long option, unsigned long arg2, unsigned long arg3,
               unsigned long arg4, unsigned long arg5)
{
    return syscall5(SYS_prctl, option, (long)arg2, (long)arg3, (long)arg4, (long)arg5);
}

long sys_mount(const char *src, const char *target, const char *fstype,
               unsigned long flags, const void *data)
{
    return syscall5(SYS_mount, (long)src, (long)target, (long)fstype, (long)flags, (long)data);
}

long sys_umount2(const char *target, long flags)
{
    return syscall2(SYS_umount2, (long)target, flags);
}

long sys_sethostname(const char *name, unsigned long len)
{
    return syscall2(SYS_sethostname, (long)name, (long)len);
}

long sys_unshare(long flags)
{
    return syscall1(SYS_unshare, flags);
}

long sys_socket(long domain, long type, long protocol)
{
    return syscall3(SYS_socket, domain, type, protocol);
}

long sys_ioctl(long fd, unsigned long request, void *arg)
{
    return syscall3(SYS_ioctl, fd, (long)request, (long)arg);
}

__attribute__((noreturn))
void sys_exit(long code)
{
    (void)syscall1(SYS_exit, code);
    __builtin_unreachable();
}

__attribute__((noreturn))
void sys_exit_group(long code)
{
    (void)syscall1(SYS_exit_group, code);
    __builtin_unreachable();
}

#ifndef LIB_SYSCALL_AMD64_H
#define LIB_SYSCALL_AMD64_H

#ifndef LIB_SYSCALL_IMPL
#error "syscall_amd64.h may only be included from syscall.c"
#endif

#if !defined(__linux__) || !defined(__x86_64__)
#error "lib/syscall/syscall_amd64.h targets Linux x86_64."
#endif

/* Linux x86_64 syscall numbers */
#define SYS_read       0
#define SYS_write      1
#define SYS_open       2
#define SYS_close      3
#define SYS_lseek      8
#define SYS_mmap       9
#define SYS_munmap     11
#define SYS_ioctl      16
#define SYS_getpid     39
#define SYS_socket     41
#define SYS_clone      56
#define SYS_fork       57
#define SYS_nanosleep  35
#define SYS_execve     59
#define SYS_exit       60
#define SYS_wait4      61
#define SYS_kill       62
#define SYS_getcwd     79
#define SYS_chdir      80
#define SYS_getuid     102
#define SYS_getgid     104
#define SYS_chroot      161
#define SYS_pivot_root  155
#define SYS_prctl       157
#define SYS_mount       165
#define SYS_umount2     166
#define SYS_sethostname 170
#define SYS_getdents64  217
#define SYS_exit_group  231
#define SYS_openat      257
#define SYS_mkdirat     258
#define SYS_unlinkat    263
#define SYS_linkat      265
#define SYS_symlinkat   266
#define SYS_readlinkat  267
#define SYS_fchmodat    268
#define SYS_faccessat   269
#define SYS_unshare     272
#define SYS_dup3        292
#define SYS_pipe2       293

long syscall0(long num)
{
    long ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num)
        : "rcx", "r11", "memory"
    );
    return ret;
}

long syscall1(long num, long a1)
{
    long ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1)
        : "rcx", "r11", "memory"
    );
    return ret;
}

long syscall2(long num, long a1, long a2)
{
    long ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2)
        : "rcx", "r11", "memory"
    );
    return ret;
}

long syscall3(long num, long a1, long a2, long a3)
{
    long ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3)
        : "rcx", "r11", "memory"
    );
    return ret;
}

long syscall4(long num, long a1, long a2, long a3, long a4)
{
    long ret;
    register long r10 __asm__("r10") = a4;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
        : "rcx", "r11", "memory"
    );
    return ret;
}

long syscall5(long num, long a1, long a2, long a3, long a4, long a5)
{
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
        : "rcx", "r11", "memory"
    );
    return ret;
}

long syscall6(long num, long a1, long a2, long a3,
              long a4, long a5, long a6)
{
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    register long r9  __asm__("r9")  = a6;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory"
    );
    return ret;
}

#endif /* LIB_SYSCALL_AMD64_H */

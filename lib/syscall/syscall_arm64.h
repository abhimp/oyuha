#ifndef LIB_SYSCALL_ARM64_H
#define LIB_SYSCALL_ARM64_H

#ifndef LIB_SYSCALL_IMPL
#error "syscall_arm64.h may only be included from syscall.c"
#endif

#if !defined(__linux__) || !defined(__aarch64__)
#error "lib/syscall/syscall_arm64.h targets Linux arm64 (aarch64)."
#endif

/* Linux arm64 (asm-generic) syscall numbers */
#define SYS_getcwd     17
#define SYS_dup3       24
#define SYS_ioctl      29
#define SYS_mkdirat    34
#define SYS_unlinkat   35
#define SYS_symlinkat  36
#define SYS_linkat     37
#define SYS_umount2    39
#define SYS_mount       40
#define SYS_pivot_root  41
#define SYS_faccessat   48
#define SYS_chdir       49
#define SYS_chroot      51
#define SYS_fchmodat    53
#define SYS_openat      56
#define SYS_close       57
#define SYS_pipe2       59
#define SYS_getdents64  61
#define SYS_lseek       62
#define SYS_read        63
#define SYS_write       64
#define SYS_readlinkat  78
#define SYS_exit        93
#define SYS_exit_group  94
#define SYS_unshare     97
#define SYS_nanosleep   101
#define SYS_kill        129
#define SYS_sethostname 161
#define SYS_prctl       167
#define SYS_getpid     172
#define SYS_getuid     174
#define SYS_getgid     176
#define SYS_socket     198
#define SYS_munmap     215
#define SYS_clone      220
#define SYS_execve     221
#define SYS_mmap       222
#define SYS_wait4      260

long syscall0(long num)
{
    register long x8 __asm__("x8") = num;
    register long x0 __asm__("x0");
    __asm__ volatile (
        "svc #0"
        : "=r"(x0)
        : "r"(x8)
        : "memory"
    );
    return x0;
}

long syscall1(long num, long a1)
{
    register long x8 __asm__("x8") = num;
    register long x0 __asm__("x0") = a1;
    __asm__ volatile (
        "svc #0"
        : "+r"(x0)
        : "r"(x8)
        : "memory"
    );
    return x0;
}

long syscall2(long num, long a1, long a2)
{
    register long x8 __asm__("x8") = num;
    register long x0 __asm__("x0") = a1;
    register long x1 __asm__("x1") = a2;
    __asm__ volatile (
        "svc #0"
        : "+r"(x0)
        : "r"(x8), "r"(x1)
        : "memory"
    );
    return x0;
}

long syscall3(long num, long a1, long a2, long a3)
{
    register long x8 __asm__("x8") = num;
    register long x0 __asm__("x0") = a1;
    register long x1 __asm__("x1") = a2;
    register long x2 __asm__("x2") = a3;
    __asm__ volatile (
        "svc #0"
        : "+r"(x0)
        : "r"(x8), "r"(x1), "r"(x2)
        : "memory"
    );
    return x0;
}

long syscall4(long num, long a1, long a2, long a3, long a4)
{
    register long x8 __asm__("x8") = num;
    register long x0 __asm__("x0") = a1;
    register long x1 __asm__("x1") = a2;
    register long x2 __asm__("x2") = a3;
    register long x3 __asm__("x3") = a4;
    __asm__ volatile (
        "svc #0"
        : "+r"(x0)
        : "r"(x8), "r"(x1), "r"(x2), "r"(x3)
        : "memory"
    );
    return x0;
}

long syscall5(long num, long a1, long a2, long a3, long a4, long a5)
{
    register long x8 __asm__("x8") = num;
    register long x0 __asm__("x0") = a1;
    register long x1 __asm__("x1") = a2;
    register long x2 __asm__("x2") = a3;
    register long x3 __asm__("x3") = a4;
    register long x4 __asm__("x4") = a5;
    __asm__ volatile (
        "svc #0"
        : "+r"(x0)
        : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4)
        : "memory"
    );
    return x0;
}

long syscall6(long num, long a1, long a2, long a3,
                            long a4, long a5, long a6)
{
    register long x8 __asm__("x8") = num;
    register long x0 __asm__("x0") = a1;
    register long x1 __asm__("x1") = a2;
    register long x2 __asm__("x2") = a3;
    register long x3 __asm__("x3") = a4;
    register long x4 __asm__("x4") = a5;
    register long x5 __asm__("x5") = a6;
    __asm__ volatile (
        "svc #0"
        : "+r"(x0)
        : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
        : "memory"
    );
    return x0;
}

#endif /* LIB_SYSCALL_ARM64_H */

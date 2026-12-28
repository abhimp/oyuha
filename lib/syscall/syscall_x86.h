#ifndef LIB_SYSCALL_X86_H
#define LIB_SYSCALL_X86_H

#ifndef LIB_SYSCALL_IMPL
#error "syscall_x86.h may only be included from syscall.c"
#endif

#if !defined(__linux__) || !defined(__i386__)
#error "lib/syscall/syscall_x86.h targets Linux x86 (i386)."
#endif

/* Linux x86 (i386) syscall numbers */
#define SYS_exit       1
#define SYS_fork       2
#define SYS_read       3
#define SYS_write      4
#define SYS_open       5
#define SYS_close      6
#define SYS_execve     11
#define SYS_chdir      12
#define SYS_lseek      19
#define SYS_getpid     20
#define SYS_mount      21
#define SYS_getuid     24
#define SYS_getgid     47
#define SYS_umount2    52
#define SYS_ioctl      54
#define SYS_chroot     61
#define SYS_kill       37
#define SYS_sethostname 74
#define SYS_munmap     91
#define SYS_wait4       114
#define SYS_clone       120
#define SYS_prctl       172
#define SYS_nanosleep   162
#define SYS_getcwd      183
#define SYS_mmap2       192
#define SYS_pivot_root  217
#define SYS_getdents64  220
#define SYS_exit_group  252
#define SYS_openat      295
#define SYS_mkdirat     296
#define SYS_unlinkat    301
#define SYS_linkat      303
#define SYS_symlinkat   304
#define SYS_readlinkat  305
#define SYS_fchmodat    306
#define SYS_faccessat   307
#define SYS_unshare     310
#define SYS_dup3        330
#define SYS_pipe2       331
#define SYS_socket     359

long syscall0(long num)
{
    long ret;
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(num)
        : "memory"
    );
    return ret;
}

long syscall1(long num, long a1)
{
    long ret;
#if defined(__PIC__)
    __asm__ volatile (
        "xchg %%ebx, %k[a1]\n\t"
        "int $0x80\n\t"
        "xchg %%ebx, %k[a1]"
        : "=a"(ret), [a1] "+r"(a1)
        : "a"(num)
        : "memory"
    );
#else
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(num), "b"(a1)
        : "memory"
    );
#endif
    return ret;
}

long syscall2(long num, long a1, long a2)
{
    long ret;
#if defined(__PIC__)
    __asm__ volatile (
        "xchg %%ebx, %k[a1]\n\t"
        "int $0x80\n\t"
        "xchg %%ebx, %k[a1]"
        : "=a"(ret), [a1] "+r"(a1)
        : "a"(num), "c"(a2)
        : "memory"
    );
#else
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(num), "b"(a1), "c"(a2)
        : "memory"
    );
#endif
    return ret;
}

long syscall3(long num, long a1, long a2, long a3)
{
    long ret;
#if defined(__PIC__)
    __asm__ volatile (
        "xchg %%ebx, %k[a1]\n\t"
        "int $0x80\n\t"
        "xchg %%ebx, %k[a1]"
        : "=a"(ret), [a1] "+r"(a1)
        : "a"(num), "c"(a2), "d"(a3)
        : "memory"
    );
#else
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(num), "b"(a1), "c"(a2), "d"(a3)
        : "memory"
    );
#endif
    return ret;
}

long syscall4(long num, long a1, long a2, long a3, long a4)
{
    long ret;
#if defined(__PIC__)
    __asm__ volatile (
        "xchg %%ebx, %k[a1]\n\t"
        "int $0x80\n\t"
        "xchg %%ebx, %k[a1]"
        : "=a"(ret), [a1] "+r"(a1)
        : "a"(num), "c"(a2), "d"(a3), "S"(a4)
        : "memory"
    );
#else
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(num), "b"(a1), "c"(a2), "d"(a3), "S"(a4)
        : "memory"
    );
#endif
    return ret;
}

long syscall5(long num, long a1, long a2, long a3, long a4, long a5)
{
    long ret;
#if defined(__PIC__)
    long args[2] = { a1, num };
    __asm__ volatile (
        "push %%ebx\n\t"
        "mov (%%eax), %%ebx\n\t"
        "mov 4(%%eax), %%eax\n\t"
        "int $0x80\n\t"
        "pop %%ebx"
        : "=a"(ret)
        : "a"(args), "m"(args), "c"(a2), "d"(a3), "S"(a4), "D"(a5)
        : "memory"
    );
#else
    __asm__ volatile (
        "int $0x80"
        : "=a"(ret)
        : "a"(num), "b"(a1), "c"(a2), "d"(a3), "S"(a4), "D"(a5)
        : "memory"
    );
#endif
    return ret;
}

long syscall6(long num, long a1, long a2, long a3,
                            long a4, long a5, long a6)
{
    long ret;
    /* Save/restore both ebx and ebp via eax-indexed args[] so this works
     * cleanly under both PIC/PIE and frame-pointer builds without esp-offset
     * hazards. */
    long args[3] = { a1, a6, num };
    __asm__ volatile (
        "push %%ebp\n\t"
        "push %%ebx\n\t"
        "mov (%%eax), %%ebx\n\t"
        "mov 4(%%eax), %%ebp\n\t"
        "mov 8(%%eax), %%eax\n\t"
        "int $0x80\n\t"
        "pop %%ebx\n\t"
        "pop %%ebp"
        : "=a"(ret)
        : "a"(args), "m"(args), "c"(a2), "d"(a3), "S"(a4), "D"(a5)
        : "memory"
    );
    return ret;
}

#endif /* LIB_SYSCALL_X86_H */

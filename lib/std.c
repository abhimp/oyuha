#include "std.h"
#include "syscall/syscall.h"
#include "vdso.h"

static vdso_clock_gettime_fn g_clock_gettime = (vdso_clock_gettime_fn)0;
static int g_argc = 0;
static char **g_argv = (char **)0;
static char **g_envp = (char **)0;

int std_argc(void) {
    return g_argc;
}

char **std_argv(void) {
    return g_argv;
}

char **std_envp(void) {
    return g_envp;
}

long open(const char *path, long flags, long mode) {
    return sys_openat(AT_FDCWD, path, flags, mode);
}

long create(const char *path, long mode) {
    return open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
}

long read(long fd, void *buf, unsigned long len) {
    return sys_read(fd, buf, len);
}

long write(long fd, const void *buf, unsigned long len) {
    return sys_write(fd, buf, len);
}

long seek(long fd, long offset, long whence) {
    return sys_lseek(fd, offset, whence);
}

long tell(long fd) {
    return sys_lseek(fd, 0, SEEK_CUR);
}

long close(long fd) {
    return sys_close(fd);
}

unsigned long cstr_len(const char *s) {
    unsigned long n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

long print_str(const char *s) {
    unsigned long len = cstr_len(s);
    unsigned long written = 0;
    while (written < len) {
        long n = sys_write(STDOUT_FD, s + written, len - written);
        if (n < 0) {
            return n;
        }
        written += (unsigned long)n;
    }
    return (long)written;
}

long print_ulong(unsigned long val) {
    char buf[32];
    unsigned long i = sizeof(buf) - 1;
    buf[i] = '\0';
    if (val == 0) {
        buf[--i] = '0';
    } else {
        while (val != 0) {
            buf[--i] = (char)('0' + (val % 10));
            val /= 10;
        }
    }
    return print_str(buf + i);
}

int get_unix_time(unsigned long *sec_out) {
    struct vdso_timespec ts;
    if (!g_clock_gettime || !sec_out) {
        return -1;
    }
    if (g_clock_gettime(VDSO_CLOCK_REALTIME, &ts) != 0) {
        return -1;
    }
    *sec_out = (unsigned long)ts.tv_sec;
    return 0;
}

extern int main(void);

__attribute__((noreturn))
void _start_c(const unsigned long *sp) {
    struct vdso vdso;
    const void *ehdr = vdso_find_ehdr(sp);

    g_argc = (int)sp[0];
    g_argv = (char **)(sp + 1);
    g_envp = (char **)(sp + 1 + sp[0] + 1);

    if (vdso_init(&vdso, ehdr) == 0) {
        g_clock_gettime = (vdso_clock_gettime_fn)vdso_sym(&vdso, VDSO_SYM_CLOCK_GETTIME);
    }

    sys_exit(main());
}

#if defined(__x86_64__)
__asm__ (
    ".text\n\t"
    ".global _start\n\t"
    ".type _start, @function\n\t"
    "_start:\n\t"
    "    mov %rsp, %rdi\n\t"
    "    and $-16, %rsp\n\t"
    "    call _start_c\n\t"
);
#elif defined(__i386__)
__asm__ (
    ".text\n\t"
    ".global _start\n\t"
    ".type _start, @function\n\t"
    "_start:\n\t"
    "    mov %esp, %eax\n\t"
    "    and $-16, %esp\n\t"
    "    sub $12, %esp\n\t"
    "    push %eax\n\t"
    "    call _start_c\n\t"
);
#elif defined(__aarch64__)
__asm__ (
    ".text\n\t"
    ".global _start\n\t"
    ".type _start, @function\n\t"
    "_start:\n\t"
    "    mov x0, sp\n\t"
    "    and sp, x0, #-16\n\t"
    "    bl _start_c\n\t"
);
#else
#error "Unsupported architecture for _start trampoline."
#endif

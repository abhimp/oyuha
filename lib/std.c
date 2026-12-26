#include "std.h"
#include "syscall/syscall.h"
#include "vdso.h"

static vdso_clock_gettime_fn g_clock_gettime = (vdso_clock_gettime_fn)0;
static int g_argc = 0;
static char **g_argv = (char **)0;
static char **g_envp = (char **)0;

int std_argc(void)
{
    return g_argc;
}

char **std_argv(void)
{
    return g_argv;
}

char **std_envp(void)
{
    return g_envp;
}

static const char *lookup_env(const char *key)
{
    char **ep = g_envp;
    unsigned long klen = cstr_len(key);
    if (!ep) {
        return (const char *)0;
    }
    while (*ep) {
        const char *e = *ep;
        unsigned long j = 0;
        while (j < klen && e[j] == key[j]) j++;
        if (j == klen && e[j] == '=') {
            return e + klen + 1;
        }
        ep++;
    }
    return (const char *)0;
}

char *find_in_path(const char *prog)
{
    const char *path_env;
    unsigned long plen;
    unsigned long i;
    const char *p;

    if (!prog || prog[0] == '\0') {
        return (char *)0;
    }
    plen = cstr_len(prog);

    for (i = 0; i < plen; i++) {
        if (prog[i] == '/') {
            if (sys_faccessat(AT_FDCWD, prog, X_OK, 0) == 0) {
                char *dup = (char *)malloc(plen + 1);
                if (!dup) return (char *)0;
                for (i = 0; i < plen; i++) dup[i] = prog[i];
                dup[plen] = '\0';
                return dup;
            }
            return (char *)0;
        }
    }

    path_env = lookup_env("PATH");
    if (!path_env || path_env[0] == '\0') {
        path_env = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
    }

    p = path_env;
    for (;;) {
        const char *seg = p;
        unsigned long slen = 0;
        unsigned long pos = 0;
        char *cand;

        while (*p && *p != ':') { p++; slen++; }
        cand = (char *)malloc((slen ? slen : 1) + 1 + plen + 1);
        if (!cand) {
            return (char *)0;
        }
        if (slen == 0) {
            cand[pos++] = '.';
        } else {
            for (i = 0; i < slen; i++) cand[pos++] = seg[i];
        }
        if (cand[pos - 1] != '/') cand[pos++] = '/';
        for (i = 0; i < plen; i++) cand[pos++] = prog[i];
        cand[pos] = '\0';

        if (sys_faccessat(AT_FDCWD, cand, X_OK, 0) == 0) {
            return cand;
        }
        free(cand);

        if (*p == '\0') {
            break;
        }
        p++;
    }
    return (char *)0;
}

int exec_cmd(char *const argv[], const char *stderr_path)
{
    char *bin;
    long pid;
    int status = 0;

    if (!argv || !argv[0]) {
        return -1;
    }

    bin = find_in_path(argv[0]);
    if (!bin) {
        return 127;
    }

    pid = sys_fork();
    if (pid < 0) {
        free(bin);
        return -1;
    }

    if (pid == 0) {
        if (stderr_path) {
            long efd = create(stderr_path, 0600);
            if (efd >= 0) {
                (void)sys_dup3(efd, STDERR_FD, 0);
                if (efd != STDERR_FD) {
                    (void)close(efd);
                }
            }
        }
        (void)sys_execve(bin, argv, g_envp);
        sys_exit(127);
    }

    free(bin);
    while (sys_wait4(pid, &status, 0, (void *)0) < 0) {
        /* retry if interrupted */
    }
    if ((status & 0x7F) == 0) {
        return (status >> 8) & 0xFF;
    }
    return 128 + (status & 0x7F);
}

int system(const char *cmd)
{
    char *argv[4];
    if (!cmd) {
        return 1; /* shell is assumed available */
    }
    argv[0] = (char *)"/bin/sh";
    argv[1] = (char *)"-c";
    argv[2] = (char *)cmd;
    argv[3] = (char *)0;
    return exec_cmd(argv, (const char *)0);
}

long open(const char *path, long flags, long mode)
{
    return sys_openat(AT_FDCWD, path, flags, mode);
}

long create(const char *path, long mode)
{
    return open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
}

long read(long fd, void *buf, unsigned long len)
{
    return sys_read(fd, buf, len);
}

long write(long fd, const void *buf, unsigned long len)
{
    return sys_write(fd, buf, len);
}

long seek(long fd, long offset, long whence)
{
    return sys_lseek(fd, offset, whence);
}

long tell(long fd)
{
    return sys_lseek(fd, 0, SEEK_CUR);
}

long close(long fd)
{
    return sys_close(fd);
}

unsigned long cstr_len(const char *s)
{
    unsigned long n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

long print_str(const char *s)
{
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

long print_ulong(unsigned long val)
{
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

int get_unix_time(unsigned long *sec_out)
{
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
void _start_c(const unsigned long *sp)
{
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

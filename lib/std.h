#ifndef LIB_STD_H
#define LIB_STD_H

/* Standard file descriptors */
#define STDIN_FD  0
#define STDOUT_FD 1
#define STDERR_FD 2

/* File open flags (Linux octal values, shared across amd64/arm64/i386) */
#define O_RDONLY  00000000
#define O_WRONLY  00000001
#define O_RDWR    00000002
#define O_CREAT     00000100
#define O_TRUNC     00001000
#define O_APPEND    00002000
#if defined(__aarch64__)
#define O_DIRECTORY 00040000
#else
#define O_DIRECTORY 00200000
#endif

/* Seek origins */
#define SEEK_SET  0
#define SEEK_CUR  1
#define SEEK_END  2

/* File I/O */
long open(const char *path, long flags, long mode);
long create(const char *path, long mode);
long read(long fd, void *buf, unsigned long len);
long write(long fd, const void *buf, unsigned long len);
long seek(long fd, long offset, long whence);
long tell(long fd);
long close(long fd);

/* Memory allocation */
void *malloc(unsigned long size);
void *calloc(unsigned long nmemb, unsigned long size);
void *realloc(void *ptr, unsigned long size);
void free(void *ptr);

/* Process arguments / environment captured at startup */
int std_argc(void);
char **std_argv(void);
char **std_envp(void);

/* Subprocess execution (no libc) */
char *find_in_path(const char *prog);
int exec_cmd(char *const argv[], const char *stderr_path);
int system(const char *cmd);

/* String, output, and time helpers */
unsigned long cstr_len(const char *s);
long print_str(const char *s);
long print_ulong(unsigned long val);
int get_unix_time(unsigned long *sec_out);

#endif /* LIB_STD_H */

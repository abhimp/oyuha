#ifndef UTILITY_VDSO_H
#define UTILITY_VDSO_H

#if !defined(__linux__)
#error "utility/vdso.h targets Linux."
#endif

#if defined(__x86_64__)
#define VDSO_ELF_CLASS            2 /* ELFCLASS64 */
#define VDSO_SYM_CLOCK_GETTIME    "__vdso_clock_gettime"
#define VDSO_SYM_GETTIMEOFDAY     "__vdso_gettimeofday"
#define VDSO_SYM_TIME             "__vdso_time"
#define VDSO_SYM_GETCPU           "__vdso_getcpu"
#define VDSO_SYM_CLOCK_GETRES     "__vdso_clock_getres"
#define VDSO_SYM_GETRANDOM        "__vdso_getrandom"
#elif defined(__aarch64__)
#define VDSO_ELF_CLASS            2 /* ELFCLASS64 */
#define VDSO_SYM_CLOCK_GETTIME    "__kernel_clock_gettime"
#define VDSO_SYM_GETTIMEOFDAY     "__kernel_gettimeofday"
#define VDSO_SYM_CLOCK_GETRES     "__kernel_clock_getres"
#define VDSO_SYM_GETCPU           "__kernel_getcpu"
#elif defined(__i386__)
#define VDSO_ELF_CLASS            1 /* ELFCLASS32 */
#define VDSO_SYM_CLOCK_GETTIME    "__vdso_clock_gettime"
#define VDSO_SYM_CLOCK_GETTIME64  "__vdso_clock_gettime64"
#define VDSO_SYM_GETTIMEOFDAY     "__vdso_gettimeofday"
#define VDSO_SYM_TIME             "__vdso_time"
#define VDSO_SYM_VSYSCALL         "__kernel_vsyscall"
#else
#error "Unsupported architecture for utility/vdso.h"
#endif

/* Auxiliary vector types */
#define VDSO_AT_NULL         0
#define VDSO_AT_SYSINFO      32
#define VDSO_AT_SYSINFO_EHDR 33

/* ELF constants */
#define VDSO_PT_LOAD         1
#define VDSO_PT_DYNAMIC      2

#define VDSO_DT_NULL         0
#define VDSO_DT_HASH         4
#define VDSO_DT_STRTAB       5
#define VDSO_DT_SYMTAB       6
#define VDSO_DT_SYMENT       11
#define VDSO_DT_GNU_HASH     0x6ffffef5UL

#define VDSO_SHN_UNDEF       0
#define VDSO_STB_GLOBAL      1
#define VDSO_STB_WEAK        2

/* Common Linux clock IDs */
#define VDSO_CLOCK_REALTIME  0
#define VDSO_CLOCK_MONOTONIC 1

/* Native timespec layout matching clock_gettime in the vDSO */
struct vdso_timespec {
    long tv_sec;
    long tv_nsec;
};

struct vdso_timeval {
    long tv_sec;
    long tv_usec;
};

typedef int  (*vdso_clock_gettime_fn)(int clk_id, struct vdso_timespec *tp);
typedef int  (*vdso_clock_getres_fn)(int clk_id, struct vdso_timespec *res);
typedef int  (*vdso_gettimeofday_fn)(struct vdso_timeval *tv, void *tz);
typedef long (*vdso_time_fn)(long *tloc);
typedef int  (*vdso_getcpu_fn)(unsigned int *cpu, unsigned int *node, void *tcache);

/* Minimal ELF header definitions (freestanding, no <elf.h> required) */
#if VDSO_ELF_CLASS == 2

struct vdso_elf_ehdr {
    unsigned char  e_ident[16];
    unsigned short e_type;
    unsigned short e_machine;
    unsigned int   e_version;
    unsigned long  e_entry;
    unsigned long  e_phoff;
    unsigned long  e_shoff;
    unsigned int   e_flags;
    unsigned short e_ehsize;
    unsigned short e_phentsize;
    unsigned short e_phnum;
    unsigned short e_shentsize;
    unsigned short e_shnum;
    unsigned short e_shstrndx;
};

struct vdso_elf_phdr {
    unsigned int  p_type;
    unsigned int  p_flags;
    unsigned long p_offset;
    unsigned long p_vaddr;
    unsigned long p_paddr;
    unsigned long p_filesz;
    unsigned long p_memsz;
    unsigned long p_align;
};

struct vdso_elf_dyn {
    long          d_tag;
    unsigned long d_val;
};

struct vdso_elf_sym {
    unsigned int   st_name;
    unsigned char  st_info;
    unsigned char  st_other;
    unsigned short st_shndx;
    unsigned long  st_value;
    unsigned long  st_size;
};

#else /* VDSO_ELF_CLASS == 1 (ELF32) */

struct vdso_elf_ehdr {
    unsigned char  e_ident[16];
    unsigned short e_type;
    unsigned short e_machine;
    unsigned int   e_version;
    unsigned int   e_entry;
    unsigned int   e_phoff;
    unsigned int   e_shoff;
    unsigned int   e_flags;
    unsigned short e_ehsize;
    unsigned short e_phentsize;
    unsigned short e_phnum;
    unsigned short e_shentsize;
    unsigned short e_shnum;
    unsigned short e_shstrndx;
};

struct vdso_elf_phdr {
    unsigned int p_type;
    unsigned int p_offset;
    unsigned int p_vaddr;
    unsigned int p_paddr;
    unsigned int p_filesz;
    unsigned int p_memsz;
    unsigned int p_flags;
    unsigned int p_align;
};

struct vdso_elf_dyn {
    int          d_tag;
    unsigned int d_val;
};

struct vdso_elf_sym {
    unsigned int   st_name;
    unsigned int   st_value;
    unsigned int   st_size;
    unsigned char  st_info;
    unsigned char  st_other;
    unsigned short st_shndx;
};

#endif

struct vdso {
    unsigned long              load_bias;
    const struct vdso_elf_sym *symtab;
    const char                *strtab;
    const unsigned int        *hash;     /* DT_HASH (optional) */
    const unsigned int        *gnu_hash; /* DT_GNU_HASH (optional) */
};

static inline int vdso_streq(const char *a, const char *b) {
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static inline unsigned long vdso_sysv_hash(const char *s) {
    unsigned long h = 0;
    while (*s) {
        unsigned long g;
        h = (h << 4) + (unsigned char)*s++;
        g = h & 0xf0000000UL;
        if (g) {
            h ^= g >> 24;
        }
        h &= ~g;
    }
    return h;
}

static inline unsigned int vdso_gnu_hash(const char *s) {
    unsigned int h = 5381;
    while (*s) {
        h = (h << 5) + h + (unsigned char)*s++;
    }
    return h;
}

static inline int vdso_sym_usable(const struct vdso_elf_sym *sym) {
    unsigned char bind = (unsigned char)(sym->st_info >> 4);
    return sym->st_shndx != VDSO_SHN_UNDEF &&
           sym->st_value != 0 &&
           (bind == VDSO_STB_GLOBAL || bind == VDSO_STB_WEAK);
}

/*
 * Walk the initial process stack (argc, argv..., NULL, envp..., NULL, auxv...)
 * and return the value of the requested auxiliary vector entry, or 0 if absent.
 */
static inline unsigned long vdso_getauxval(const unsigned long *sp, unsigned long type) {
    unsigned long argc = sp[0];
    const unsigned long *p = sp + 1 + argc + 1; /* skip argc, argv[], NULL */
    while (*p != 0) {
        p++; /* skip envp[] */
    }
    p++; /* skip NULL terminator of envp[] */
    while (p[0] != VDSO_AT_NULL) {
        if (p[0] == type) {
            return p[1];
        }
        p += 2;
    }
    return 0;
}

static inline const void *vdso_find_ehdr(const unsigned long *sp) {
    return (const void *)vdso_getauxval(sp, VDSO_AT_SYSINFO_EHDR);
}

/*
 * Parse the in-memory vDSO ELF header into `v`.
 * Returns 0 on success, -1 on invalid or incomplete vDSO metadata.
 */
static inline int vdso_init(struct vdso *v, const void *ehdr_ptr) {
    const struct vdso_elf_ehdr *ehdr;
    const unsigned char *base;
    const struct vdso_elf_phdr *ph;
    const struct vdso_elf_dyn *dyn = (const struct vdso_elf_dyn *)0;
    unsigned long dyn_vaddr = 0;
    unsigned long load_vaddr = 0;
    unsigned long syment = 0;
    int found_load = 0;
    int found_dyn = 0;
    unsigned int i;

    v->load_bias = 0;
    v->symtab = (const struct vdso_elf_sym *)0;
    v->strtab = (const char *)0;
    v->hash = (const unsigned int *)0;
    v->gnu_hash = (const unsigned int *)0;

    if (!ehdr_ptr) {
        return -1;
    }

    ehdr = (const struct vdso_elf_ehdr *)ehdr_ptr;
    if (ehdr->e_ident[0] != 0x7f || ehdr->e_ident[1] != 'E' ||
        ehdr->e_ident[2] != 'L'  || ehdr->e_ident[3] != 'F' ||
        ehdr->e_ident[4] != VDSO_ELF_CLASS) {
        return -1;
    }

    if (ehdr->e_phentsize < sizeof(struct vdso_elf_phdr)) {
        return -1;
    }

    base = (const unsigned char *)ehdr_ptr;
    for (i = 0; i < ehdr->e_phnum; i++) {
        ph = (const struct vdso_elf_phdr *)(base + ehdr->e_phoff +
                                            (unsigned long)i * ehdr->e_phentsize);
        if (ph->p_type == VDSO_PT_LOAD && ph->p_offset == 0 && !found_load) {
            load_vaddr = ph->p_vaddr;
            found_load = 1;
        } else if (ph->p_type == VDSO_PT_DYNAMIC && !found_dyn) {
            dyn_vaddr = ph->p_vaddr;
            found_dyn = 1;
        }
    }

    if (!found_load || !found_dyn) {
        return -1;
    }

    v->load_bias = (unsigned long)ehdr_ptr - load_vaddr;
    dyn = (const struct vdso_elf_dyn *)(v->load_bias + dyn_vaddr);

    while (dyn->d_tag != VDSO_DT_NULL) {
        unsigned long tag = (unsigned long)dyn->d_tag;
        if (tag == VDSO_DT_SYMTAB) {
            v->symtab = (const struct vdso_elf_sym *)(v->load_bias + dyn->d_val);
        } else if (tag == VDSO_DT_STRTAB) {
            v->strtab = (const char *)(v->load_bias + dyn->d_val);
        } else if (tag == VDSO_DT_HASH) {
            v->hash = (const unsigned int *)(v->load_bias + dyn->d_val);
        } else if (tag == VDSO_DT_GNU_HASH) {
            v->gnu_hash = (const unsigned int *)(v->load_bias + dyn->d_val);
        } else if (tag == VDSO_DT_SYMENT) {
            syment = dyn->d_val;
        }
        dyn++;
    }

    if (!v->symtab || !v->strtab || (!v->hash && !v->gnu_hash)) {
        return -1;
    }
    if (syment != 0 && syment != sizeof(struct vdso_elf_sym)) {
        return -1;
    }

    return 0;
}

/*
 * Resolve an exported symbol from an initialized `struct vdso`.
 * Uses DT_GNU_HASH when available, falling back to SysV DT_HASH.
 * Returns the symbol's runtime address, or NULL if not found.
 */
static inline void *vdso_sym(const struct vdso *v, const char *name) {
    if (!v || !name || !v->symtab || !v->strtab) {
        return (void *)0;
    }

    if (v->gnu_hash) {
        const unsigned int *gh = v->gnu_hash;
        unsigned int nbuckets = gh[0];
        unsigned int symoffset = gh[1];
        unsigned int bloom_size = gh[2];
        unsigned int bloom_shift = gh[3];
        const unsigned long *bloom = (const unsigned long *)&gh[4];
        const unsigned int *buckets =
            (const unsigned int *)((const unsigned char *)bloom +
                                   (unsigned long)bloom_size * sizeof(unsigned long));
        const unsigned int *chains = &buckets[nbuckets];
        unsigned int h = vdso_gnu_hash(name);
        unsigned int word_bits = (unsigned int)(sizeof(unsigned long) * 8);
        unsigned long word;
        unsigned long mask;
        unsigned int idx;

        if (nbuckets == 0 || bloom_size == 0) {
            return (void *)0;
        }

        word = bloom[(h / word_bits) % bloom_size];
        mask = (1UL << (h % word_bits)) |
               (1UL << ((h >> bloom_shift) % word_bits));
        if ((word & mask) != mask) {
            return (void *)0;
        }

        idx = buckets[h % nbuckets];
        if (idx < symoffset) {
            return (void *)0;
        }

        for (;;) {
            unsigned int ch = chains[idx - symoffset];
            if (((ch ^ h) >> 1) == 0) {
                const struct vdso_elf_sym *sym = &v->symtab[idx];
                if (vdso_sym_usable(sym) &&
                    vdso_streq(v->strtab + sym->st_name, name)) {
                    return (void *)(v->load_bias + sym->st_value);
                }
            }
            if (ch & 1U) {
                break;
            }
            idx++;
        }
        return (void *)0;
    }

    if (v->hash) {
        unsigned int nbuckets = v->hash[0];
        unsigned int nchain = v->hash[1];
        const unsigned int *buckets = &v->hash[2];
        const unsigned int *chains = &buckets[nbuckets];
        unsigned long h = vdso_sysv_hash(name);
        unsigned int idx;

        if (nbuckets == 0) {
            return (void *)0;
        }

        for (idx = buckets[h % nbuckets]; idx != 0 && idx < nchain; idx = chains[idx]) {
            const struct vdso_elf_sym *sym = &v->symtab[idx];
            if (vdso_sym_usable(sym) &&
                vdso_streq(v->strtab + sym->st_name, name)) {
                return (void *)(v->load_bias + sym->st_value);
            }
        }
    }

    return (void *)0;
}

#endif /* UTILITY_VDSO_H */

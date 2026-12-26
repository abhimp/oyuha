#include "std.h"
#include "syscall/syscall.h"

#define ALLOC_ALIGN     16UL
#define PAGE_SIZE       4096UL
#define LARGE_THRESHOLD (64UL * 1024UL)
#define ARENA_SIZE      (128UL * 1024UL)

#define FLAG_FREE       1UL
#define FLAG_LARGE      2UL

/* 32 bytes on LP64, 16 bytes on ILP32 — always a multiple of ALLOC_ALIGN */
struct block_hdr {
    unsigned long     size;  /* total block size including header */
    unsigned long     flags;
    struct block_hdr *next;  /* next free block (address-ordered) */
    struct block_hdr *prev;  /* prev free block (address-ordered) */
};

static struct block_hdr *g_free_head = (struct block_hdr *)0;

static unsigned long align_up(unsigned long n, unsigned long align)
{
    return (n + (align - 1UL)) & ~(align - 1UL);
}

static int mmap_failed(long ret)
{
    /* Linux encodes errno as -4095..-1; valid i386 addresses can be >= 0x80000000 */
    return (unsigned long)ret > (unsigned long)-4096UL;
}

static void *os_mmap(unsigned long len)
{
    long ret = sys_mmap((void *)0, len, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mmap_failed(ret)) {
        return (void *)0;
    }
    return (void *)ret;
}

static void free_list_remove(struct block_hdr *b)
{
    if (b->prev) {
        b->prev->next = b->next;
    } else {
        g_free_head = b->next;
    }
    if (b->next) {
        b->next->prev = b->prev;
    }
    b->next = (struct block_hdr *)0;
    b->prev = (struct block_hdr *)0;
    b->flags &= ~FLAG_FREE;
}

static void free_list_insert_and_coalesce(struct block_hdr *b)
{
    struct block_hdr *prev = (struct block_hdr *)0;
    struct block_hdr *cur = g_free_head;

    b->flags |= FLAG_FREE;

    while (cur && cur < b) {
        prev = cur;
        cur = cur->next;
    }

    b->prev = prev;
    b->next = cur;
    if (prev) {
        prev->next = b;
    } else {
        g_free_head = b;
    }
    if (cur) {
        cur->prev = b;
    }

    /* Coalesce with next block if contiguous (sentinel blocks prevent cross-arena merge) */
    if (cur && ((unsigned char *)b + b->size == (unsigned char *)cur)) {
        b->size += cur->size;
        b->next = cur->next;
        if (cur->next) {
            cur->next->prev = b;
        }
    }

    /* Coalesce with previous block if contiguous */
    if (prev && ((unsigned char *)prev + prev->size == (unsigned char *)b)) {
        prev->size += b->size;
        prev->next = b->next;
        if (b->next) {
            b->next->prev = prev;
        }
    }
}

static struct block_hdr *arena_grow(void)
{
    unsigned char *mem = (unsigned char *)os_mmap(ARENA_SIZE);
    struct block_hdr *blk;
    struct block_hdr *sentinel;

    if (!mem) {
        return (struct block_hdr *)0;
    }

    /* Reserve a non-free sentinel header at the end so adjacent mmap arenas never coalesce */
    blk = (struct block_hdr *)mem;
    blk->size = ARENA_SIZE - sizeof(struct block_hdr);
    blk->flags = 0;
    blk->next = (struct block_hdr *)0;
    blk->prev = (struct block_hdr *)0;

    sentinel = (struct block_hdr *)(mem + blk->size);
    sentinel->size = 0;
    sentinel->flags = 0;
    sentinel->next = (struct block_hdr *)0;
    sentinel->prev = (struct block_hdr *)0;

    free_list_insert_and_coalesce(blk);
    return blk;
}

static struct block_hdr *find_fit(unsigned long total)
{
    struct block_hdr *cur = g_free_head;
    while (cur) {
        if (cur->size >= total) {
            return cur;
        }
        cur = cur->next;
    }
    return (struct block_hdr *)0;
}

void *malloc(unsigned long size)
{
    unsigned long total;
    struct block_hdr *blk;

    if (size == 0) {
        return (void *)0;
    }

    if (size >= LARGE_THRESHOLD) {
        if (size > (~0UL) - sizeof(struct block_hdr) - (PAGE_SIZE - 1UL)) {
            return (void *)0;
        }
        total = align_up(size + sizeof(struct block_hdr), PAGE_SIZE);
        blk = (struct block_hdr *)os_mmap(total);
        if (!blk) {
            return (void *)0;
        }
        blk->size = total;
        blk->flags = FLAG_LARGE;
        blk->next = (struct block_hdr *)0;
        blk->prev = (struct block_hdr *)0;
        return (void *)(blk + 1);
    }

    if (size > (~0UL) - sizeof(struct block_hdr) - (ALLOC_ALIGN - 1UL)) {
        return (void *)0;
    }
    total = align_up(size + sizeof(struct block_hdr), ALLOC_ALIGN);

    blk = find_fit(total);
    if (!blk) {
        if (!arena_grow()) {
            return (void *)0;
        }
        blk = find_fit(total);
        if (!blk) {
            return (void *)0;
        }
    }

    free_list_remove(blk);

    if (blk->size >= total + sizeof(struct block_hdr) + ALLOC_ALIGN) {
        struct block_hdr *rem = (struct block_hdr *)((unsigned char *)blk + total);
        rem->size = blk->size - total;
        rem->flags = 0;
        rem->next = (struct block_hdr *)0;
        rem->prev = (struct block_hdr *)0;
        blk->size = total;
        free_list_insert_and_coalesce(rem);
    }

    return (void *)(blk + 1);
}

void free(void *ptr)
{
    struct block_hdr *blk;

    if (!ptr) {
        return;
    }

    blk = ((struct block_hdr *)ptr) - 1;

    if (blk->flags & FLAG_LARGE) {
        (void)sys_munmap(blk, blk->size);
        return;
    }

    if (blk->flags & FLAG_FREE) {
        return;
    }

    free_list_insert_and_coalesce(blk);
}

void *calloc(unsigned long nmemb, unsigned long size)
{
    unsigned long total;
    unsigned char *p;
    unsigned long i;

    if (nmemb == 0 || size == 0) {
        return (void *)0;
    }
    if (size > (~0UL) / nmemb) {
        return (void *)0;
    }

    total = nmemb * size;
    p = (unsigned char *)malloc(total);
    if (!p) {
        return (void *)0;
    }
    for (i = 0; i < total; i++) {
        p[i] = 0;
    }
    return (void *)p;
}

void *realloc(void *ptr, unsigned long size)
{
    struct block_hdr *blk;
    unsigned long old_payload;
    unsigned long copy_len;
    unsigned char *new_ptr;
    unsigned char *old_ptr;
    unsigned long i;

    if (!ptr) {
        return malloc(size);
    }
    if (size == 0) {
        free(ptr);
        return (void *)0;
    }

    blk = ((struct block_hdr *)ptr) - 1;
    old_payload = blk->size - sizeof(struct block_hdr);
    if (size <= old_payload) {
        return ptr;
    }

    new_ptr = (unsigned char *)malloc(size);
    if (!new_ptr) {
        return (void *)0;
    }

    old_ptr = (unsigned char *)ptr;
    copy_len = old_payload;
    for (i = 0; i < copy_len; i++) {
        new_ptr[i] = old_ptr[i];
    }

    free(ptr);
    return (void *)new_ptr;
}

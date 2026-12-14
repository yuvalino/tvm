#pragma once
#include <stddef.h>
#include <pthread.h>

enum {
    RMEM_PRINT_CB,
    RMEM_OPS, // struct rmem_ops *
    RMEM_ABORT_CB, // void (*)(void): how ABORT ends the caller (default abort())
};

struct rmem_ops {
    void *(*ro_mmap)(void *, size_t, int, int, int, off_t);
    int   (*ro_munmap)(void *, size_t);

    // the arena locks; NULL is pthread_mutex_lock/unlock
    int   (*ro_mutex_lock)(pthread_mutex_t *);
    int   (*ro_mutex_unlock)(pthread_mutex_t *);
};

int rmem_setopt(int opt, void *val);

struct rmem_arena;

struct rmem_arena *rmem_arena_create(void *private);
void               rmem_arena_destroy(struct rmem_arena *ar);

void *rmem_arena_alloc(struct rmem_arena *ar, size_t size);
void  rmem_arena_free(struct rmem_arena *ar, void *ptr);
void *rmem_arena_realloc(struct rmem_arena *ar, void *ptr, size_t size);
void *rmem_arena_memalign(struct rmem_arena *ar, size_t alignment, size_t size);

int rmem_arena_duplicate(struct rmem_arena *dst_ar, struct rmem_arena *src_ar, void (*dup_cb)(void *, void *, void *, size_t), void (*done_cb)(void *), void *arg);

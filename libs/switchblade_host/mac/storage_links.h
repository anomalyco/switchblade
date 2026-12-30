// Sharded open-addressed 64-bit inode set for hard-link deduplication on one device.
#pragma once
#include <os/lock.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { STORAGE_LINK_SHARDS = 64 };
enum { STORAGE_LINK_OOM = -1, STORAGE_LINK_NEW = 0, STORAGE_LINK_DUP = 1 };

typedef struct {
    _Alignas(64) os_unfair_lock lock;
    uint64_t *keys;
    size_t len, cap;
    bool has_zero;
} StorageInodeShard;

typedef struct { StorageInodeShard shards[STORAGE_LINK_SHARDS]; } StorageInodeSet;

static inline uint64_t storage_hash_u64(uint64_t x) {
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

static inline StorageInodeSet *storage_links_create(void) {
    void *mem = NULL;
    if (posix_memalign(&mem, 64, sizeof(StorageInodeSet)) != 0) return NULL;
    memset(mem, 0, sizeof(StorageInodeSet));
    StorageInodeSet *set = mem;
    for (size_t i = 0; i < STORAGE_LINK_SHARDS; i++) set->shards[i].lock = OS_UNFAIR_LOCK_INIT;
    return set;
}

static inline void storage_links_destroy(StorageInodeSet *set) {
    if (!set) return;
    for (size_t i = 0; i < STORAGE_LINK_SHARDS; i++) free(set->shards[i].keys);
    free(set);
}

static inline bool storage_shard_grow(StorageInodeShard *sh) {
    size_t ncap = sh->cap ? sh->cap * 2 : 64;
    if (ncap < sh->cap || ncap > SIZE_MAX / sizeof(uint64_t)) return false;
    uint64_t *nkeys = calloc(ncap, sizeof(uint64_t));
    if (!nkeys) return false;
    size_t mask = ncap - 1;
    for (size_t i = 0; i < sh->cap; i++) {
        uint64_t k = sh->keys[i];
        if (!k) continue;
        size_t slot = (size_t)(storage_hash_u64(k) >> 6) & mask;
        while (nkeys[slot]) slot = (slot + 1) & mask;
        nkeys[slot] = k;
    }
    free(sh->keys);
    sh->keys = nkeys;
    sh->cap = ncap;
    return true;
}

// Probe existing keys before growing so a failed resize at cap - 1 still
// recognizes duplicates, and return STORAGE_LINK_OOM rather than dropping keys.
static inline int storage_links_insert(StorageInodeSet *set, uint64_t ino) {
    if (!set) return STORAGE_LINK_OOM;
    uint64_t h = storage_hash_u64(ino);
    StorageInodeShard *sh = &set->shards[h & (STORAGE_LINK_SHARDS - 1)];
    os_unfair_lock_lock(&sh->lock);
    int res = STORAGE_LINK_NEW;
    if (ino == 0) {
        res = sh->has_zero ? STORAGE_LINK_DUP : STORAGE_LINK_NEW;
        sh->has_zero = true;
    } else {
        size_t slot = 0;
        if (sh->cap) {
            size_t mask = sh->cap - 1;
            slot = (size_t)(h >> 6) & mask;
            while (sh->keys[slot] && sh->keys[slot] != ino) slot = (slot + 1) & mask;
            if (sh->keys[slot] == ino) { os_unfair_lock_unlock(&sh->lock); return STORAGE_LINK_DUP; }
        }
        if ((sh->len + 1) * 10 >= sh->cap * 7) {
            if (storage_shard_grow(sh)) {
                size_t mask = sh->cap - 1;
                slot = (size_t)(h >> 6) & mask;
                while (sh->keys[slot]) slot = (slot + 1) & mask;
            } else if (sh->len + 1 >= sh->cap) {
                os_unfair_lock_unlock(&sh->lock);
                return STORAGE_LINK_OOM;
            }
        }
        sh->keys[slot] = ino;
        sh->len++;
    }
    os_unfair_lock_unlock(&sh->lock);
    return res;
}

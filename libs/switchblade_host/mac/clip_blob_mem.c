// Portable C11 implementation of the bounded in-memory clipboard image cache and its ABI entry
// point `switchblade_mac_clip_blob_op`. Shared by macOS, Linux, and Windows hosts.
#include "clip_blob_mem.h"
#include "switchblade_abi.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
static SRWLOCK g_blob_mu = SRWLOCK_INIT;
static void blob_lock(void) { AcquireSRWLockExclusive(&g_blob_mu); }
static void blob_unlock(void) { ReleaseSRWLockExclusive(&g_blob_mu); }
#else
#include <pthread.h>
static pthread_mutex_t g_blob_mu = PTHREAD_MUTEX_INITIALIZER;
static void blob_lock(void) { pthread_mutex_lock(&g_blob_mu); }
static void blob_unlock(void) { pthread_mutex_unlock(&g_blob_mu); }
#endif

typedef struct {
    char    *path;
    size_t   path_len;
    uint8_t *data;
    size_t   len;
    uint64_t stamp;
} SbClipBlobSlot;

static SbClipBlobSlot g_slots[SB_CLIP_BLOB_MAX_SLOTS];
static size_t         g_total_bytes = 0u;
static uint64_t       g_clock = 0u;
static bool           g_capture = false;

void sb_clip_blob_wipe(void *ptr, size_t len) {
    if (!ptr || len == 0u) return;
#ifdef _WIN32
    SecureZeroMemory(ptr, len);
#else
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) p[i] = 0u;
#endif
}

static bool blob_path_valid(const char *path, size_t path_len) {
    return path != NULL && path_len > 0u && path_len <= SB_CLIP_BLOB_MAX_PATH &&
           memchr(path, '\0', path_len) == NULL;
}

static void blob_free_slot_locked(size_t idx) {
    SbClipBlobSlot *s = &g_slots[idx];
    if (s->data) {
        sb_clip_blob_wipe(s->data, s->len);
        free(s->data);
        if (g_total_bytes >= s->len) g_total_bytes -= s->len;
        else g_total_bytes = 0u;
    }
    free(s->path);
    memset(s, 0, sizeof(*s));
}

static size_t blob_find_locked(const char *path, size_t path_len) {
    for (size_t i = 0u; i < SB_CLIP_BLOB_MAX_SLOTS; i++) {
        if (g_slots[i].data && g_slots[i].path_len == path_len &&
            memcmp(g_slots[i].path, path, path_len) == 0) {
            return i;
        }
    }
    return SB_CLIP_BLOB_MAX_SLOTS;
}

static size_t blob_evict_lru_locked(void) {
    size_t best = SB_CLIP_BLOB_MAX_SLOTS;
    uint64_t best_stamp = UINT64_MAX;
    for (size_t i = 0u; i < SB_CLIP_BLOB_MAX_SLOTS; i++) {
        if (g_slots[i].data && g_slots[i].stamp <= best_stamp) {
            best_stamp = g_slots[i].stamp;
            best = i;
        }
    }
    if (best < SB_CLIP_BLOB_MAX_SLOTS) blob_free_slot_locked(best);
    return best;
}

bool sb_clip_blob_capture_enabled(void) {
    blob_lock();
    bool on = g_capture;
    blob_unlock();
    return on;
}

void sb_clip_blob_set_capture(bool enabled) {
    blob_lock();
    g_capture = enabled;
    blob_unlock();
}

bool sb_clip_blob_is_clip_image_path(const char *path, size_t path_len) {
    static const char kSeg[] = "clip-images";
    const size_t seg_len = sizeof(kSeg) - 1u;
    if (!blob_path_valid(path, path_len) || path_len < seg_len + 2u) return false;
    for (size_t i = 0u; i + seg_len + 1u < path_len; i++) {
        if ((path[i] == '/' || path[i] == '\\') &&
            memcmp(path + i + 1u, kSeg, seg_len) == 0 &&
            (path[i + 1u + seg_len] == '/' || path[i + 1u + seg_len] == '\\')) {
            return true;
        }
    }
    return false;
}

bool sb_clip_blob_put(const char *path, size_t path_len, const uint8_t *data, size_t len) {
    if (!blob_path_valid(path, path_len) || !data || len == 0u || len > SB_CLIP_BLOB_MAX_ITEM_BYTES) {
        return false;
    }
    char *p_copy = (char *)malloc(path_len + 1u);
    uint8_t *d_copy = (uint8_t *)malloc(len);
    if (!p_copy || !d_copy) {
        free(p_copy);
        free(d_copy);
        return false;
    }
    memcpy(p_copy, path, path_len);
    p_copy[path_len] = '\0';
    memcpy(d_copy, data, len);

    blob_lock();
    size_t existing = blob_find_locked(path, path_len);
    if (existing < SB_CLIP_BLOB_MAX_SLOTS) blob_free_slot_locked(existing);
    while (g_total_bytes + len > SB_CLIP_BLOB_MAX_TOTAL) {
        if (blob_evict_lru_locked() == SB_CLIP_BLOB_MAX_SLOTS) break;
    }
    size_t dst = SB_CLIP_BLOB_MAX_SLOTS;
    for (size_t i = 0u; i < SB_CLIP_BLOB_MAX_SLOTS; i++) {
        if (!g_slots[i].data) { dst = i; break; }
    }
    if (dst == SB_CLIP_BLOB_MAX_SLOTS) dst = blob_evict_lru_locked();
    if (dst == SB_CLIP_BLOB_MAX_SLOTS) {
        blob_unlock();
        sb_clip_blob_wipe(d_copy, len);
        free(d_copy);
        free(p_copy);
        return false;
    }
    g_slots[dst].path = p_copy;
    g_slots[dst].path_len = path_len;
    g_slots[dst].data = d_copy;
    g_slots[dst].len = len;
    g_slots[dst].stamp = ++g_clock;
    g_total_bytes += len;
    blob_unlock();
    return true;
}

uint8_t *sb_clip_blob_copy(const char *path, size_t path_len, size_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!blob_path_valid(path, path_len) || !out_len) return NULL;
    blob_lock();
    size_t idx = blob_find_locked(path, path_len);
    if (idx == SB_CLIP_BLOB_MAX_SLOTS) {
        blob_unlock();
        return NULL;
    }
    size_t n = g_slots[idx].len;
    uint8_t *copy = (uint8_t *)malloc(n);
    if (copy) {
        memcpy(copy, g_slots[idx].data, n);
        g_slots[idx].stamp = ++g_clock;
        *out_len = n;
    }
    blob_unlock();
    return copy;
}

bool sb_clip_blob_remove(const char *path, size_t path_len) {
    if (!blob_path_valid(path, path_len)) return false;
    blob_lock();
    size_t idx = blob_find_locked(path, path_len);
    bool found = idx < SB_CLIP_BLOB_MAX_SLOTS;
    if (found) blob_free_slot_locked(idx);
    blob_unlock();
    return found;
}

void sb_clip_blob_clear(void) {
    blob_lock();
    for (size_t i = 0u; i < SB_CLIP_BLOB_MAX_SLOTS; i++) {
        if (g_slots[i].data || g_slots[i].path) blob_free_slot_locked(i);
    }
    g_total_bytes = 0u;
    blob_unlock();
}

int64_t switchblade_mac_clip_blob_op(
    uint64_t op,
    const uint8_t *path, uint64_t path_len,
    const uint8_t *data, uint64_t data_len,
    uint8_t *out, uint64_t out_cap
) {
    switch (op) {
        case SWITCHBLADE_BLOB_OP_SET_CAPTURE:
            sb_clip_blob_set_capture(data_len != 0u);
            return 1;
        case SWITCHBLADE_BLOB_OP_PUT:
            return sb_clip_blob_put((const char *)path, (size_t)path_len, data, (size_t)data_len) ? 1 : -1;
        case SWITCHBLADE_BLOB_OP_GET: {
            if (!blob_path_valid((const char *)path, (size_t)path_len)) return -1;
            blob_lock();
            size_t idx = blob_find_locked((const char *)path, (size_t)path_len);
            if (idx == SB_CLIP_BLOB_MAX_SLOTS) {
                blob_unlock();
                return 0;
            }
            size_t n = g_slots[idx].len;
            if (out_cap == 0u) {
                blob_unlock();
                return (int64_t)n;
            }
            if (!out || out_cap < (uint64_t)n) {
                blob_unlock();
                return -2;
            }
            memcpy(out, g_slots[idx].data, n);
            g_slots[idx].stamp = ++g_clock;
            blob_unlock();
            return (int64_t)n;
        }
        case SWITCHBLADE_BLOB_OP_REMOVE:
            return sb_clip_blob_remove((const char *)path, (size_t)path_len) ? 1 : 0;
        case SWITCHBLADE_BLOB_OP_CLEAR:
            sb_clip_blob_clear();
            return 1;
        default:
            return -1;
    }
}
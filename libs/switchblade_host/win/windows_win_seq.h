// Per-window monotonic sequence tracker for Windows frame placement (windows_win.c).
// No Win32 headers, so tests/windows_win_seq_test.c can compile and run on any host.
// Callers synchronize all accesses with an external lock (g_wm_frame_lock in windows_win.c).
#pragma once

#include <stddef.h>
#include <stdint.h>

#define WM_SEQ_SLOTS 32u

typedef struct {
    uint64_t key;
    uint64_t seq;
} WmSeqSlot;

typedef struct {
    uint64_t  next_seq;
    WmSeqSlot slots[WM_SEQ_SLOTS];
} WmSeqTable;

// Assign a fresh, strictly non-zero sequence number for `key`, superseding any older in-flight
// command for the same window. Reuses an empty slot, or evicts the oldest entry when full so an
// evicted worker fails closed instead of overwriting newer state.
static inline uint64_t wm_seq_next(WmSeqTable *t, uint64_t key) {
    if (!t || key == 0u) return 0u;
    uint64_t seq = ++t->next_seq;
    if (seq == 0u) seq = ++t->next_seq;
    size_t empty = WM_SEQ_SLOTS;
    size_t oldest = 0u;
    for (size_t i = 0u; i < WM_SEQ_SLOTS; i++) {
        if (t->slots[i].key == key) {
            t->slots[i].seq = seq;
            return seq;
        }
        if (t->slots[i].key == 0u) {
            if (empty == WM_SEQ_SLOTS) empty = i;
        } else if (t->slots[oldest].key == 0u || t->slots[i].seq < t->slots[oldest].seq) {
            oldest = i;
        }
    }
    size_t dst = empty < WM_SEQ_SLOTS ? empty : oldest;
    t->slots[dst].key = key;
    t->slots[dst].seq = seq;
    return seq;
}

// True only while `seq` is still the latest active command registered for `key`.
static inline int wm_seq_is_current(const WmSeqTable *t, uint64_t key, uint64_t seq) {
    if (!t || key == 0u || seq == 0u) return 0;
    for (size_t i = 0u; i < WM_SEQ_SLOTS; i++) {
        if (t->slots[i].key == key) return t->slots[i].seq == seq ? 1 : 0;
    }
    return 0;
}

// Clear `key`'s slot once `seq` finishes, leaving a newer command's slot intact. Because
// `next_seq` never resets and missing slots fail closed, any older worker still sees itself stale.
static inline void wm_seq_release(WmSeqTable *t, uint64_t key, uint64_t seq) {
    if (!t || key == 0u || seq == 0u) return;
    for (size_t i = 0u; i < WM_SEQ_SLOTS; i++) {
        if (t->slots[i].key == key) {
            if (t->slots[i].seq == seq) {
                t->slots[i].key = 0u;
                t->slots[i].seq = 0u;
            }
            return;
        }
    }
}

// Monotonic sequence helpers for the WINS_V1 snapshot slot (windows_win.c).
// Callers synchronize `latest_seq` with an external lock (g_wins_lock in windows_win.c).
#define WM_SCAN_SEQ_TAG_MAX 0x7FFFFFFFuLL

static inline uint64_t wm_scan_seq_next(uint64_t *latest_seq) {
    if (!latest_seq) return 0u;
    uint64_t seq = ++(*latest_seq);
    if (seq == 0u) seq = ++(*latest_seq);
    return seq;
}

static inline int wm_scan_seq_is_current(uint64_t latest_seq, uint64_t seq) {
    return (seq != 0u && seq == latest_seq) ? 1 : 0;
}

// Map a non-zero 64-bit scan sequence into a positive int32_t HostEvent.b tag (1..=INT32_MAX)
// without returning 0 (reserved for rejected/unsupported requests) or a negative value.
static inline int32_t wm_scan_seq_tag(uint64_t seq) {
    if (seq == 0u) return 0;
    return (int32_t)(((seq - 1u) % WM_SCAN_SEQ_TAG_MAX) + 1u);
}

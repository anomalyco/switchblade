// clang -std=c23 -O2 -Wall -Wextra -Werror tests/windows_win_seq_test.c -o .build/windows_win_seq_test
// Pure unit tests for per-window frame placement sequencing (issue #680).
// No Win32, desktop or live windows.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../libs/switchblade_host/win/windows_win_seq.h"

static void test_delayed_restore_superseded_by_direct_snap(void) {
    WmSeqTable t = { 0 };
    const uint64_t hwnd = 0x10042u;
    int32_t last_x = -1;

    // Left Half on a maximized window launches a restore worker with seq1, then pauses after restore.
    uint64_t seq_left = wm_seq_next(&t, hwnd);
    assert(seq_left != 0u);
    assert(wm_seq_is_current(&t, hwnd, seq_left));

    // Right Half arrives on the UI thread once restored, posts directly, and releases its slot.
    uint64_t seq_right = wm_seq_next(&t, hwnd);
    assert(seq_right > seq_left);
    assert(wm_seq_is_current(&t, hwnd, seq_right));
    last_x = 960;
    wm_seq_release(&t, hwnd, seq_right);

    // Delayed Left Half worker resumes and must not overwrite Right Half.
    assert(!wm_seq_is_current(&t, hwnd, seq_left));
    if (wm_seq_is_current(&t, hwnd, seq_left)) last_x = 0;
    wm_seq_release(&t, hwnd, seq_left);
    assert(last_x == 960);

    // Reverse order: Right Half delayed, Left Half wins.
    uint64_t seq_r2 = wm_seq_next(&t, hwnd);
    uint64_t seq_l2 = wm_seq_next(&t, hwnd);
    assert(seq_l2 > seq_r2);
    last_x = 0;
    wm_seq_release(&t, hwnd, seq_l2);
    assert(!wm_seq_is_current(&t, hwnd, seq_r2));
    assert(last_x == 0);
}

static void test_two_overlapping_restore_workers(void) {
    WmSeqTable t = { 0 };
    const uint64_t hwnd = 0x20010u;

    uint64_t s1 = wm_seq_next(&t, hwnd);
    uint64_t s2 = wm_seq_next(&t, hwnd);
    assert(!wm_seq_is_current(&t, hwnd, s1));
    assert(wm_seq_is_current(&t, hwnd, s2));

    // Stale worker releasing its token must not clear the newer worker's slot.
    wm_seq_release(&t, hwnd, s1);
    assert(wm_seq_is_current(&t, hwnd, s2));

    // Newer worker completes and clears its slot; a third command gets a fresh token.
    wm_seq_release(&t, hwnd, s2);
    assert(!wm_seq_is_current(&t, hwnd, s2));
    uint64_t s3 = wm_seq_next(&t, hwnd);
    assert(s3 > s2 && wm_seq_is_current(&t, hwnd, s3));
    assert(!wm_seq_is_current(&t, hwnd, s1));
}

static void test_single_restore_and_distinct_windows(void) {
    WmSeqTable t = { 0 };
    const uint64_t w1 = 0x1111u;
    const uint64_t w2 = 0x2222u;

    uint64_t s1 = wm_seq_next(&t, w1);
    // Many completed direct snaps on other windows must not evict w1's in-flight worker.
    for (uint64_t i = 0u; i < WM_SEQ_SLOTS * 4u; i++) {
        uint64_t other = 0x10000u + i;
        uint64_t so = wm_seq_next(&t, other);
        assert(wm_seq_is_current(&t, other, so));
        wm_seq_release(&t, other, so);
    }
    uint64_t s2 = wm_seq_next(&t, w2);
    assert(wm_seq_is_current(&t, w1, s1));
    assert(wm_seq_is_current(&t, w2, s2));

    wm_seq_release(&t, w1, s1);
    assert(!wm_seq_is_current(&t, w1, s1));
    assert(wm_seq_is_current(&t, w2, s2));
}

static void test_full_table_evicts_oldest_and_fails_closed(void) {
    WmSeqTable t = { 0 };
    uint64_t seqs[WM_SEQ_SLOTS];
    for (size_t i = 0u; i < WM_SEQ_SLOTS; i++) {
        seqs[i] = wm_seq_next(&t, 0x3000u + (uint64_t)i);
    }
    // Refresh the first window so slot 1 (0x3001) becomes the oldest.
    seqs[0] = wm_seq_next(&t, 0x3000u);

    uint64_t extra = wm_seq_next(&t, 0x9999u);
    assert(wm_seq_is_current(&t, 0x9999u, extra));
    assert(wm_seq_is_current(&t, 0x3000u, seqs[0]));
    assert(!wm_seq_is_current(&t, 0x3001u, seqs[1]));
    for (size_t i = 2u; i < WM_SEQ_SLOTS; i++) {
        assert(wm_seq_is_current(&t, 0x3000u + (uint64_t)i, seqs[i]));
    }
}

static void test_invalid_inputs_and_wrap(void) {
    WmSeqTable t = { 0 };
    assert(wm_seq_next(NULL, 1u) == 0u);
    assert(wm_seq_next(&t, 0u) == 0u);
    assert(!wm_seq_is_current(NULL, 1u, 1u));
    assert(!wm_seq_is_current(&t, 0u, 1u));
    assert(!wm_seq_is_current(&t, 1u, 0u));
    wm_seq_release(NULL, 1u, 1u);
    wm_seq_release(&t, 0u, 1u);
    wm_seq_release(&t, 1u, 0u);

    t.next_seq = UINT64_MAX;
    uint64_t s = wm_seq_next(&t, 0x42u);
    assert(s == 1u && wm_seq_is_current(&t, 0x42u, s));
}

static void test_scan_seq_supersedes_and_wraps(void) {
    uint64_t latest = 0u;
    assert(wm_scan_seq_next(NULL) == 0u);
    assert(!wm_scan_seq_is_current(0u, 0u));
    assert(!wm_scan_seq_is_current(1u, 0u));
    assert(wm_scan_seq_tag(0u) == 0);

    // Overlapping scans: s2 supersedes s1 whether s1 completes before or after s2 stores.
    const char *slot = "init";
    uint64_t s1 = wm_scan_seq_next(&latest);
    assert(s1 == 1u && wm_scan_seq_is_current(latest, s1));
    uint64_t s2 = wm_scan_seq_next(&latest);
    assert(s2 == 2u && !wm_scan_seq_is_current(latest, s1) && wm_scan_seq_is_current(latest, s2));
    if (wm_scan_seq_is_current(latest, s1)) slot = "stale_before";
    assert(slot[0] == 'i');
    if (wm_scan_seq_is_current(latest, s2)) slot = "fresh_s2";
    if (wm_scan_seq_is_current(latest, s1)) slot = "stale_after";
    assert(slot[0] == 'f');

    // A later Close/Quit mutation snapshot supersedes an in-flight request.
    uint64_t s3 = wm_scan_seq_next(&latest);
    assert(s3 == 3u && !wm_scan_seq_is_current(latest, s2) && wm_scan_seq_is_current(latest, s3));

    // Positive int32_t tag mapping wraps across INT32_MAX without returning 0 or negative values.
    assert(wm_scan_seq_tag(1u) == 1);
    assert(wm_scan_seq_tag(2u) == 2);
    assert(wm_scan_seq_tag(WM_SCAN_SEQ_TAG_MAX) == INT32_MAX);
    assert(wm_scan_seq_tag(WM_SCAN_SEQ_TAG_MAX + 1u) == 1);
    assert(wm_scan_seq_tag(WM_SCAN_SEQ_TAG_MAX + 2u) == 2);
    assert(wm_scan_seq_tag(2uLL * WM_SCAN_SEQ_TAG_MAX) == INT32_MAX);
    assert(wm_scan_seq_tag(2uLL * WM_SCAN_SEQ_TAG_MAX + 1u) == 1);

    latest = UINT64_MAX;
    uint64_t wrapped = wm_scan_seq_next(&latest);
    assert(wrapped == 1u && wm_scan_seq_is_current(latest, wrapped));
}

int main(void) {
    test_delayed_restore_superseded_by_direct_snap();
    test_two_overlapping_restore_workers();
    test_single_restore_and_distinct_windows();
    test_full_table_evicts_oldest_and_fails_closed();
    test_invalid_inputs_and_wrap();
    test_scan_seq_supersedes_and_wraps();
    printf("windows_win_seq_test: ok\n");
    return 0;
}

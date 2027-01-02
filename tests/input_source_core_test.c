// clang -std=c11 -O2 -Wall -Wextra -Werror tests/input_source_core_test.c -o input_source_core_test
// Portable unit tests for the macOS preferred keyboard layout session state machine and
// buffered summon-key replay safety filter (#430).
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../libs/switchblade_host/mac/input_source_core.h"

static void test_pref_and_id_validation(void) {
    assert(sb_input_source_pref_is_keep(NULL));
    assert(sb_input_source_pref_is_keep(""));
    assert(sb_input_source_pref_is_keep("keep"));
    assert(!sb_input_source_pref_is_keep("latin"));
    assert(!sb_input_source_pref_is_keep("com.apple.keylayout.ABC"));

    assert(sb_input_source_pref_is_latin("latin"));
    assert(!sb_input_source_pref_is_latin("keep"));
    assert(!sb_input_source_pref_is_latin(NULL));

    const char *ok = "com.apple.keylayout.ABC";
    assert(sb_input_source_id_valid((const uint8_t *)ok, strlen(ok)));
    assert(!sb_input_source_id_valid(NULL, 0));
    assert(!sb_input_source_id_valid((const uint8_t *)"", 0));
    assert(!sb_input_source_id_valid((const uint8_t *)" abc", 4));
    assert(!sb_input_source_id_valid((const uint8_t *)"abc ", 4));
    assert(!sb_input_source_id_valid((const uint8_t *)"a\tb", 3));
    assert(!sb_input_source_id_valid((const uint8_t *)"a\nb", 3));
    assert(!sb_input_source_id_valid((const uint8_t *)"a\x7f" "b", 3));
    assert(!sb_input_source_id_valid((const uint8_t *)"a\0b", 3));

    uint8_t long_id[SB_INPUT_SOURCE_ID_MAX];
    memset(long_id, 'a', sizeof(long_id));
    assert(sb_input_source_id_valid(long_id, SB_INPUT_SOURCE_ID_MAX - 1u));
    assert(!sb_input_source_id_valid(long_id, SB_INPUT_SOURCE_ID_MAX));
}

static void test_two_phase_prepare_commit_restore(void) {
    const char *ru = "com.apple.keylayout.Russian";
    const char *abc = "com.apple.keylayout.ABC";
    const char *de = "com.apple.keylayout.German";
    const int32_t app_a = 100;
    const int32_t app_b = 200;
    const int32_t self_pid = 999;
    SbInputSourceSession s;
    sb_input_source_reset(&s);
    char pref[SB_INPUT_SOURCE_ID_MAX];
    char out[SB_INPUT_SOURCE_ID_MAX];
    bool want_replay = false;
    bool still_active = false;

    // Idle restore, cancel_pending, and commit are no-ops.
    assert(!sb_input_source_is_pending(&s));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_NOOP);
    assert(!sb_input_source_cancel_pending(&s, &still_active) && !still_active);
    assert(!sb_input_source_take_restore(&s, ru, app_a, self_pid, out));
    assert(out[0] == '\0');

    // `keep`, empty, and overlong IDs cannot prepare.
    assert(!sb_input_source_prepare(&s, "keep", ru, app_a));
    assert(!sb_input_source_prepare(&s, "", ru, app_a));
    assert(!sb_input_source_prepare(&s, "latin", "", app_a));
    assert(!sb_input_source_prepare(&s, "latin", NULL, app_a));
    char huge[SB_INPUT_SOURCE_ID_MAX + 4u];
    memset(huge, 'x', sizeof(huge) - 1u);
    huge[sizeof(huge) - 1u] = '\0';
    assert(!sb_input_source_prepare(&s, huge, ru, app_a));
    assert(!sb_input_source_prepare(&s, "latin", huge, app_a));
    assert(s.phase == SB_IS_IDLE);

    // Prepare holds off synchronous NSWindowDidBecomeKeyNotification (from_show_return == false)
    // until host_set_visible(1) finishes firstResponder + inputContext activation.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(s.phase == SB_IS_PREPARED && sb_input_source_is_pending(&s) && s.origin_pid == app_a);
    assert(!sb_input_source_prepare(&s, de, de, app_b));
    assert(sb_input_source_begin_commit(&s, false, true, pref) == SB_IS_STEP_WAIT);
    assert(s.phase == SB_IS_PREPARED);
    assert(!sb_input_source_should_switch(&s, ru, abc));

    // Show returned before panel became key -> AWAITING_KEY; later key notification runs commit.
    assert(sb_input_source_begin_commit(&s, true, false, pref) == SB_IS_STEP_WAIT);
    assert(s.phase == SB_IS_AWAITING_KEY && sb_input_source_is_pending(&s));
    assert(sb_input_source_begin_commit(&s, false, false, pref) == SB_IS_STEP_WAIT);
    assert(sb_input_source_begin_commit(&s, false, true, pref) == SB_IS_STEP_RUN);
    assert(strcmp(pref, "latin") == 0);

    // Failed select does not arm restore or replay translation.
    assert(sb_input_source_should_switch(&s, ru, abc));
    assert(!sb_input_source_finish_commit(&s, ru, abc, true, false, &want_replay));
    assert(!want_replay && s.phase == SB_IS_IDLE && s.origin_pid == 0);
    assert(!sb_input_source_take_restore(&s, abc, app_a, self_pid, out));

    // Successful switch: PREPARED -> RUN -> ACTIVE; duplicate prepare/commit ignored; restores ru.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, &want_replay));
    assert(want_replay && s.phase == SB_IS_ACTIVE && !sb_input_source_is_pending(&s));
    assert(!sb_input_source_prepare(&s, "latin", de, app_b));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_NOOP);
    // cancel_pending must leave an already-ACTIVE session untouched so early Cmd+K keeps it.
    assert(!sb_input_source_cancel_pending(&s, &still_active) && still_active);
    assert(s.phase == SB_IS_ACTIVE && s.origin_pid == app_a);
    assert(sb_input_source_take_restore(&s, abc, app_a, self_pid, out));
    assert(strcmp(out, ru) == 0 && s.phase == SB_IS_IDLE && s.origin_pid == 0);
    assert(!sb_input_source_take_restore(&s, abc, app_a, self_pid, out));

    // Per-document input source: macOS moved ru -> de on activation, we switch de -> abc;
    // restore returns to the pre-show source (ru), not de.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_should_switch(&s, de, abc));
    assert(sb_input_source_finish_commit(&s, de, abc, true, true, &want_replay));
    assert(want_replay && s.phase == SB_IS_ACTIVE);
    assert(sb_input_source_take_restore(&s, abc, app_a, self_pid, out));
    assert(strcmp(out, ru) == 0);

    // Per-document input source: macOS already moved ru -> abc on activation. No TISSelect needed,
    // no forced restore on close (macOS owns the switch), yet buffered pre-show keys still replay as abc.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(!sb_input_source_should_switch(&s, abc, abc));
    assert(!sb_input_source_finish_commit(&s, abc, abc, false, false, &want_replay));
    assert(want_replay && s.phase == SB_IS_IDLE);

    // Per-document input source: pre-show was abc, macOS switched panel to ru, we switch back to abc;
    // no restore owed because previous == target, yet replay uses abc.
    assert(sb_input_source_prepare(&s, "latin", abc, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_should_switch(&s, ru, abc));
    assert(!sb_input_source_finish_commit(&s, ru, abc, true, true, &want_replay));
    assert(want_replay && s.phase == SB_IS_IDLE);

    // Already on target before and after show: no switch, no replay rewrite, no restore.
    assert(sb_input_source_prepare(&s, "latin", abc, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(!sb_input_source_finish_commit(&s, abc, abc, false, false, &want_replay));
    assert(!want_replay && s.phase == SB_IS_IDLE);

    // Cancelling while PREPARED or AWAITING_KEY resets without restoring.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_cancel_pending(&s, &still_active) && !still_active);
    assert(s.phase == SB_IS_IDLE && s.origin_pid == 0);
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, false, pref) == SB_IS_STEP_WAIT);
    assert(sb_input_source_cancel_pending(&s, &still_active) && !still_active);
    assert(s.phase == SB_IS_IDLE);
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(!sb_input_source_take_restore(&s, ru, app_a, self_pid, out));
    assert(s.phase == SB_IS_IDLE && out[0] == '\0');
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, false, pref) == SB_IS_STEP_WAIT);
    assert(!sb_input_source_take_restore(&s, ru, app_a, self_pid, out));
    assert(s.phase == SB_IS_IDLE);

    // Manual layout change while open (to a third layout or back to original) is preserved.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    assert(!sb_input_source_take_restore(&s, de, app_a, self_pid, out));
    assert(out[0] == '\0' && s.phase == SB_IS_IDLE);

    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    assert(!sb_input_source_take_restore(&s, ru, app_a, self_pid, out));
    assert(s.phase == SB_IS_IDLE);

    // Unreadable current source clears the session without restoring blindly.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    assert(!sb_input_source_take_restore(&s, NULL, app_a, self_pid, out));
    assert(s.phase == SB_IS_IDLE);

    // Missing target resets cleanly.
    assert(sb_input_source_prepare(&s, "com.apple.keylayout.Missing", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(!sb_input_source_finish_commit(&s, ru, NULL, false, false, &want_replay));
    assert(!want_replay && s.phase == SB_IS_IDLE);
}

static void test_origin_app_restore_guard(void) {
    const char *ru = "com.apple.keylayout.Russian";
    const char *abc = "com.apple.keylayout.ABC";
    const int32_t app_a = 100;
    const int32_t app_b = 200;
    const int32_t self_pid = 999;
    SbInputSourceSession s;
    sb_input_source_reset(&s);
    char pref[SB_INPUT_SOURCE_ID_MAX];
    char out[SB_INPUT_SOURCE_ID_MAX];

    // Idle external activation is ignored.
    sb_input_source_on_external_app(&s, app_b, self_pid);
    assert(!s.displaced);

    // Click-away to app B (even when app B also uses abc) skips restore and resets.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    assert(!sb_input_source_can_restore_to(&s, app_b, self_pid));
    assert(!sb_input_source_take_restore(&s, abc, app_b, self_pid, out));
    assert(out[0] == '\0' && s.phase == SB_IS_IDLE && !s.displaced);

    // Switchblade itself frontmost (e.g. activated panel or modal) still restores when undisplaced;
    // re-activating app A or self does not displace.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    sb_input_source_on_external_app(&s, app_a, self_pid);
    sb_input_source_on_external_app(&s, self_pid, self_pid);
    assert(!s.displaced && sb_input_source_can_restore_to(&s, self_pid, self_pid));
    assert(sb_input_source_take_restore(&s, abc, self_pid, self_pid, out));
    assert(strcmp(out, ru) == 0);

    // App B activation notification blocks restore even if front_pid lags at app A or is self.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    sb_input_source_on_external_app(&s, app_b, self_pid);
    assert(s.displaced);
    assert(!sb_input_source_can_restore_to(&s, app_a, self_pid));
    assert(!sb_input_source_can_restore_to(&s, self_pid, self_pid));
    assert(!sb_input_source_take_restore(&s, abc, app_a, self_pid, out));
    assert(out[0] == '\0' && s.phase == SB_IS_IDLE && !s.displaced);

    // Disallowed target (loginwindow -> -1) and unreadable front_pid (0) skip restore for known origin.
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    assert(!sb_input_source_take_restore(&s, abc, -1, self_pid, out));
    assert(sb_input_source_prepare(&s, "latin", ru, app_a));
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    assert(!sb_input_source_take_restore(&s, abc, 0, self_pid, out));

    // Unknown origin (0 or negative clamped to 0) refuses external app B, allows self or 0.
    assert(sb_input_source_prepare(&s, "latin", ru, -5));
    assert(s.origin_pid == 0);
    assert(sb_input_source_begin_commit(&s, true, true, pref) == SB_IS_STEP_RUN);
    assert(sb_input_source_finish_commit(&s, ru, abc, true, true, NULL));
    assert(!sb_input_source_can_restore_to(&s, app_b, self_pid));
    assert(sb_input_source_can_restore_to(&s, self_pid, self_pid));
    assert(sb_input_source_can_restore_to(&s, 0, self_pid));
    assert(!sb_input_source_take_restore(&s, abc, app_b, self_pid, out));
}

static void test_replay_safety_filter(void) {
    const uint16_t t_ch[1] = { 't' };
    const uint16_t e_ch[1] = { 'e' };
    const uint16_t ctrl[1] = { 0x000Du };
    const uint16_t del[1] = { 0x007Fu };
    const uint16_t c1[1] = { 0x0085u };
    const uint16_t pua[1] = { 0xF700u };
    const uint16_t lone_hi[1] = { 0xD800u };
    const uint16_t lone_lo[1] = { 0xDC00u };
    const uint16_t pair[2] = { 0xD83Du, 0xDE00u };
    const uint16_t two_bmp[2] = { 'a', 'b' };

    assert(sb_input_source_utf16_printable(t_ch, 1u));
    assert(sb_input_source_utf16_printable(pair, 2u));
    assert(!sb_input_source_utf16_printable(NULL, 0u));
    assert(!sb_input_source_utf16_printable(ctrl, 1u));
    assert(!sb_input_source_utf16_printable(del, 1u));
    assert(!sb_input_source_utf16_printable(c1, 1u));
    assert(!sb_input_source_utf16_printable(pua, 1u));
    assert(!sb_input_source_utf16_printable(lone_hi, 1u));
    assert(!sb_input_source_utf16_printable(lone_lo, 1u));

    assert(sb_input_source_raw_ok(NULL, 0u));
    assert(sb_input_source_raw_ok(t_ch, 1u));
    assert(sb_input_source_raw_ok(pair, 2u));
    assert(!sb_input_source_raw_ok(two_bmp, 2u));
    assert(!sb_input_source_raw_ok(ctrl, 1u));
    assert(!sb_input_source_raw_ok(pua, 1u));

    bool in_dead = false;
    SbReplayKeyCheck base = {
        .is_key_down = true,
        .is_layout = true,
        .mods_safe = true,
        .is_input_source_key = false,
        .raw_ok = true,
        .keycode = 17u,
        .dead_state = 0u,
        .units = t_ch,
        .unit_len = 1u,
    };
    assert(sb_input_source_replay_accept(&base, &in_dead) && !in_dead);

    // KeyUp, IME (non-layout), unsafe modifiers, input-source keys, high keycode, and bad raw rejected.
    SbReplayKeyCheck c = base; c.is_key_down = false;
    assert(!sb_input_source_replay_accept(&c, &in_dead));
    c = base; c.is_layout = false;
    assert(!sb_input_source_replay_accept(&c, &in_dead));
    c = base; c.mods_safe = false;
    assert(!sb_input_source_replay_accept(&c, &in_dead));
    c = base; c.is_input_source_key = true;
    assert(!sb_input_source_replay_accept(&c, &in_dead));
    c = base; c.keycode = 128u;
    assert(!sb_input_source_replay_accept(&c, &in_dead));
    c = base; c.raw_ok = false;
    assert(!sb_input_source_replay_accept(&c, &in_dead));
    c = base; c.units = ctrl;
    assert(!sb_input_source_replay_accept(&c, &in_dead));

    // Dead key and its following completing keyDown are both preserved untouched; the key after resumes.
    SbReplayKeyCheck dead = base;
    dead.dead_state = 1u;
    dead.units = NULL;
    dead.unit_len = 0u;
    assert(!sb_input_source_replay_accept(&dead, &in_dead) && in_dead);
    SbReplayKeyCheck up = base; up.is_key_down = false;
    assert(!sb_input_source_replay_accept(&up, &in_dead) && in_dead);
    SbReplayKeyCheck follow = base; follow.units = e_ch;
    assert(!sb_input_source_replay_accept(&follow, &in_dead) && !in_dead);
    assert(sb_input_source_replay_accept(&base, &in_dead) && !in_dead);

    // Control/modifier key interrupts a pending dead-key sequence without swallowing the next printable.
    assert(!sb_input_source_replay_accept(&dead, &in_dead) && in_dead);
    c = base; c.mods_safe = false;
    assert(!sb_input_source_replay_accept(&c, &in_dead) && !in_dead);
    assert(sb_input_source_replay_accept(&base, &in_dead));
}

static void test_append_tsv(void) {
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    size_t pos = 0u;
    pos = sb_input_source_append_tsv(buf, sizeof(buf), pos, "com.apple.ABC", "ABC\tLayout\n1");
    const char *want = "com.apple.ABC\tABC Layout 1\n";
    assert(pos == strlen(want));
    assert(memcmp(buf, want, pos) == 0);

    assert(sb_input_source_append_tsv(buf, sizeof(buf), pos, "bad\tid", "X") == pos);
    assert(sb_input_source_append_tsv(buf, sizeof(buf), pos, "com.apple.US", "") == pos);

    size_t after = sb_input_source_append_tsv(
        buf, sizeof(buf), pos, "com.apple.keylayout.VeryLongIdentifier", "Very Long Name"
    );
    assert(after == pos);
    assert(memcmp(buf, want, pos) == 0);
}

int main(void) {
    test_pref_and_id_validation();
    test_two_phase_prepare_commit_restore();
    test_origin_app_restore_guard();
    test_replay_safety_filter();
    test_append_tsv();
    printf("input_source_core_test: ok\n");
    return 0;
}

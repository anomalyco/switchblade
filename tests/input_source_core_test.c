// clang -std=c11 -O2 -Wall -Wextra -Werror tests/input_source_core_test.c -o input_source_core_test
// Portable unit tests for the macOS preferred keyboard layout session state machine (#430).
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

static void test_switch_and_restore(void) {
    const char *ru = "com.apple.keylayout.Russian";
    const char *abc = "com.apple.keylayout.ABC";
    const char *de = "com.apple.keylayout.German";
    SbInputSourceSession s;
    sb_input_source_reset(&s);
    char out[SB_INPUT_SOURCE_ID_MAX];

    // Idle restore is a no-op.
    assert(!sb_input_source_take_restore(&s, ru, out));
    assert(out[0] == '\0');

    // Same source or missing IDs do not switch.
    assert(!sb_input_source_should_switch(&s, abc, abc));
    assert(!sb_input_source_should_switch(&s, "", abc));
    assert(!sb_input_source_should_switch(&s, ru, ""));
    assert(!sb_input_source_should_switch(&s, NULL, abc));
    assert(!sb_input_source_should_switch(&s, ru, NULL));

    // Failed select does not arm restore.
    assert(sb_input_source_should_switch(&s, ru, abc));
    assert(!sb_input_source_record_switch(&s, ru, abc, false));
    assert(!s.active);
    assert(!sb_input_source_take_restore(&s, abc, out));

    // Successful switch restores previous when selected source is still active.
    assert(sb_input_source_record_switch(&s, ru, abc, true));
    assert(s.active);
    // Repeated show while active must not overwrite `previous` or switch again.
    assert(!sb_input_source_should_switch(&s, de, abc));
    assert(!sb_input_source_record_switch(&s, de, abc, true));
    assert(sb_input_source_take_restore(&s, abc, out));
    assert(strcmp(out, ru) == 0);
    assert(!s.active);
    // Second restore is a no-op.
    assert(!sb_input_source_take_restore(&s, abc, out));

    // Manual layout change while open (to a third layout) is preserved.
    assert(sb_input_source_record_switch(&s, ru, abc, true));
    assert(!sb_input_source_take_restore(&s, de, out));
    assert(out[0] == '\0' && !s.active);

    // Manual switch back to the original layout is also a no-op (no redundant select).
    assert(sb_input_source_record_switch(&s, ru, abc, true));
    assert(!sb_input_source_take_restore(&s, ru, out));
    assert(!s.active);

    // Unreadable current source clears the session without restoring blindly.
    assert(sb_input_source_record_switch(&s, ru, abc, true));
    assert(!sb_input_source_take_restore(&s, NULL, out));
    assert(!s.active);

    // Overlong IDs are rejected cleanly.
    char huge[SB_INPUT_SOURCE_ID_MAX + 4u];
    memset(huge, 'x', sizeof(huge) - 1u);
    huge[sizeof(huge) - 1u] = '\0';
    assert(!sb_input_source_should_switch(&s, huge, abc));
    assert(!sb_input_source_should_switch(&s, ru, huge));
    assert(!sb_input_source_record_switch(&s, huge, abc, true));
    assert(!sb_input_source_record_switch(&s, ru, huge, true));
    assert(!s.active);
}

static void test_append_tsv(void) {
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    size_t pos = 0u;
    pos = sb_input_source_append_tsv(buf, sizeof(buf), pos, "com.apple.ABC", "ABC\tLayout\n1");
    const char *want = "com.apple.ABC\tABC Layout 1\n";
    assert(pos == strlen(want));
    assert(memcmp(buf, want, pos) == 0);

    // Invalid ID or empty name skipped.
    assert(sb_input_source_append_tsv(buf, sizeof(buf), pos, "bad\tid", "X") == pos);
    assert(sb_input_source_append_tsv(buf, sizeof(buf), pos, "com.apple.US", "") == pos);

    // Row that would overflow is dropped whole (no partial line).
    size_t after = sb_input_source_append_tsv(
        buf, sizeof(buf), pos, "com.apple.keylayout.VeryLongIdentifier", "Very Long Name"
    );
    assert(after == pos);
    assert(memcmp(buf, want, pos) == 0);
}

int main(void) {
    test_pref_and_id_validation();
    test_switch_and_restore();
    test_append_tsv();
    printf("input_source_core_test: ok\n");
    return 0;
}

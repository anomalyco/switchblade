// Pure platform-free state machine, replay-key safety filter, and TSV formatting for macOS
// preferred keyboard layout on summon (#430). Used by input_source_mac.m; tested standalone on
// Linux and macOS.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SB_INPUT_SOURCE_ID_MAX 256u
#define SB_INPUT_SOURCE_REPLAY_MAX_UNITS 8u

typedef enum {
    SB_IS_IDLE = 0,
    // Pre-show source captured before host_set_visible(1); hold buffered summon-key replay until
    // the show finishes making the view firstResponder and activating its NSTextInputContext.
    SB_IS_PREPARED = 1,
    // host_set_visible(1) returned before the panel became key; commit once the panel takes key
    // (activating its inputContext first) and before replaying held keys.
    SB_IS_AWAITING_KEY = 2,
    // Switched to `selected` from `previous`; restore `previous` on dismissal, non-hiding blur,
    // or shutdown only while `selected` is still active.
    SB_IS_ACTIVE = 3,
} SbInputSourcePhase;

typedef enum {
    SB_IS_STEP_NOOP = 0,
    SB_IS_STEP_WAIT = 1,
    SB_IS_STEP_RUN = 2,
} SbInputSourceCommitStep;

typedef struct {
    SbInputSourcePhase phase;
    int32_t origin_pid;
    bool displaced;
    char pending_pref[SB_INPUT_SOURCE_ID_MAX];
    char previous[SB_INPUT_SOURCE_ID_MAX];
    char selected[SB_INPUT_SOURCE_ID_MAX];
} SbInputSourceSession;

typedef struct {
    bool            is_key_down;
    bool            is_layout;
    bool            mods_safe;
    bool            is_input_source_key;
    bool            raw_ok;
    uint16_t        keycode;
    uint32_t        dead_state;
    const uint16_t *units;
    size_t          unit_len;
} SbReplayKeyCheck;

static inline bool sb_input_source_copy_id(char dst[SB_INPUT_SOURCE_ID_MAX], const char *src) {
    if (!dst || !src || src[0] == '\0') return false;
    size_t n = strlen(src);
    if (n >= SB_INPUT_SOURCE_ID_MAX) return false;
    memcpy(dst, src, n + 1u);
    return true;
}

// Validates a non-empty, single-line, control-free input source ID (1..255 bytes).
static inline bool sb_input_source_id_valid(const uint8_t *bytes, size_t len) {
    if (!bytes || len == 0u || len >= SB_INPUT_SOURCE_ID_MAX) return false;
    if (bytes[0] == ' ' || bytes[len - 1u] == ' ') return false;
    for (size_t i = 0u; i < len; i++) {
        uint8_t b = bytes[i];
        if (b < 0x20u || b == 0x7Fu) return false;
    }
    return true;
}

// True when `pref` asks for the default "keep current" behavior (empty or "keep").
static inline bool sb_input_source_pref_is_keep(const char *pref) {
    return !pref || pref[0] == '\0' || strcmp(pref, "keep") == 0;
}

// True when `pref` asks for the most recently used ASCII-capable (Latin) input source.
static inline bool sb_input_source_pref_is_latin(const char *pref) {
    return pref && strcmp(pref, "latin") == 0;
}

static inline void sb_input_source_reset(SbInputSourceSession *s) {
    if (!s) return;
    s->phase = SB_IS_IDLE;
    s->origin_pid = 0;
    s->displaced = false;
    s->pending_pref[0] = '\0';
    s->previous[0] = '\0';
    s->selected[0] = '\0';
}

static inline bool sb_input_source_is_pending(const SbInputSourceSession *s) {
    return s && (s->phase == SB_IS_PREPARED || s->phase == SB_IS_AWAITING_KEY);
}

// Capture the pre-show input source and owning external app PID before the panel is shown (before
// macOS can apply a per-document input source on activation). Never clobbers a pending or active
// session.
static inline bool sb_input_source_prepare(
    SbInputSourceSession *s,
    const char *pref,
    const char *current_id,
    int32_t origin_pid
) {
    if (!s || s->phase != SB_IS_IDLE) return false;
    if (sb_input_source_pref_is_keep(pref) || !current_id) return false;
    if (!sb_input_source_id_valid((const uint8_t *)pref, strlen(pref))) return false;
    if (!sb_input_source_id_valid((const uint8_t *)current_id, strlen(current_id))) return false;
    if (!sb_input_source_copy_id(s->pending_pref, pref) ||
        !sb_input_source_copy_id(s->previous, current_id)) {
        sb_input_source_reset(s);
        return false;
    }
    s->origin_pid = origin_pid > 0 ? origin_pid : 0;
    s->displaced = false;
    s->selected[0] = '\0';
    s->phase = SB_IS_PREPARED;
    return true;
}

// Record that an external app activated while a session is open. Once another app displaces
// `origin_pid`, restoring `previous` is suppressed so app A's layout is never written into app B.
static inline void sb_input_source_on_external_app(
    SbInputSourceSession *s,
    int32_t pid,
    int32_t self_pid
) {
    if (!s || s->phase == SB_IS_IDLE || pid <= 0) return;
    if (self_pid > 0 && pid == self_pid) return;
    if (pid != s->origin_pid) s->displaced = true;
}

// True when `front_pid` still matches the app that owned `previous` (or Switchblade itself before
// any other external app activated). Negative `front_pid` represents a disallowed target such as
// loginwindow; 0 represents an unreadable/absent frontmost app.
static inline bool sb_input_source_can_restore_to(
    const SbInputSourceSession *s,
    int32_t front_pid,
    int32_t self_pid
) {
    if (!s || s->displaced || front_pid < 0) return false;
    if (self_pid > 0 && front_pid == self_pid) return true;
    if (s->origin_pid <= 0) return front_pid == 0;
    return front_pid == s->origin_pid;
}

// Cancel a pending (PREPARED or AWAITING_KEY) session without disturbing an already-ACTIVE one.
// Returns true when a pending session was cancelled; sets `*out_still_active` when the session had
// already committed to SB_IS_ACTIVE.
static inline bool sb_input_source_cancel_pending(
    SbInputSourceSession *s,
    bool *out_still_active
) {
    if (out_still_active) *out_still_active = false;
    if (!s) return false;
    if (s->phase == SB_IS_ACTIVE) {
        if (out_still_active) *out_still_active = true;
        return false;
    }
    if (!sb_input_source_is_pending(s)) return false;
    sb_input_source_reset(s);
    return true;
}

// Advance a pending session toward commit. While `SB_IS_PREPARED`, only `from_show_return == true`
// may advance (so a synchronous NSWindowDidBecomeKeyNotification inside makeKeyAndOrderFront:
// waits for firstResponder + inputContext activation to finish).
static inline SbInputSourceCommitStep sb_input_source_begin_commit(
    SbInputSourceSession *s,
    bool from_show_return,
    bool panel_is_key,
    char out_pref[SB_INPUT_SOURCE_ID_MAX]
) {
    if (out_pref) out_pref[0] = '\0';
    if (!s) return SB_IS_STEP_NOOP;
    if (s->phase == SB_IS_PREPARED) {
        if (!from_show_return) return SB_IS_STEP_WAIT;
        s->phase = SB_IS_AWAITING_KEY;
    }
    if (s->phase != SB_IS_AWAITING_KEY) return SB_IS_STEP_NOOP;
    if (!panel_is_key) return SB_IS_STEP_WAIT;
    if (out_pref && !sb_input_source_copy_id(out_pref, s->pending_pref)) {
        sb_input_source_reset(s);
        return SB_IS_STEP_NOOP;
    }
    return SB_IS_STEP_RUN;
}

// Decide whether commit should call TISSelectInputSource for `target_id` given the post-activation
// `current_id`.
static inline bool sb_input_source_should_switch(
    const SbInputSourceSession *s,
    const char *current_id,
    const char *target_id
) {
    if (!s || s->phase != SB_IS_AWAITING_KEY) return false;
    if (!current_id || current_id[0] == '\0' || !target_id || target_id[0] == '\0') return false;
    if (strlen(current_id) >= SB_INPUT_SOURCE_ID_MAX || strlen(target_id) >= SB_INPUT_SOURCE_ID_MAX) return false;
    return strcmp(current_id, target_id) != 0;
}

// Finish a commit started by `SB_IS_STEP_RUN`. Returns true when the session enters `SB_IS_ACTIVE`
// (owes a restore to `previous`). Sets `*out_want_replay` when buffered keys captured before the
// switch should be re-translated against `target_id` (including when macOS per-document switching
// already moved `current_id` from `previous` to `target_id`).
static inline bool sb_input_source_finish_commit(
    SbInputSourceSession *s,
    const char *current_id,
    const char *target_id,
    bool did_select,
    bool select_ok,
    bool *out_want_replay
) {
    if (out_want_replay) *out_want_replay = false;
    if (!s || s->phase != SB_IS_AWAITING_KEY) return false;
    if (!target_id || target_id[0] == '\0' || strlen(target_id) >= SB_INPUT_SOURCE_ID_MAX) {
        sb_input_source_reset(s);
        return false;
    }
    bool prev_differs = s->previous[0] != '\0' && strcmp(s->previous, target_id) != 0;
    if (did_select) {
        if (!select_ok) {
            sb_input_source_reset(s);
            return false;
        }
        bool cur_differs = current_id && current_id[0] != '\0' && strcmp(current_id, target_id) != 0;
        if (out_want_replay) *out_want_replay = prev_differs || cur_differs;
        if (prev_differs && sb_input_source_copy_id(s->selected, target_id)) {
            s->pending_pref[0] = '\0';
            s->phase = SB_IS_ACTIVE;
            return true;
        }
        sb_input_source_reset(s);
        return false;
    }
    if (current_id && strcmp(current_id, target_id) == 0 && prev_differs) {
        if (out_want_replay) *out_want_replay = true;
    }
    sb_input_source_reset(s);
    return false;
}

// Consume a pending or active session on dismissal, non-hiding blur, or shutdown. Cancels pending
// sessions without restoring. For active sessions, returns true and writes `previous` into `out_id`
// only when `selected` is still active and focus has not moved to a different external app, so
// manual changes, unreadable state, and app B's layout after click-away are preserved.
static inline bool sb_input_source_take_restore(
    SbInputSourceSession *s,
    const char *current_id,
    int32_t front_pid,
    int32_t self_pid,
    char out_id[SB_INPUT_SOURCE_ID_MAX]
) {
    if (out_id) out_id[0] = '\0';
    if (!s || s->phase == SB_IS_IDLE) return false;
    if (s->phase != SB_IS_ACTIVE) {
        sb_input_source_reset(s);
        return false;
    }
    bool restore = sb_input_source_can_restore_to(s, front_pid, self_pid)
        && current_id && current_id[0] != '\0'
        && strcmp(current_id, s->selected) == 0
        && s->previous[0] != '\0'
        && strcmp(s->previous, s->selected) != 0;
    if (restore && out_id) {
        size_t n = strlen(s->previous);
        memcpy(out_id, s->previous, n + 1u);
    }
    sb_input_source_reset(s);
    return restore && out_id != NULL;
}

// True when `units[0..len]` is non-empty (<= SB_INPUT_SOURCE_REPLAY_MAX_UNITS), valid UTF-16, and
// free of C0/DEL/C1 control codes and AppKit function-key PUA scalars (U+F700..U+F8FF).
static inline bool sb_input_source_utf16_printable(const uint16_t *units, size_t len) {
    if (!units || len == 0u || len > SB_INPUT_SOURCE_REPLAY_MAX_UNITS) return false;
    for (size_t i = 0u; i < len; i++) {
        uint16_t u = units[i];
        if (u < 0x0020u || u == 0x007Fu || (u >= 0x0080u && u <= 0x009Fu) ||
            (u >= 0xF700u && u <= 0xF8FFu)) {
            return false;
        }
        if (u >= 0xD800u && u <= 0xDBFFu) {
            if (i + 1u >= len || units[i + 1u] < 0xDC00u || units[i + 1u] > 0xDFFFu) return false;
            i++;
        } else if (u >= 0xDC00u && u <= 0xDFFFu) {
            return false;
        }
    }
    return true;
}

// True when the captured event's original `characters` is empty (untranslated HID key or prior
// dead key) or a single printable Unicode scalar (not a control/PUA key or multi-char injection).
static inline bool sb_input_source_raw_ok(const uint16_t *units, size_t len) {
    if (len == 0u) return true;
    if (!units || len > 2u) return false;
    if (len == 2u && (units[0] < 0xD800u || units[0] > 0xDBFFu)) return false;
    return sb_input_source_utf16_printable(units, len);
}

// Decide whether a buffered summon-key event may have its `characters` rewritten using the
// selected keyboard layout's UCKeyTranslate output. Preserves IMEs, non-Shift/CapsLock modifiers,
// input-source keys, control/function keys, multi-char injected events, and dead-key sequences.
static inline bool sb_input_source_replay_accept(const SbReplayKeyCheck *chk, bool *in_dead_seq) {
    if (!chk || !chk->is_key_down || !chk->is_layout) return false;
    if (!chk->mods_safe || chk->is_input_source_key || chk->keycode >= 128u || !chk->raw_ok) {
        if (in_dead_seq) *in_dead_seq = false;
        return false;
    }
    if (in_dead_seq && *in_dead_seq) {
        *in_dead_seq = (chk->dead_state != 0u);
        return false;
    }
    if (chk->dead_state != 0u) {
        if (in_dead_seq) *in_dead_seq = true;
        return false;
    }
    return sb_input_source_utf16_printable(chk->units, chk->unit_len);
}

// Append one `<id>\t<name>\n` row into `buf[pos..cap]` without splitting a row. Control bytes in
// `name` become spaces; invalid/empty IDs are skipped. Returns the new write offset (unchanged
// when skipped or when the row does not fit).
static inline size_t sb_input_source_append_tsv(
    uint8_t *buf,
    size_t cap,
    size_t pos,
    const char *id,
    const char *name
) {
    if (!buf || pos > cap || !id || !name) return pos;
    size_t id_len = strlen(id);
    size_t name_len = strlen(name);
    if (!sb_input_source_id_valid((const uint8_t *)id, id_len) || name_len == 0u) return pos;
    if (id_len > cap - pos || name_len > cap - pos - id_len || cap - pos - id_len - name_len < 2u) {
        return pos;
    }
    memcpy(buf + pos, id, id_len);
    pos += id_len;
    buf[pos++] = '\t';
    for (size_t i = 0u; i < name_len; i++) {
        uint8_t b = (uint8_t)name[i];
        buf[pos++] = (b < 0x20u || b == 0x7Fu) ? (uint8_t)' ' : b;
    }
    buf[pos++] = '\n';
    return pos;
}

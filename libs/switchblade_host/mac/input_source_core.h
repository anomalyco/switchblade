// Pure platform-free state machine and TSV formatting for macOS preferred keyboard layout
// on summon (#430). Used by input_source_mac.m; tested standalone on Linux and macOS.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SB_INPUT_SOURCE_ID_MAX 256u

typedef struct {
    // Non-empty while a summon owns a pending restore: the source active before we switched,
    // and the source we selected. If the user switches away from `selected` while the panel is
    // open, dismissal keeps their choice instead of restoring `previous`.
    bool active;
    char previous[SB_INPUT_SOURCE_ID_MAX];
    char selected[SB_INPUT_SOURCE_ID_MAX];
} SbInputSourceSession;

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
    s->active = false;
    s->previous[0] = '\0';
    s->selected[0] = '\0';
}

// Decide whether summoning should select `target_id` given `current_id` and whether the panel
// was already switched for this open session. A repeated show while `s->active` never clobbers
// the saved `previous` source or overrides a manual layout change made while the panel is open.
static inline bool sb_input_source_should_switch(
    const SbInputSourceSession *s,
    const char *current_id,
    const char *target_id
) {
    if (!s || s->active) return false;
    if (!current_id || current_id[0] == '\0' || !target_id || target_id[0] == '\0') return false;
    if (strlen(current_id) >= SB_INPUT_SOURCE_ID_MAX || strlen(target_id) >= SB_INPUT_SOURCE_ID_MAX) return false;
    return strcmp(current_id, target_id) != 0;
}

// Record the outcome of selecting `target_id` after `sb_input_source_should_switch` returned true.
// Only a successful switch arms restoration.
static inline bool sb_input_source_record_switch(
    SbInputSourceSession *s,
    const char *previous_id,
    const char *selected_id,
    bool select_ok
) {
    if (!s || s->active || !select_ok) return false;
    if (!previous_id || !selected_id || strcmp(previous_id, selected_id) == 0) return false;
    if (!sb_input_source_copy_id(s->previous, previous_id)) {
        sb_input_source_reset(s);
        return false;
    }
    if (!sb_input_source_copy_id(s->selected, selected_id)) {
        sb_input_source_reset(s);
        return false;
    }
    s->active = true;
    return true;
}

// Consume the active session on dismissal. Returns true and writes the source ID to restore into
// `out_id` only when the source we selected is still active; otherwise clears the session and
// returns false so a manual change (or an unavailable current read) is preserved.
static inline bool sb_input_source_take_restore(
    SbInputSourceSession *s,
    const char *current_id,
    char out_id[SB_INPUT_SOURCE_ID_MAX]
) {
    if (out_id) out_id[0] = '\0';
    if (!s || !s->active) return false;
    bool restore = current_id && current_id[0] != '\0'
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

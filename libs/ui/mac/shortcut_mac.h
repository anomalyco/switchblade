// Shared conversion for the keyboard tap, the panel and Carbon registrations.
// No keyboard state queries: modifiers belong to the individual event.
#pragma once
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include "ui_abi.h"

uint64_t blood_mac_set_shortcut_capture(uint64_t host, uint64_t enabled);

static inline uint32_t translate_mods(NSEventModifierFlags flags) {
    uint32_t m = 0;
    if (flags & NSEventModifierFlagCommand) m |= UI_MOD_CMD;
    if (flags & NSEventModifierFlagShift)   m |= UI_MOD_SHIFT;
    if (flags & NSEventModifierFlagOption)  m |= UI_MOD_OPT;
    if (flags & NSEventModifierFlagControl) m |= UI_MOD_CTRL;
    return m;
}

// Modifier bits for an NSEventTypeKeyDown HostEvent, marking held-key auto-repeats.
static inline uint32_t ui_key_event_mods(NSEvent *e) {
    return translate_mods(e.modifierFlags) | (e.isARepeat ? UI_MOD_REPEAT : 0u);
}

static inline CGEventFlags ui_shortcut_flags(uint32_t mods) {
    CGEventFlags f = 0;
    if (mods & UI_MOD_CMD) f |= kCGEventFlagMaskCommand;
    if (mods & UI_MOD_SHIFT) f |= kCGEventFlagMaskShift;
    if (mods & UI_MOD_OPT) f |= kCGEventFlagMaskAlternate;
    if (mods & UI_MOD_CTRL) f |= kCGEventFlagMaskControl;
    return f;
}

static inline UInt32 ui_shortcut_carbon(uint32_t mods) {
    UInt32 carbon = 0;
    if (mods & UI_MOD_CMD) carbon |= cmdKey;
    if (mods & UI_MOD_SHIFT) carbon |= shiftKey;
    if (mods & UI_MOD_OPT) carbon |= optionKey;
    if (mods & UI_MOD_CTRL) carbon |= controlKey;
    return carbon;
}

// Preserve the hardware key even for a chord with no printable character.
// A held key must never become a second binding or a bare Return confirmation.
static inline bool ui_shortcut_event(NSEvent *e, int32_t named, uint64_t ts, HostEvent *out) {
    if (e.isARepeat) return false;
    NSString *plain = named ? nil : [e charactersByApplyingModifiers:0];
    if (!plain.length) plain = e.charactersIgnoringModifiers;
    int32_t ch = plain.length ? [plain characterAtIndex:0] : 0;
    *out = (HostEvent){ .kind = 7u, .mods = translate_mods(e.modifierFlags),
                        .a = named ? named : ch, .b = e.keyCode, .t_ns = ts };
    return true;
}
// Apple Silicon Globe key virtual keycode (not yet named in Carbon Events.h).
#define UI_MAC_KEY_GLOBE 0xB3u

// Dedicated input-source / modifier keys that must pass through to AppKit/TSM
// rather than being dropped by the custom event pump.
static inline bool ui_is_input_source_key(unsigned short key_code) {
    switch (key_code) {
        case kVK_CapsLock:
        case kVK_Function:
        case UI_MAC_KEY_GLOBE:
        case kVK_JIS_Eisu:
        case kVK_JIS_Kana:
            return true;
        default:
            return false;
    }
}

// macOS AppleSymbolicHotKeys IDs for input-source switching:
//   60 = "Select the previous input source"
//   61 = "Select next source in Input menu"
#define UI_INPUT_SOURCE_HOTKEY_COUNT 2u
#define UI_SYMBOLIC_KEYCODE_NONE 0xFFFFu
#define UI_MOD_CHORD_MASK (UI_MOD_CMD | UI_MOD_SHIFT | UI_MOD_OPT | UI_MOD_CTRL)

typedef struct {
    bool     enabled;
    uint16_t key_code;
    uint32_t mods;
} UiInputSourceHotkey;

typedef struct {
    UiInputSourceHotkey entries[UI_INPUT_SOURCE_HOTKEY_COUNT];
} UiInputSourceHotkeys;

static inline bool ui_is_plist_integer(id obj) {
    if (![obj isKindOfClass:[NSNumber class]]) return false;
    CFTypeRef ref = (__bridge CFTypeRef)obj;
    if (CFGetTypeID(ref) == CFBooleanGetTypeID()) return false;
    return !CFNumberIsFloatType((CFNumberRef)ref);
}

static inline UiInputSourceHotkey ui_parse_symbolic_hotkey_entry(id entry_obj) {
    UiInputSourceHotkey out = { false, 0u, 0u };
    if (![entry_obj isKindOfClass:[NSDictionary class]]) return out;
    NSDictionary *entry = (NSDictionary *)entry_obj;
    id enabled_obj = entry[@"enabled"];
    if (![enabled_obj isKindOfClass:[NSNumber class]] || ![enabled_obj boolValue]) return out;
    id value_obj = entry[@"value"];
    if (![value_obj isKindOfClass:[NSDictionary class]]) return out;
    NSDictionary *value = (NSDictionary *)value_obj;
    id type_obj = value[@"type"];
    if (![type_obj isKindOfClass:[NSString class]] || ![(NSString *)type_obj isEqualToString:@"standard"]) {
        return out;
    }
    id params_obj = value[@"parameters"];
    if (![params_obj isKindOfClass:[NSArray class]]) return out;
    NSArray *params = (NSArray *)params_obj;
    if (params.count < 3u) return out;
    id kc_obj = params[1];
    id mods_obj = params[2];
    if (!ui_is_plist_integer(kc_obj) || !ui_is_plist_integer(mods_obj)) return out;
    long long kc = [(NSNumber *)kc_obj longLongValue];
    long long raw_mods = [(NSNumber *)mods_obj longLongValue];
    if (kc < 0 || kc >= (long long)UI_SYMBOLIC_KEYCODE_NONE || raw_mods < 0) return out;
    out.enabled = true;
    out.key_code = (uint16_t)kc;
    // translate_mods keeps only Shift/Control/Option/Command, ignoring
    // NSEventModifierFlagFunction (0x800000) which macOS may set on F-keys.
    out.mods = translate_mods((NSEventModifierFlags)(unsigned long long)raw_mods);
    return out;
}

// Parse entries 60 and 61 from an AppleSymbolicHotKeys dictionary.
static inline UiInputSourceHotkeys ui_parse_input_source_symbolic_hotkeys(id root_obj) {
    UiInputSourceHotkeys out = { { { false, 0u, 0u }, { false, 0u, 0u } } };
    if (![root_obj isKindOfClass:[NSDictionary class]]) return out;
    NSDictionary *root = (NSDictionary *)root_obj;
    out.entries[0] = ui_parse_symbolic_hotkey_entry(root[@"60"] ?: root[@(60)]);
    out.entries[1] = ui_parse_symbolic_hotkey_entry(root[@"61"] ?: root[@(61)]);
    return out;
}

// Read configured input-source symbolic hotkeys (60 and 61) from
// com.apple.symbolichotkeys. Call on show/focus transitions, not per keystroke.
static inline UiInputSourceHotkeys ui_load_input_source_hotkeys(void) {
    (void)CFPreferencesAppSynchronize(CFSTR("com.apple.symbolichotkeys"));
    id root = CFBridgingRelease(
        CFPreferencesCopyAppValue(CFSTR("AppleSymbolicHotKeys"), CFSTR("com.apple.symbolichotkeys"))
    );
    return ui_parse_input_source_symbolic_hotkeys(root);
}

static inline bool ui_matches_input_source_hotkey(const UiInputSourceHotkeys *hotkeys,
                                                  unsigned short key_code, uint32_t mods) {
    if (!hotkeys) return false;
    uint32_t masked = mods & UI_MOD_CHORD_MASK;
    for (uint32_t i = 0u; i < UI_INPUT_SOURCE_HOTKEY_COUNT; i++) {
        const UiInputSourceHotkey *hk = &hotkeys->entries[i];
        if (hk->enabled && hk->key_code == key_code && hk->mods == masked) {
            return true;
        }
    }
    return false;
}

// True when a keyDown event should be handed to AppKit instead of the panel's
// own key queue: dedicated input-source keys always, plus the default macOS
// input-source switching chords (Ctrl+Space, Ctrl+Option+Space) and any enabled
// AppleSymbolicHotKeys 60/61 binding (e.g. F16) unless a shortcut recorder
// currently owns keyboard input.
static inline bool ui_should_forward_key_to_appkit_with_hotkeys(
    unsigned short key_code, uint32_t mods, bool shortcut_capture,
    const UiInputSourceHotkeys *hotkeys) {
    if (ui_is_input_source_key(key_code)) return true;
    if (shortcut_capture) return false;
    uint32_t masked = mods & UI_MOD_CHORD_MASK;
    if (key_code == kVK_Space &&
        (masked == UI_MOD_CTRL || masked == (UI_MOD_CTRL | UI_MOD_OPT))) {
        return true;
    }
    return ui_matches_input_source_hotkey(hotkeys, key_code, masked);
}

static inline bool ui_should_forward_key_to_appkit(unsigned short key_code, uint32_t mods, bool shortcut_capture) {
    return ui_should_forward_key_to_appkit_with_hotkeys(key_code, mods, shortcut_capture, NULL);
}

static inline uint32_t ui_ascii_lower(uint32_t ch) {
    return (ch >= 'A' && ch <= 'Z') ? (ch + 32u) : ch;
}

static inline bool ui_is_printable_ascii(uint32_t ch) {
    return ch >= 32u && ch < 127u;
}

// Last-resort physical ANSI mapping used when an ASCII-capable UCKeyboardLayout
// is unavailable or yields no printable ASCII scalar for a Cmd/Ctrl chord.
static inline uint32_t ui_ansi_keycode_ascii(unsigned short key_code) {
    switch (key_code) {
        case kVK_ANSI_A: return 'a';
        case kVK_ANSI_B: return 'b';
        case kVK_ANSI_C: return 'c';
        case kVK_ANSI_D: return 'd';
        case kVK_ANSI_E: return 'e';
        case kVK_ANSI_F: return 'f';
        case kVK_ANSI_G: return 'g';
        case kVK_ANSI_H: return 'h';
        case kVK_ANSI_I: return 'i';
        case kVK_ANSI_J: return 'j';
        case kVK_ANSI_K: return 'k';
        case kVK_ANSI_L: return 'l';
        case kVK_ANSI_M: return 'm';
        case kVK_ANSI_N: return 'n';
        case kVK_ANSI_O: return 'o';
        case kVK_ANSI_P: return 'p';
        case kVK_ANSI_Q: return 'q';
        case kVK_ANSI_R: return 'r';
        case kVK_ANSI_S: return 's';
        case kVK_ANSI_T: return 't';
        case kVK_ANSI_U: return 'u';
        case kVK_ANSI_V: return 'v';
        case kVK_ANSI_W: return 'w';
        case kVK_ANSI_X: return 'x';
        case kVK_ANSI_Y: return 'y';
        case kVK_ANSI_Z: return 'z';
        case kVK_ANSI_0: case kVK_ANSI_Keypad0: return '0';
        case kVK_ANSI_1: case kVK_ANSI_Keypad1: return '1';
        case kVK_ANSI_2: case kVK_ANSI_Keypad2: return '2';
        case kVK_ANSI_3: case kVK_ANSI_Keypad3: return '3';
        case kVK_ANSI_4: case kVK_ANSI_Keypad4: return '4';
        case kVK_ANSI_5: case kVK_ANSI_Keypad5: return '5';
        case kVK_ANSI_6: case kVK_ANSI_Keypad6: return '6';
        case kVK_ANSI_7: case kVK_ANSI_Keypad7: return '7';
        case kVK_ANSI_8: case kVK_ANSI_Keypad8: return '8';
        case kVK_ANSI_9: case kVK_ANSI_Keypad9: return '9';
        case kVK_ANSI_Equal: case kVK_ANSI_KeypadEquals: return '=';
        case kVK_ANSI_Minus: case kVK_ANSI_KeypadMinus: return '-';
        case kVK_ANSI_RightBracket: return ']';
        case kVK_ANSI_LeftBracket: return '[';
        case kVK_ANSI_Quote: return '\'';
        case kVK_ANSI_Semicolon: return ';';
        case kVK_ANSI_Backslash: return '\\';
        case kVK_ANSI_Comma: return ',';
        case kVK_ANSI_Slash: case kVK_ANSI_KeypadDivide: return '/';
        case kVK_ANSI_Period: case kVK_ANSI_KeypadDecimal: return '.';
        case kVK_ANSI_Grave: return '`';
        case kVK_ANSI_KeypadMultiply: return '*';
        case kVK_ANSI_KeypadPlus: return '+';
        default: return 0u;
    }
}

static inline uint32_t ui_translate_layout_ascii(const UCKeyboardLayout *layout, UInt32 kbd_type,
                                                 unsigned short key_code, UInt32 mod_state) {
    if (!layout) return 0u;
    UInt32 dead = 0u;
    UniChar chars[4] = { 0, 0, 0, 0 };
    UniCharCount actual_len = 0u;
    OSStatus st = UCKeyTranslate(layout, key_code, kUCKeyActionDown, mod_state, kbd_type,
                                 1u << kUCKeyTranslateNoDeadKeysBit, &dead, 4u, &actual_len, chars);
    if (st != noErr || actual_len == 0u) return 0u;
    uint32_t cp = (uint32_t)chars[0];
    return ui_is_printable_ascii(cp) ? ui_ascii_lower(cp) : 0u;
}

static inline uint32_t ui_number_row_digit(unsigned short key_code) {
    switch (key_code) {
        case kVK_ANSI_0: return '0';
        case kVK_ANSI_1: return '1';
        case kVK_ANSI_2: return '2';
        case kVK_ANSI_3: return '3';
        case kVK_ANSI_4: return '4';
        case kVK_ANSI_5: return '5';
        case kVK_ANSI_6: return '6';
        case kVK_ANSI_7: return '7';
        case kVK_ANSI_8: return '8';
        case kVK_ANSI_9: return '9';
        default: return 0u;
    }
}

// Resolve a chord's lowercase key scalar. For Cmd/Ctrl chords without Option,
// number-row keys resolve to their ASCII digit (so AZERTY/Czech Cmd+1 yields '1'
// instead of '&' or '+'). Other printable ASCII stays untouched so US, Dvorak,
// AZERTY, QWERTZ, and Command-mapped layouts keep their own keys. When Cmd or
// Ctrl is held and the active layout produced a non-ASCII or empty character
// (e.g. Cyrillic, Greek, Hebrew, Arabic, Korean), translate the hardware keycode
// through `ascii_layout` (with ANSI fallback). Plain, Shift, and Option-only
// input is never remapped.
static inline uint32_t ui_resolve_shortcut_scalar(uint32_t ch, uint32_t mods, unsigned short key_code,
                                                  const UCKeyboardLayout *ascii_layout, UInt32 kbd_type) {
    ch = ui_ascii_lower(ch);
    if ((mods & (UI_MOD_CMD | UI_MOD_CTRL)) == 0u) return ch;
    if (ch >= 0xF700u && ch <= 0xF8FFu) return ch;
    uint32_t num_digit = ((mods & UI_MOD_OPT) == 0u) ? ui_number_row_digit(key_code) : 0u;
    if (num_digit != 0u) {
        if (ch >= '0' && ch <= '9') return ch;
        if (ascii_layout) {
            uint32_t shifted = ui_translate_layout_ascii(ascii_layout, kbd_type, key_code, (UInt32)(shiftKey >> 8));
            if (shifted >= '0' && shifted <= '9') return shifted;
        }
        return num_digit;
    }
    if (ui_is_printable_ascii(ch)) return ch;
    if (ascii_layout) {
        if ((mods & UI_MOD_CMD) != 0u) {
            uint32_t cmd_ch = ui_translate_layout_ascii(ascii_layout, kbd_type, key_code, (UInt32)(cmdKey >> 8));
            if (cmd_ch != 0u) return cmd_ch;
        }
        uint32_t plain_ch = ui_translate_layout_ascii(ascii_layout, kbd_type, key_code, 0u);
        if (plain_ch != 0u) return plain_ch;
    }
    uint32_t ansi = ui_ansi_keycode_ascii(key_code);
    return ansi != 0u ? ansi : ch;
}

// Main-thread wrapper that queries the current ASCII-capable layout only when a
// Cmd/Ctrl chord actually needs a fallback or number-row digit resolution.
static inline uint32_t ui_resolve_shortcut_scalar_current(uint32_t ch, uint32_t mods, unsigned short key_code) {
    uint32_t lowered = ui_ascii_lower(ch);
    if ((mods & (UI_MOD_CMD | UI_MOD_CTRL)) == 0u ||
        (lowered >= 0xF700u && lowered <= 0xF8FFu)) {
        return lowered;
    }
    bool needs_digit = (mods & UI_MOD_OPT) == 0u &&
                       ui_number_row_digit(key_code) != 0u &&
                       (lowered < '0' || lowered > '9');
    if (!needs_digit && ui_is_printable_ascii(lowered)) {
        return lowered;
    }
    TISInputSourceRef src = TISCopyCurrentASCIICapableKeyboardLayoutInputSource();
    CFDataRef data = src ? (CFDataRef)TISGetInputSourceProperty(src, kTISPropertyUnicodeKeyLayoutData) : NULL;
    const UCKeyboardLayout *layout = data ? (const UCKeyboardLayout *)CFDataGetBytePtr(data) : NULL;
    UInt32 kbd_type = layout ? LMGetKbdType() : 0u;
    uint32_t resolved = ui_resolve_shortcut_scalar(lowered, mods, key_code, layout, kbd_type);
    if (src) CFRelease(src);
    return resolved;
}

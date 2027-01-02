// Unit tests for macOS non-Latin shortcut resolution and input-source key routing.
// Run:
//   xcrun clang -std=c23 -fobjc-arc -Wall -Wextra -Werror -Ilibs/ui/mac \
//     -framework Cocoa -framework Carbon tests/keys_mac_test.m -o /tmp/keys_mac_test && /tmp/keys_mac_test
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include "shortcut_mac.h"
#include <assert.h>
#include <stdio.h>

typedef struct {
    CFArrayRef list;
    const UCKeyboardLayout *layout;
} LoadedLayout;

static LoadedLayout load_layout(const char *source_id) {
    LoadedLayout out = { NULL, NULL };
    CFStringRef id_cf = CFStringCreateWithCString(kCFAllocatorDefault, source_id, kCFStringEncodingUTF8);
    if (!id_cf) return out;
    const void *keys[] = { kTISPropertyInputSourceID };
    const void *vals[] = { id_cf };
    CFDictionaryRef filter = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(id_cf);
    if (!filter) return out;
    CFArrayRef list = TISCreateInputSourceList(filter, true);
    CFRelease(filter);
    if (!list || CFArrayGetCount(list) == 0) {
        if (list) CFRelease(list);
        return out;
    }
    TISInputSourceRef src = (TISInputSourceRef)CFArrayGetValueAtIndex(list, 0);
    CFDataRef data = src ? (CFDataRef)TISGetInputSourceProperty(src, kTISPropertyUnicodeKeyLayoutData) : NULL;
    if (!data) {
        CFRelease(list);
        return out;
    }
    out.list = list;
    out.layout = (const UCKeyboardLayout *)CFDataGetBytePtr(data);
    return out;
}

static void free_layout(LoadedLayout *l) {
    if (l->list) CFRelease(l->list);
    l->list = NULL;
    l->layout = NULL;
}

static uint32_t raw_translate(const UCKeyboardLayout *layout, UInt32 kbd_type,
                              unsigned short key_code, UInt32 mod_state) {
    UInt32 dead = 0u;
    UniChar chars[4] = { 0, 0, 0, 0 };
    UniCharCount actual_len = 0u;
    OSStatus st = UCKeyTranslate(layout, key_code, kUCKeyActionDown, mod_state, kbd_type,
                                 1u << kUCKeyTranslateNoDeadKeysBit, &dead, 4u, &actual_len, chars);
    return (st == noErr && actual_len > 0u) ? (uint32_t)chars[0] : 0u;
}

static void test_non_latin_shortcuts(const UCKeyboardLayout *us, UInt32 kbd_type) {
    // Cyrillic (Russian) Cmd chords -> ASCII shortcut keys.
    assert(ui_resolve_shortcut_scalar(0x043Cu, UI_MOD_CMD, kVK_ANSI_V, us, kbd_type) == 'v'); // м
    assert(ui_resolve_shortcut_scalar(0x0441u, UI_MOD_CMD, kVK_ANSI_C, us, kbd_type) == 'c'); // с
    assert(ui_resolve_shortcut_scalar(0x0444u, UI_MOD_CMD, kVK_ANSI_A, us, kbd_type) == 'a'); // ф
    assert(ui_resolve_shortcut_scalar(0x043Bu, UI_MOD_CMD, kVK_ANSI_K, us, kbd_type) == 'k'); // л
    assert(ui_resolve_shortcut_scalar(0x044Fu, UI_MOD_CMD, kVK_ANSI_Z, us, kbd_type) == 'z'); // я
    assert(ui_resolve_shortcut_scalar(0x0431u, UI_MOD_CMD, kVK_ANSI_Comma, us, kbd_type) == ','); // б
    assert(ui_resolve_shortcut_scalar(0x0445u, UI_MOD_CMD, kVK_ANSI_LeftBracket, us, kbd_type) == '['); // х
    assert(ui_resolve_shortcut_scalar(0x044Au, UI_MOD_CMD, kVK_ANSI_RightBracket, us, kbd_type) == ']'); // ъ
    assert(ui_resolve_shortcut_scalar(0x0451u, UI_MOD_CMD, kVK_ANSI_Grave, us, kbd_type) == '`'); // ё

    // Shift+Cmd chords (e.g. Cmd+Shift+V, Cmd+Shift+Z, Cmd+Shift+P) stay lowercase.
    uint32_t cmd_shift = UI_MOD_CMD | UI_MOD_SHIFT;
    assert(ui_resolve_shortcut_scalar(0x041Cu, cmd_shift, kVK_ANSI_V, us, kbd_type) == 'v'); // М
    assert(ui_resolve_shortcut_scalar(0x042Fu, cmd_shift, kVK_ANSI_Z, us, kbd_type) == 'z'); // Я
    assert(ui_resolve_shortcut_scalar(0x0417u, cmd_shift, kVK_ANSI_P, us, kbd_type) == 'p'); // З
    assert(ui_resolve_shortcut_scalar('V', cmd_shift, kVK_ANSI_V, us, kbd_type) == 'v');

    // Ctrl chords on Cyrillic also resolve to ASCII (e.g. Ctrl+X, Ctrl+A, Ctrl+Opt+X).
    assert(ui_resolve_shortcut_scalar(0x0447u, UI_MOD_CTRL, kVK_ANSI_X, us, kbd_type) == 'x'); // ч
    assert(ui_resolve_shortcut_scalar(0x0444u, UI_MOD_CTRL, kVK_ANSI_A, us, kbd_type) == 'a'); // ф
    assert(ui_resolve_shortcut_scalar(0x0447u, UI_MOD_CTRL | UI_MOD_OPT, kVK_ANSI_X, us, kbd_type) == 'x');

    // Greek, Hebrew, Arabic (including Arabic-Indic digits), Korean.
    assert(ui_resolve_shortcut_scalar(0x03C9u, UI_MOD_CMD, kVK_ANSI_V, us, kbd_type) == 'v'); // ω
    assert(ui_resolve_shortcut_scalar(0x05D4u, UI_MOD_CMD, kVK_ANSI_V, us, kbd_type) == 'v'); // ה
    assert(ui_resolve_shortcut_scalar(0x062Fu, UI_MOD_CMD, kVK_ANSI_V, us, kbd_type) == 'v'); // د
    assert(ui_resolve_shortcut_scalar(0x0661u, UI_MOD_CMD, kVK_ANSI_1, us, kbd_type) == '1'); // ١
    assert(ui_resolve_shortcut_scalar(0x0669u, UI_MOD_CMD, kVK_ANSI_9, us, kbd_type) == '9'); // ٩
    assert(ui_resolve_shortcut_scalar(0x314Du, UI_MOD_CMD, kVK_ANSI_V, us, kbd_type) == 'v'); // ㅍ

    // Empty or control-character results for printable keys with Cmd/Ctrl.
    assert(ui_resolve_shortcut_scalar(0u, UI_MOD_CMD, kVK_ANSI_V, us, kbd_type) == 'v');
    assert(ui_resolve_shortcut_scalar(0x01u, UI_MOD_CTRL, kVK_ANSI_A, us, kbd_type) == 'a');

    // Cmd+1..9 and ASCII punctuation pass straight through.
    const unsigned short digit_kcs[9] = {
        kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5,
        kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9,
    };
    for (uint32_t i = 0; i < 9u; i++) {
        assert(ui_resolve_shortcut_scalar('1' + i, UI_MOD_CMD, digit_kcs[i], us, kbd_type) == '1' + i);
    }
    assert(ui_resolve_shortcut_scalar(',', UI_MOD_CMD, kVK_ANSI_Comma, us, kbd_type) == ',');

    // AppKit private-use function keys are never remapped.
    assert(ui_resolve_shortcut_scalar(0xF700u, UI_MOD_CMD, kVK_UpArrow, us, kbd_type) == 0xF700u);
    assert(ui_resolve_shortcut_scalar(0xF704u, UI_MOD_CMD, kVK_F1, us, kbd_type) == 0xF704u);
    assert(ui_resolve_shortcut_scalar(0xF8FFu, UI_MOD_CMD, kVK_ANSI_V, us, kbd_type) == 0xF8FFu);
}

static void test_preserves_ascii_layouts_and_plain_typing(UInt32 kbd_type) {
    // ASCII-capable layouts stay untouched when the event already yielded ASCII.
    assert(ui_resolve_shortcut_scalar('k', UI_MOD_CMD, kVK_ANSI_V, NULL, 0u) == 'k'); // Dvorak
    assert(ui_resolve_shortcut_scalar('q', UI_MOD_CMD, kVK_ANSI_A, NULL, 0u) == 'q'); // AZERTY
    assert(ui_resolve_shortcut_scalar('w', UI_MOD_CMD, kVK_ANSI_Z, NULL, 0u) == 'w'); // AZERTY
    assert(ui_resolve_shortcut_scalar('y', UI_MOD_CMD, kVK_ANSI_Z, NULL, 0u) == 'y'); // QWERTZ

    // Plain, Shift, and Option-only non-Latin input must stay verbatim.
    assert(ui_resolve_shortcut_scalar(0x043Cu, 0u, kVK_ANSI_V, NULL, 0u) == 0x043Cu);
    assert(ui_resolve_shortcut_scalar(0x041Cu, UI_MOD_SHIFT, kVK_ANSI_V, NULL, 0u) == 0x041Cu);
    assert(ui_resolve_shortcut_scalar(0x043Cu, UI_MOD_OPT, kVK_ANSI_V, NULL, 0u) == 0x043Cu);
    assert(ui_resolve_shortcut_scalar(0x00E9u, UI_MOD_OPT, kVK_ANSI_E, NULL, 0u) == 0x00E9u);

    // Real Dvorak and Dvorak - QWERTY Cmd tables when available as the ASCII-capable fallback.
    LoadedLayout dvorak = load_layout("com.apple.keylayout.Dvorak");
    if (dvorak.layout) {
        assert(ui_resolve_shortcut_scalar(0x043Cu, UI_MOD_CMD, kVK_ANSI_V, dvorak.layout, kbd_type) == 'k');
        assert(ui_resolve_shortcut_scalar(0x043Cu, UI_MOD_CTRL, kVK_ANSI_V, dvorak.layout, kbd_type) == 'k');
        free_layout(&dvorak);
    }
    LoadedLayout dq = load_layout("com.apple.keylayout.DVORAK-QWERTYCMD");
    if (dq.layout) {
        assert(ui_resolve_shortcut_scalar(0x043Cu, UI_MOD_CMD, kVK_ANSI_V, dq.layout, kbd_type) == 'v');
        assert(ui_resolve_shortcut_scalar(0x043Cu, UI_MOD_CTRL, kVK_ANSI_V, dq.layout, kbd_type) == 'k');
        free_layout(&dq);
    }
    LoadedLayout german = load_layout("com.apple.keylayout.German");
    if (german.layout) {
        assert(ui_resolve_shortcut_scalar(0x044Fu, UI_MOD_CMD, kVK_ANSI_Z, german.layout, kbd_type) == 'y');
        free_layout(&german);
    }
    LoadedLayout french = load_layout("com.apple.keylayout.French");
    if (french.layout) {
        assert(ui_resolve_shortcut_scalar(0x0444u, UI_MOD_CMD, kVK_ANSI_A, french.layout, kbd_type) == 'q');
        free_layout(&french);
    }

    // Real Russian / RussianWin / Greek / Hebrew / Arabic Command tables and mod0 fallbacks.
    LoadedLayout us = load_layout("com.apple.keylayout.US");
    const char *non_latin[] = {
        "com.apple.keylayout.Russian",
        "com.apple.keylayout.RussianWin",
        "com.apple.keylayout.Greek",
        "com.apple.keylayout.Hebrew",
        "com.apple.keylayout.Arabic",
    };
    for (size_t i = 0; i < sizeof(non_latin) / sizeof(non_latin[0]); i++) {
        LoadedLayout nl = load_layout(non_latin[i]);
        if (!nl.layout) continue;
        uint32_t mod0_v = raw_translate(nl.layout, kbd_type, kVK_ANSI_V, 0u);
        uint32_t cmd_v = raw_translate(nl.layout, kbd_type, kVK_ANSI_V, (UInt32)(cmdKey >> 8));
        assert(mod0_v >= 0x80u);
        assert(ui_resolve_shortcut_scalar(cmd_v, UI_MOD_CMD, kVK_ANSI_V, us.layout, kbd_type) == 'v');
        assert(ui_resolve_shortcut_scalar(mod0_v, UI_MOD_CMD, kVK_ANSI_V, us.layout, kbd_type) == 'v');
        assert(ui_resolve_shortcut_scalar(mod0_v, UI_MOD_CTRL, kVK_ANSI_V, us.layout, kbd_type) == 'v');
        assert(ui_resolve_shortcut_scalar(mod0_v, 0u, kVK_ANSI_V, us.layout, kbd_type) == mod0_v);
        free_layout(&nl);
    }
    free_layout(&us);
}

static void test_ansi_fallback_and_current(void) {
    // NULL layout uses the ANSI keycode fallback.
    test_non_latin_shortcuts(NULL, 0u);
    assert(ui_ansi_keycode_ascii(kVK_ANSI_Keypad5) == '5');
    assert(ui_ansi_keycode_ascii(kVK_ANSI_KeypadPlus) == '+');
    assert(ui_ansi_keycode_ascii(kVK_CapsLock) == 0u);
    assert(ui_ansi_keycode_ascii(UI_MAC_KEY_GLOBE) == 0u);
    // Unknown non-printable keycode preserves original scalar.
    assert(ui_resolve_shortcut_scalar(0x00A7u, UI_MOD_CMD, kVK_ISO_Section, NULL, 0u) == 0x00A7u);

    // Current-layout wrapper: fast path, number-row digit resolution, and non-ASCII fallback.
    assert(ui_resolve_shortcut_scalar_current('V', UI_MOD_CMD, kVK_ANSI_V) == 'v');
    assert(ui_resolve_shortcut_scalar_current('&', UI_MOD_CMD, kVK_ANSI_1) == '1');
    assert(ui_resolve_shortcut_scalar_current('"', UI_MOD_CMD, kVK_ANSI_3) == '3');
    assert(ui_resolve_shortcut_scalar_current('\'', UI_MOD_CMD, kVK_ANSI_4) == '4');
    assert(ui_resolve_shortcut_scalar_current('(', UI_MOD_CMD, kVK_ANSI_5) == '5');
    assert(ui_resolve_shortcut_scalar_current('!', UI_MOD_CMD, kVK_ANSI_8) == '8');
    assert(ui_resolve_shortcut_scalar_current('&', 0u, kVK_ANSI_1) == '&');
    assert(ui_resolve_shortcut_scalar_current('[', UI_MOD_CMD | UI_MOD_OPT, kVK_ANSI_5) == '[');
    assert(ui_resolve_shortcut_scalar_current(0x043Cu, 0u, kVK_ANSI_V) == 0x043Cu);
    uint32_t cur_v = ui_resolve_shortcut_scalar_current(0x043Cu, UI_MOD_CMD, kVK_ANSI_V);
    assert(ui_is_printable_ascii(cur_v));
}

// #1280: Cmd/Ctrl + number-row keys resolve to ASCII digits on AZERTY and Czech layouts,
// while letter keys continue to follow the active layout.
static void test_number_row_digits_across_layouts(UInt32 kbd_type) {
    static const unsigned short keys[10] = {
        kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5,
        kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9, kVK_ANSI_0,
    };
    static const char *const ids[] = {
        "com.apple.keylayout.US",
        "com.apple.keylayout.German",
        "com.apple.keylayout.French",
        "com.apple.keylayout.French-PC",
        "com.apple.keylayout.French-numerical",
        "com.apple.keylayout.Belgian",
        "com.apple.keylayout.Czech",
        "com.apple.keylayout.ABC-AZERTY",
    };
    for (size_t li = 0; li < sizeof(ids) / sizeof(ids[0]); li++) {
        LoadedLayout l = load_layout(ids[li]);
        if (!l.layout) continue;
        for (size_t i = 0; i < 10; i++) {
            uint32_t want = (uint32_t)('0' + ((i + 1u) % 10u));
            uint32_t cmd_raw = raw_translate(l.layout, kbd_type, keys[i], (UInt32)(cmdKey >> 8));
            uint32_t plain_raw = raw_translate(l.layout, kbd_type, keys[i], 0u);
            assert(ui_resolve_shortcut_scalar(cmd_raw, UI_MOD_CMD, keys[i], l.layout, kbd_type) == want);
            assert(ui_resolve_shortcut_scalar(plain_raw, UI_MOD_CTRL, keys[i], l.layout, kbd_type) == want);
            assert(ui_resolve_shortcut_scalar(plain_raw, 0u, keys[i], l.layout, kbd_type) == ui_ascii_lower(plain_raw));
        }
        free_layout(&l);
    }
    // Option-modified chords keep their Option-level ASCII symbol.
    assert(ui_resolve_shortcut_scalar('[', UI_MOD_CMD | UI_MOD_OPT, kVK_ANSI_5, NULL, 0u) == '[');
    // French letter keys keep following AZERTY.
    LoadedLayout fr = load_layout("com.apple.keylayout.French");
    if (fr.layout) {
        uint32_t cmd_a_phys = raw_translate(fr.layout, kbd_type, kVK_ANSI_A, (UInt32)(cmdKey >> 8));
        uint32_t cmd_q_phys = raw_translate(fr.layout, kbd_type, kVK_ANSI_Q, (UInt32)(cmdKey >> 8));
        assert(ui_resolve_shortcut_scalar(cmd_a_phys, UI_MOD_CMD, kVK_ANSI_A, fr.layout, kbd_type) == 'q');
        assert(ui_resolve_shortcut_scalar(cmd_q_phys, UI_MOD_CMD, kVK_ANSI_Q, fr.layout, kbd_type) == 'a');
        free_layout(&fr);
    }
}

static void test_input_source_key_routing(void) {
    // Dedicated input-source / modifier keys always pass through to AppKit.
    const unsigned short pass_keys[] = {
        kVK_CapsLock, kVK_Function, UI_MAC_KEY_GLOBE, kVK_JIS_Eisu, kVK_JIS_Kana,
    };
    for (size_t i = 0; i < sizeof(pass_keys) / sizeof(pass_keys[0]); i++) {
        assert(ui_is_input_source_key(pass_keys[i]));
        assert(ui_should_forward_key_to_appkit(pass_keys[i], 0u, false));
        assert(ui_should_forward_key_to_appkit(pass_keys[i], 0u, true));
    }

    // Default macOS input-source switching chords pass through unless recording.
    assert(ui_should_forward_key_to_appkit(kVK_Space, UI_MOD_CTRL, false));
    assert(ui_should_forward_key_to_appkit(kVK_Space, UI_MOD_CTRL | UI_MOD_OPT, false));
    assert(!ui_should_forward_key_to_appkit(kVK_Space, UI_MOD_CTRL, true));
    assert(!ui_should_forward_key_to_appkit(kVK_Space, UI_MOD_CTRL | UI_MOD_OPT, true));

    // Normal keys and app shortcuts stay in the panel's event queue.
    assert(!ui_should_forward_key_to_appkit(kVK_Space, 0u, false));
    assert(!ui_should_forward_key_to_appkit(kVK_Space, UI_MOD_SHIFT, false));
    assert(!ui_should_forward_key_to_appkit(kVK_Space, UI_MOD_CMD, false));
    assert(!ui_should_forward_key_to_appkit(kVK_Space, UI_MOD_OPT, false));
    assert(!ui_should_forward_key_to_appkit(kVK_ANSI_V, UI_MOD_CMD, false));
    assert(!ui_should_forward_key_to_appkit(kVK_ANSI_X, UI_MOD_CTRL, false));
    assert(!ui_should_forward_key_to_appkit(kVK_ANSI_A, 0u, false));
}

static NSDictionary *make_symbolic_entry(id enabled, id type, id params) {
    NSMutableDictionary *val = [NSMutableDictionary dictionary];
    if (type) val[@"type"] = type;
    if (params) val[@"parameters"] = params;
    NSMutableDictionary *entry = [NSMutableDictionary dictionary];
    if (enabled) entry[@"enabled"] = enabled;
    entry[@"value"] = val;
    return entry;
}

// #2391: configured AppleSymbolicHotKeys 60/61 (including F-keys such as F16)
// are parsed safely and forwarded to AppKit unless shortcut recording is active.
static void test_symbolic_input_source_hotkeys(void) {
    // F16 (keyCode 106) bound to 61 with NSEventModifierFlagFunction (0x800000),
    // and F13 (keyCode 105) bound to 60 without the Function bit.
    NSDictionary *fkeys = @{
        @"60": make_symbolic_entry(@YES, @"standard", @[ @65535, @(kVK_F13), @0 ]),
        @"61": make_symbolic_entry(@1, @"standard", @[ @65535, @(kVK_F16), @(0x800000) ]),
    };
    UiInputSourceHotkeys parsed = ui_parse_input_source_symbolic_hotkeys(fkeys);
    assert(parsed.entries[0].enabled && parsed.entries[0].key_code == kVK_F13 && parsed.entries[0].mods == 0u);
    assert(parsed.entries[1].enabled && parsed.entries[1].key_code == 106u && parsed.entries[1].mods == 0u);

    // Matches F16 NSEvent both with and without NSEventModifierFlagFunction.
    NSEvent *f16_fn = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:NSEventModifierFlagFunction timestamp:0 windowNumber:0 context:nil
        characters:@"\uF713" charactersIgnoringModifiers:@"\uF713" isARepeat:NO keyCode:kVK_F16];
    NSEvent *f16_plain = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:0 timestamp:0 windowNumber:0 context:nil
        characters:@"\uF713" charactersIgnoringModifiers:@"\uF713" isARepeat:NO keyCode:kVK_F16];
    assert(ui_should_forward_key_to_appkit_with_hotkeys(f16_fn.keyCode, translate_mods(f16_fn.modifierFlags), false, &parsed));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(f16_plain.keyCode, translate_mods(f16_plain.modifierFlags), false, &parsed));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_F13, 0u, false, &parsed));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_F16, UI_MOD_REPEAT, false, &parsed));

    // Shortcut recorder still captures F16/F13 instead of forwarding them.
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_F16, 0u, true, &parsed));
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_F13, 0u, true, &parsed));

    // Unbound F-keys and modified F16 stay in the panel's event queue.
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_F15, 0u, false, &parsed));
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_F16, UI_MOD_SHIFT, false, &parsed));
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_F16, UI_MOD_CMD, false, &parsed));
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_F16, 0u, false, NULL));
    assert(!ui_matches_input_source_hotkey(NULL, kVK_F16, 0u));

    // F16 stored without 0x800000 still matches an NSEvent carrying 0x800000.
    NSDictionary *f16_no_fn = @{
        @"61": make_symbolic_entry(@YES, @"standard", @[ @65535, @(kVK_F16), @0 ]),
    };
    UiInputSourceHotkeys parsed_no_fn = ui_parse_input_source_symbolic_hotkeys(f16_no_fn);
    assert(ui_matches_input_source_hotkey(&parsed_no_fn, f16_fn.keyCode, translate_mods(f16_fn.modifierFlags)));

    // Custom chords with Shift/Ctrl/Opt/Cmd (plus extraneous Function/CapsLock bits).
    NSDictionary *chords = @{
        @(60): make_symbolic_entry(@YES, @"standard", @[ @107, @(kVK_ANSI_K), @(0x40000 | 0x20000 | 0x10000) ]),
        @"61": make_symbolic_entry(@YES, @"standard", @[ @32, @(kVK_Space), @(0x100000 | 0x80000 | 0x800000) ]),
    };
    UiInputSourceHotkeys pc = ui_parse_input_source_symbolic_hotkeys(chords);
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_ANSI_K, UI_MOD_CTRL | UI_MOD_SHIFT, false, &pc));
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_ANSI_K, UI_MOD_CTRL, false, &pc));
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_ANSI_K, UI_MOD_CTRL | UI_MOD_SHIFT, true, &pc));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_Space, UI_MOD_CMD | UI_MOD_OPT, false, &pc));
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_Space, UI_MOD_CMD, false, &pc));

    // Existing dedicated keys and default Ctrl+Space / Ctrl+Opt+Space remain preserved.
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_CapsLock, 0u, false, &pc));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_CapsLock, 0u, true, &pc));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_Function, 0u, false, &pc));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(UI_MAC_KEY_GLOBE, 0u, false, &pc));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_JIS_Eisu, 0u, false, &pc));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_JIS_Kana, 0u, false, &pc));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_Space, UI_MOD_CTRL, false, &pc));
    assert(ui_should_forward_key_to_appkit_with_hotkeys(kVK_Space, UI_MOD_CTRL | UI_MOD_OPT, false, &pc));
    assert(!ui_should_forward_key_to_appkit_with_hotkeys(kVK_Space, UI_MOD_CTRL, true, &pc));

    // Disabled, missing, unset keyCode (65535), non-standard type, and malformed entries.
    assert(!ui_parse_input_source_symbolic_hotkeys(nil).entries[0].enabled);
    assert(!ui_parse_input_source_symbolic_hotkeys(@"not-a-dict").entries[1].enabled);
    assert(!ui_parse_input_source_symbolic_hotkeys(@{}).entries[0].enabled);
    assert(!ui_parse_input_source_symbolic_hotkeys(@{}).entries[1].enabled);

    NSArray *bad_entries = @[
        @"not-a-dict",
        @{},
        make_symbolic_entry(@NO, @"standard", @[ @65535, @(kVK_F16), @0 ]),
        make_symbolic_entry(@0, @"standard", @[ @65535, @(kVK_F16), @0 ]),
        make_symbolic_entry(nil, @"standard", @[ @65535, @(kVK_F16), @0 ]),
        make_symbolic_entry(@"yes", @"standard", @[ @65535, @(kVK_F16), @0 ]),
        make_symbolic_entry(@YES, @"modifier", @[ @65535, @(kVK_F16), @0 ]),
        make_symbolic_entry(@YES, nil, @[ @65535, @(kVK_F16), @0 ]),
        make_symbolic_entry(@YES, @123, @[ @65535, @(kVK_F16), @0 ]),
        make_symbolic_entry(@YES, @"standard", nil),
        make_symbolic_entry(@YES, @"standard", @"bad"),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @(kVK_F16) ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @65535, @0 ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @70000, @0 ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @(-1), @0 ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @(kVK_F16), @(-1) ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @"106", @0 ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @(kVK_F16), @"0" ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @YES, @0 ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @(kVK_F16), @NO ]),
        make_symbolic_entry(@YES, @"standard", @[ @65535, @(106.5), @0 ]),
        @{ @"enabled": @YES, @"value": @"bad" },
    ];
    for (id bad in bad_entries) {
        UiInputSourceHotkeys res = ui_parse_input_source_symbolic_hotkeys(@{ @"60": bad, @"61": bad });
        assert(!res.entries[0].enabled);
        assert(!res.entries[1].enabled);
    }

    // Unrelated symbolic hotkey IDs (e.g. Spotlight 64) are ignored.
    UiInputSourceHotkeys other = ui_parse_input_source_symbolic_hotkeys(@{
        @"64": make_symbolic_entry(@YES, @"standard", @[ @65535, @(kVK_F16), @0 ]),
    });
    assert(!ui_matches_input_source_hotkey(&other, kVK_F16, 0u));

    // keyCode 0 (kVK_ANSI_A) is valid when explicitly configured with modifiers.
    UiInputSourceHotkeys kc0 = ui_parse_input_source_symbolic_hotkeys(@{
        @"60": make_symbolic_entry(@YES, @"standard", @[ @97, @(kVK_ANSI_A), @(0x40000 | 0x80000) ]),
    });
    assert(ui_matches_input_source_hotkey(&kc0, kVK_ANSI_A, UI_MOD_CTRL | UI_MOD_OPT));
}

static void test_nsevent_cmd_modifier_query(void) {
    NSEvent *ev = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:(NSEventModifierFlagCommand | NSEventModifierFlagShift) timestamp:0
        windowNumber:0 context:nil characters:@"}" charactersIgnoringModifiers:@"}"
        isARepeat:NO keyCode:kVK_ANSI_RightBracket];
    NSString *base = [ev charactersByApplyingModifiers:NSEventModifierFlagCommand];
    if (!base.length) base = [ev charactersByApplyingModifiers:0];
    assert(base.length > 0);
    assert(translate_mods(ev.modifierFlags) == (UI_MOD_CMD | UI_MOD_SHIFT));
}

static void test_key_event_repeat_mods(void) {
    assert(UI_MOD_REPEAT == 16u);
    NSString *del = @"\x7f";
    NSEvent *fresh = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:0 timestamp:0 windowNumber:0 context:nil
        characters:del charactersIgnoringModifiers:del isARepeat:NO keyCode:kVK_Delete];
    NSEvent *held = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:0 timestamp:0 windowNumber:0 context:nil
        characters:del charactersIgnoringModifiers:del isARepeat:YES keyCode:kVK_Delete];
    NSEvent *held_cmd = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:NSEventModifierFlagCommand timestamp:0 windowNumber:0 context:nil
        characters:del charactersIgnoringModifiers:del isARepeat:YES keyCode:kVK_Delete];
    assert(ui_key_event_mods(fresh) == 0u);
    assert(ui_key_event_mods(held) == UI_MOD_REPEAT);
    assert(ui_key_event_mods(held_cmd) == (UI_MOD_CMD | UI_MOD_REPEAT));
    assert(translate_mods(held.modifierFlags) == 0u);
}

int main(void) {
    @autoreleasepool {
        UInt32 kbd_type = LMGetKbdType();
        LoadedLayout us = load_layout("com.apple.keylayout.US");
        assert(us.layout != NULL);
        test_non_latin_shortcuts(us.layout, kbd_type);
        free_layout(&us);
        test_preserves_ascii_layouts_and_plain_typing(kbd_type);
        test_ansi_fallback_and_current();
        test_number_row_digits_across_layouts(kbd_type);
        test_input_source_key_routing();
        test_symbolic_input_source_hotkeys();
        test_nsevent_cmd_modifier_query();
        test_key_event_repeat_mods();
        printf("keys_mac_test=ok\n");
    }
    return 0;
}

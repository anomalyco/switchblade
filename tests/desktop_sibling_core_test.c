// clang -std=c23 -O2 -Wall -Wextra -Werror tests/desktop_sibling_core_test.c -o /tmp/opencode/desktop_sibling_core_test
// Pure C23 tests for macOS detached-sibling AX/paste targeting and panel key-reassert rules.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "../libs/switchblade_host/mac/desktop_sibling_core.h"

static void test_mac_plan_ax_capture(void) {
    const int32_t self_pid = 100;
    const int32_t safari = 200;
    const int32_t slack = 300;

    // Normal external app frontmost: targets it and updates last_external_pid.
    SbMacCapturePlan p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = safari,
        .last_external_pid = slack, .last_external_valid = true,
    });
    assert(p.target_pid == safari && !p.over_sibling && p.update_last_ext);

    // Self or loginwindow frontmost with NO detached sibling key: falls back to last_external_pid.
    p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = self_pid,
        .last_external_pid = slack, .last_external_valid = true,
    });
    assert(p.target_pid == slack && !p.over_sibling && !p.update_last_ext);

    p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = 50, .front_is_loginwindow = true,
        .last_external_pid = slack, .last_external_valid = true,
    });
    assert(p.target_pid == slack && !p.over_sibling && !p.update_last_ext);

    // Invalid or self fallback yields no target.
    p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = self_pid,
        .last_external_pid = slack, .last_external_valid = false,
    });
    assert(p.target_pid == 0 && !p.over_sibling && !p.update_last_ext);

    // Detached sibling is key (both when frontmostApplication is self and when Accessory mode
    // still reports the prior regular app): MUST fail closed with target_pid == 0.
    p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = self_pid,
        .last_external_pid = slack, .last_external_valid = true,
        .sibling_is_key = true,
    });
    assert(p.target_pid == 0 && p.over_sibling && !p.update_last_ext);

    p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = safari,
        .last_external_pid = slack, .last_external_valid = true,
        .sibling_is_key = true,
    });
    assert(p.target_pid == 0 && p.over_sibling && !p.update_last_ext);

    // Re-show while panel is already key preserves prior over_sibling unless displaced.
    p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = safari,
        .last_external_pid = slack, .last_external_valid = true,
        .panel_already_key = true, .prev_over_sibling = true, .prev_displaced = false,
    });
    assert(p.target_pid == 0 && p.over_sibling && !p.update_last_ext);

    p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = safari,
        .last_external_pid = slack, .last_external_valid = true,
        .panel_already_key = true, .prev_over_sibling = true, .prev_displaced = true,
    });
    assert(p.target_pid == safari && !p.over_sibling && p.update_last_ext);

    // Fresh summon (panel not key, sibling not key) after a prior sibling summon captures Safari.
    p = sb_mac_plan_ax_capture((SbMacCaptureInput){
        .self_pid = self_pid, .front_pid = safari,
        .last_external_pid = slack, .last_external_valid = true,
        .panel_already_key = false, .prev_over_sibling = true,
    });
    assert(p.target_pid == safari && !p.over_sibling && p.update_last_ext);
}

static void test_mac_resolve_paste_target_pid(void) {
    const int32_t self_pid = 100;
    const int32_t safari = 200;
    const int32_t slack = 300;

    // Normal visible panel summoned over Safari.
    assert(sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = true, .self_pid = self_pid, .ax_pid = safari, .last_external_pid = slack,
    }) == safari);

    // Visible panel with empty ax_pid and NOT over sibling preserves last_external_pid fallback.
    assert(sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = true, .self_pid = self_pid, .ax_pid = 0, .last_external_pid = slack,
    }) == slack);

    // Visible panel summoned over a detached sibling: MUST refuse (0 -> copy-only), never Slack.
    assert(sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = true, .ax_over_sibling = true,
        .self_pid = self_pid, .ax_pid = 0, .front_pid = safari, .last_external_pid = slack,
    }) == 0);

    // Detached sibling currently key: MUST refuse whether panel is visible or hidden, even if
    // ax_pid / front_pid / last_external_pid point to external apps.
    assert(sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = false, .sibling_is_key = true,
        .self_pid = self_pid, .ax_pid = safari, .front_pid = safari, .last_external_pid = slack,
    }) == 0);
    assert(sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = true, .sibling_is_key = true,
        .self_pid = self_pid, .ax_pid = safari, .front_pid = safari, .last_external_pid = slack,
    }) == 0);

    // Hidden panel after a sibling summon while self is still frontmost: never resurrect Slack.
    assert(sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = false, .ax_over_sibling = true,
        .self_pid = self_pid, .ax_pid = 0, .front_pid = self_pid, .last_external_pid = slack,
    }) == 0);

    // Hidden panel after user genuinely moved to Safari (sibling no longer key): targets Safari.
    assert(sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = false, .ax_over_sibling = true, .sibling_is_key = false,
        .self_pid = self_pid, .ax_pid = 0, .front_pid = safari, .last_external_pid = slack,
    }) == safari);

    // Never returns self_pid.
    assert(sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = true, .self_pid = self_pid, .ax_pid = self_pid, .last_external_pid = self_pid,
    }) == 0);
}

static void test_mac_may_reassert_panel_key(void) {
    const int32_t self_pid = 100;
    const int32_t safari = 200;
    const int32_t chrome = 300;
    const uintptr_t sib_a = 0x5000u;
    const uintptr_t sib_b = 0x6000u;

    // Summoned over Safari: allowed over Safari or self (e.g. after modal), blocked over Chrome.
    assert(sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = safari, .active_pid = safari,
    }));
    assert(sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = safari, .active_pid = self_pid, .app_active = true,
    }));
    assert(!sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = safari, .active_pid = chrome,
    }));

    // Summoned over Safari, user clicked detached sibling: MUST NOT steal key back (even if
    // active_pid is self_pid or still Safari in Accessory mode).
    assert(!sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = safari, .active_pid = self_pid,
        .app_active = true, .cur_sibling = sib_a,
    }));
    assert(!sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = safari, .active_pid = safari,
        .app_active = true, .cur_sibling = sib_a,
    }));

    // Summoned over sib_a: retry allowed while panel has not yet become key and sib_a is still key
    // (even if Accessory-mode frontmostApplication still reports Safari).
    assert(sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = 0, .active_pid = safari,
        .app_active = true, .show_sibling = sib_a, .cur_sibling = sib_a, .panel_saw_key = false,
    }));

    // Summoned over sib_a, panel became key, then user clicked back into sib_a: MUST NOT steal.
    assert(!sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = 0, .active_pid = self_pid,
        .app_active = true, .show_sibling = sib_a, .cur_sibling = sib_a, .panel_saw_key = true,
    }));

    // Summoned over sib_a, user moved to a different sibling sib_b: MUST NOT steal.
    assert(!sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = 0, .active_pid = self_pid,
        .app_active = true, .show_sibling = sib_a, .cur_sibling = sib_b, .panel_saw_key = false,
    }));

    // Summoned over sib_a, user moved to an external app (displaced or app deactivated): refuse.
    assert(!sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = 0, .active_pid = safari,
        .app_active = false, .show_sibling = sib_a, .cur_sibling = 0u,
    }));
    assert(!sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = self_pid, .ax_pid = 0, .active_pid = self_pid,
        .app_active = true, .ax_displaced = true, .show_sibling = sib_a, .cur_sibling = 0u,
    }));
}

static void run_desktop_sibling_core_tests(void) {
    test_mac_plan_ax_capture();
    test_mac_resolve_paste_target_pid();
    test_mac_may_reassert_panel_key();
}

#ifndef SB_DESKTOP_SIBLING_CORE_TEST_EMBED
int main(void) {
    run_desktop_sibling_core_tests();
    printf("desktop_sibling_core_test: ok\n");
    return 0;
}
#endif

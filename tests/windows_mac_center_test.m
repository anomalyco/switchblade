// xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//   -Ilibs/switchblade_host/mac -framework ApplicationServices -framework CoreGraphics \
//   tests/windows_mac_center_test.m -o /tmp/test-windows-mac-center && /tmp/test-windows-mac-center
//
// Synthetic-AX unit tests for macOS Center target selection, set-frame target resolution, and
// position-only writes when size is unchanged. Never issues real Accessibility IPC or moves a window.
#include "window_target_mac.h"
#include "window_frame_write.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint32_t    wid;
    const char *role;
    const char *subrole;
    const char *parent_role;
    bool        minimized;
    bool        fullscreen;
    bool        pos_settable;
    bool        size_settable;
    CGRect      frame;
    int         pos_writes;
    int         size_writes;
    int         retains;
} FakeAxWin;

typedef struct {
    FakeAxWin *focused;
    FakeAxWin *main_win;
    FakeAxWin *windows[8];
    size_t     window_count;
    bool       has_get_wid;
    int        focused_queries;
    int        main_queries;
    int        windows_queries;
    int        detail_reads;
} FakeAxApp;

static const void *fake_retain(FakeAxWin *w) {
    if (!w) return NULL;
    w->retains++;
    return w;
}

static const void *fake_copy_focused(void *ctx) {
    FakeAxApp *app = (FakeAxApp *)ctx;
    app->focused_queries++;
    return fake_retain(app->focused);
}

static const void *fake_copy_main(void *ctx) {
    FakeAxApp *app = (FakeAxApp *)ctx;
    app->main_queries++;
    return fake_retain(app->main_win);
}

static const void *fake_copy_first_std(void *ctx) {
    FakeAxApp *app = (FakeAxApp *)ctx;
    app->windows_queries++;
    for (size_t i = 0u; i < app->window_count; i++) {
        FakeAxWin *w = app->windows[i];
        if (w && sb_win_role_is_standard(w->role, w->subrole)) {
            return fake_retain(w);
        }
    }
    return NULL;
}

static bool fake_read_attrs(void *ctx, const void *el, bool need_dialog_details,
                            SbWinTargetAttrs *out) {
    FakeAxApp *app = (FakeAxApp *)ctx;
    const FakeAxWin *w = (const FakeAxWin *)el;
    if (!w || !out) return false;
    *out = (SbWinTargetAttrs){
        .role = w->role,
        .subrole = w->subrole,
    };
    if (need_dialog_details && sb_win_role_is_dialog(w->role, w->subrole)) {
        app->detail_reads++;
        out->parent_role = w->parent_role;
        out->minimized = w->minimized;
        out->fullscreen = w->fullscreen;
        out->pos_settable = w->pos_settable;
    }
    return true;
}

static bool fake_get_wid(void *ctx, const void *el, uint32_t *out_wid) {
    const FakeAxApp *app = (const FakeAxApp *)ctx;
    const FakeAxWin *w = (const FakeAxWin *)el;
    if (!app->has_get_wid || !w || !out_wid || w->wid == 0u) return false;
    *out_wid = w->wid;
    return true;
}

static void fake_release(void *ctx, const void *el) {
    (void)ctx;
    if (!el) return;
    FakeAxWin *w = (FakeAxWin *)(uintptr_t)el;
    assert(w->retains > 0);
    w->retains--;
}

static const void *fake_find_by_wid(void *ctx, uint32_t wid32, bool exact) {
    FakeAxApp *app = (FakeAxApp *)ctx;
    FakeAxWin *first_std = NULL;
    for (size_t i = 0u; i < app->window_count; i++) {
        FakeAxWin *w = app->windows[i];
        if (!w) continue;
        if (!exact && !first_std && sb_win_role_is_standard(w->role, w->subrole)) {
            first_std = w;
        }
        if (app->has_get_wid && wid32 > 0u && wid32 < 0x80000000u && w->wid == wid32) {
            return fake_retain(w);
        }
    }
    return exact ? NULL : fake_retain(first_std);
}

static SbWinTargetIo make_target_io(FakeAxApp *app) {
    return (SbWinTargetIo){
        .ctx = app,
        .copy_focused = fake_copy_focused,
        .copy_main = fake_copy_main,
        .copy_first_standard = fake_copy_first_std,
        .read_attrs = fake_read_attrs,
        .get_wid = fake_get_wid,
        .release = fake_release,
    };
}

static bool fake_frame_read(void *ctx, CGPoint *out_pt, CGSize *out_sz) {
    const FakeAxWin *w = (const FakeAxWin *)ctx;
    *out_pt = w->frame.origin;
    *out_sz = w->frame.size;
    return true;
}

static bool fake_frame_set_pos(void *ctx, CGPoint pt) {
    FakeAxWin *w = (FakeAxWin *)ctx;
    w->pos_writes++;
    if (!w->pos_settable) return false;
    w->frame.origin = pt;
    return true;
}

static bool fake_frame_set_size(void *ctx, CGSize sz) {
    FakeAxWin *w = (FakeAxWin *)ctx;
    w->size_writes++;
    if (!w->size_settable) return false;
    w->frame.size = sz;
    return true;
}

static CGRect center_on(CGRect vis, CGSize sz) {
    return CGRectMake(round(vis.origin.x + (vis.size.width - sz.width) * 0.5),
                      round(vis.origin.y + (vis.size.height - sz.height) * 0.5),
                      sz.width, sz.height);
}

// Runs the select -> resolve -> apply pipeline for Center on a synthetic app and display.
static bool run_fake_center(FakeAxApp *app, CGRect disp, CGRect vis, FakeAxWin **out_moved) {
    if (out_moved) *out_moved = NULL;
    SbWinTargetIo tio = make_target_io(app);
    uint32_t wid = 0u;
    const void *sel = sb_win_select_target(&tio, SB_WIN_TARGET_CENTER, &wid);
    if (!sel) return false;
    CGRect cur = ((const FakeAxWin *)sel)->frame;
    fake_release(app, sel);

    CGRect dst = center_on(vis, cur.size);
    const void *target = sb_win_resolve_set_target(
        &tio, wid, app->has_get_wid, SB_WIN_TARGET_CENTER, fake_find_by_wid);
    if (!target) return false;
    FakeAxWin *w = (FakeAxWin *)(uintptr_t)target;
    SbWinFrameIo fio = {
        .ctx = w,
        .read_frame = fake_frame_read,
        .set_pos = fake_frame_set_pos,
        .set_size = fake_frame_set_size,
    };
    bool ok = sb_win_apply_frame_mode(&fio, dst, &disp, 1u, false);
    fake_release(app, target);
    if (out_moved) *out_moved = w;
    return ok;
}

static FakeAxWin make_std_win(uint32_t wid, CGRect frame, bool resizable) {
    return (FakeAxWin){
        .wid = wid,
        .role = "AXWindow",
        .subrole = "AXStandardWindow",
        .parent_role = "AXApplication",
        .pos_settable = true,
        .size_settable = resizable,
        .frame = frame,
    };
}

static FakeAxWin make_dialog(uint32_t wid, CGRect frame, bool movable, bool resizable) {
    return (FakeAxWin){
        .wid = wid,
        .role = "AXWindow",
        .subrole = "AXDialog",
        .parent_role = "AXApplication",
        .pos_settable = movable,
        .size_settable = resizable,
        .frame = frame,
    };
}

static void test_center_fixed_and_resizable_dialog_with_main(void) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect vis = CGRectMake(0, 25, 1440, 805);
    CGRect main_start = CGRectMake(60, 80, 900, 600);
    CGRect dlg_start = CGRectMake(120, 140, 320, 240);
    CGRect dlg_expected = center_on(vis, dlg_start.size);

    for (int resizable = 0; resizable < 2; resizable++) {
        FakeAxWin main_w = make_std_win(101u, main_start, true);
        FakeAxWin dlg = make_dialog(202u, dlg_start, true, resizable != 0);
        FakeAxApp app = {
            .focused = &dlg,
            .main_win = &main_w,
            .windows = { &main_w, &dlg },
            .window_count = 2u,
            .has_get_wid = true,
        };
        FakeAxWin *moved = NULL;
        assert(run_fake_center(&app, disp, vis, &moved));
        assert(moved == &dlg);
        assert(CGRectEqualToRect(dlg.frame, dlg_expected));
        assert(dlg.pos_writes == 1);
        assert(dlg.size_writes == 0);
        assert(CGRectEqualToRect(main_w.frame, main_start));
        assert(main_w.pos_writes == 0 && main_w.size_writes == 0);
        assert(app.main_queries == 0 && app.windows_queries == 0);
        assert(dlg.retains == 0 && main_w.retains == 0);
    }
}

static void test_center_dialog_without_main_and_variants(void) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect vis = CGRectMake(0, 25, 1440, 805);

    // No main window, with a standard sibling.
    FakeAxWin sib = make_std_win(105u, CGRectMake(40, 60, 800, 500), true);
    FakeAxWin dlg1 = make_dialog(205u, CGRectMake(50, 90, 300, 200), true, false);
    FakeAxApp with_sib = {
        .focused = &dlg1,
        .main_win = NULL,
        .windows = { &sib, &dlg1 },
        .window_count = 2u,
        .has_get_wid = true,
    };
    FakeAxWin *moved = NULL;
    assert(run_fake_center(&with_sib, disp, vis, &moved));
    assert(moved == &dlg1 && dlg1.pos_writes == 1 && dlg1.size_writes == 0);
    assert(sib.pos_writes == 0 && sib.size_writes == 0);
    assert(with_sib.windows_queries == 0);
    assert(dlg1.retains == 0 && sib.retains == 0);

    // No main window, no standard siblings, nil parent, and AXSystemDialog subrole.
    FakeAxWin dlg2 = make_dialog(206u, CGRectMake(50, 90, 300, 200), true, false);
    dlg2.parent_role = NULL;
    FakeAxApp alone = {
        .focused = &dlg2,
        .windows = { &dlg2 },
        .window_count = 1u,
        .has_get_wid = true,
    };
    assert(run_fake_center(&alone, disp, vis, &moved));
    assert(moved == &dlg2 && dlg2.pos_writes == 1 && dlg2.size_writes == 0);
    assert(dlg2.retains == 0);

    FakeAxWin sys_dlg = make_dialog(207u, CGRectMake(50, 90, 340, 220), true, false);
    sys_dlg.subrole = "AXSystemDialog";
    FakeAxApp sys_app = {
        .focused = &sys_dlg,
        .main_win = &sib,
        .windows = { &sib, &sys_dlg },
        .window_count = 2u,
        .has_get_wid = true,
    };
    assert(run_fake_center(&sys_app, disp, vis, &moved));
    assert(moved == &sys_dlg && sys_dlg.pos_writes == 1 && sys_dlg.size_writes == 0);
    assert(sib.pos_writes == 0 && sys_dlg.retains == 0 && sib.retains == 0);
}

static void assert_center_blocks(FakeAxWin focused) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect vis = CGRectMake(0, 25, 1440, 805);
    CGRect main_start = CGRectMake(80, 100, 900, 600);
    FakeAxWin main_w = make_std_win(101u, main_start, true);
    FakeAxApp app = {
        .focused = &focused,
        .main_win = &main_w,
        .windows = { &main_w, &focused },
        .window_count = 2u,
        .has_get_wid = true,
    };
    FakeAxWin *moved = NULL;
    assert(!run_fake_center(&app, disp, vis, &moved));
    assert(moved == NULL);
    assert(app.main_queries == 0 && app.windows_queries == 0);
    assert(CGRectEqualToRect(main_w.frame, main_start));
    assert(main_w.pos_writes == 0 && main_w.size_writes == 0);
    assert(focused.pos_writes == 0 && focused.size_writes == 0);
    assert(focused.retains == 0 && main_w.retains == 0);
}

static void test_center_blocks_immovable_and_attached_panels(void) {
    CGRect f = CGRectMake(120, 140, 320, 240);

    // Immovable AXDialog (AXPosition not settable).
    assert_center_blocks(make_dialog(202u, f, false, false));

    // Attached AXDialog whose AXParent is an AXWindow.
    FakeAxWin attached_dlg = make_dialog(203u, f, true, false);
    attached_dlg.parent_role = "AXWindow";
    assert_center_blocks(attached_dlg);

    // Attached AXSheet and AXDrawer (both as AXWindow subrole and as direct role).
    FakeAxWin sheet_sub = make_dialog(204u, f, true, false);
    sheet_sub.subrole = "AXSheet";
    assert_center_blocks(sheet_sub);

    FakeAxWin sheet_role = make_dialog(205u, f, true, false);
    sheet_role.role = "AXSheet";
    sheet_role.subrole = "";
    assert_center_blocks(sheet_role);

    FakeAxWin drawer_sub = make_dialog(206u, f, true, false);
    drawer_sub.subrole = "AXDrawer";
    assert_center_blocks(drawer_sub);

    FakeAxWin drawer_role = make_dialog(207u, f, true, false);
    drawer_role.role = "AXDrawer";
    drawer_role.subrole = "";
    assert_center_blocks(drawer_role);

    // Minimized and fullscreen AXDialog must not move or fall through to the main window.
    FakeAxWin min_dlg = make_dialog(208u, f, true, false);
    min_dlg.minimized = true;
    assert_center_blocks(min_dlg);

    FakeAxWin fs_dlg = make_dialog(209u, f, true, false);
    fs_dlg.fullscreen = true;
    assert_center_blocks(fs_dlg);
}

static void test_center_fixed_size_standard_window(void) {
    CGRect disp = CGRectMake(0, 0, 1440, 900);
    CGRect vis = CGRectMake(0, 25, 1440, 805);
    FakeAxWin fixed_std = make_std_win(110u, CGRectMake(90, 110, 480, 360), false);
    FakeAxApp app = {
        .focused = &fixed_std,
        .main_win = &fixed_std,
        .windows = { &fixed_std },
        .window_count = 1u,
        .has_get_wid = true,
    };
    FakeAxWin *moved = NULL;
    assert(run_fake_center(&app, disp, vis, &moved));
    assert(moved == &fixed_std);
    assert(CGRectEqualToRect(fixed_std.frame, center_on(vis, CGSizeMake(480, 360))));
    assert(fixed_std.pos_writes == 1 && fixed_std.size_writes == 0);
    // Standard windows skip extra dialog-only AX reads.
    assert(app.detail_reads == 0);
    assert(fixed_std.retains == 0);
}

static void test_standard_mode_keeps_strict_rule(void) {
    FakeAxWin main_w = make_std_win(101u, CGRectMake(60, 80, 900, 600), true);
    FakeAxWin sib = make_std_win(102u, CGRectMake(70, 90, 800, 500), true);
    FakeAxWin dlg = make_dialog(202u, CGRectMake(120, 140, 320, 240), true, false);

    // With main window: non-Center (e.g. LeftHalf) keeps selecting main_w.
    FakeAxApp app = {
        .focused = &dlg,
        .main_win = &main_w,
        .windows = { &sib, &main_w, &dlg },
        .window_count = 3u,
        .has_get_wid = true,
    };
    SbWinTargetIo io = make_target_io(&app);
    uint32_t wid = 0u;
    const void *sel = sb_win_select_target(&io, SB_WIN_TARGET_STANDARD, &wid);
    assert(sel == &main_w && wid == 101u && app.detail_reads == 0);
    fake_release(&app, sel);

    // Without main window: falls through to first standard sibling.
    app.main_win = NULL;
    sel = sb_win_select_target(&io, SB_WIN_TARGET_STANDARD, &wid);
    assert(sel == &sib && wid == 102u);
    fake_release(&app, sel);

    // Without main or standard siblings: returns NULL.
    app.windows[0] = &dlg;
    app.window_count = 1u;
    sel = sb_win_select_target(&io, SB_WIN_TARGET_STANDARD, &wid);
    assert(sel == NULL && wid == 0u);

    // Non-window focused element (e.g. Finder Desktop AXScrollArea) still skips in Center mode.
    FakeAxWin desktop = { .wid = 0u, .role = "AXScrollArea", .subrole = "" };
    app.focused = &desktop;
    app.main_win = &main_w;
    sel = sb_win_select_target(&io, SB_WIN_TARGET_CENTER, &wid);
    assert(sel == &main_w && wid == 101u);
    fake_release(&app, sel);

    assert(main_w.retains == 0 && sib.retains == 0 && dlg.retains == 0 && desktop.retains == 0);
}

static void test_resolve_set_target_race_and_no_wid(void) {
    FakeAxWin main_w = make_std_win(101u, CGRectMake(60, 80, 900, 600), true);
    FakeAxWin dlg = make_dialog(202u, CGRectMake(120, 140, 320, 240), true, false);

    // Dialog dismissed between metrics_read and set_frame: Center must not move main_w.
    FakeAxApp closed = {
        .focused = &main_w,
        .main_win = &main_w,
        .windows = { &main_w },
        .window_count = 1u,
        .has_get_wid = true,
    };
    SbWinTargetIo cio = make_target_io(&closed);
    assert(sb_win_resolve_set_target(&cio, 202u, true, SB_WIN_TARGET_CENTER, fake_find_by_wid) == NULL);

    // Standard mode preserves its existing fallback to first standard window.
    const void *std_res = sb_win_resolve_set_target(&cio, 202u, true, SB_WIN_TARGET_STANDARD, fake_find_by_wid);
    assert(std_res == &main_w);
    fake_release(&closed, std_res);

    // When _AXUIElementGetWindow is unavailable (wid == 0), Center still targets the focused
    // movable dialog and blocks on an immovable dialog instead of moving main_w.
    FakeAxApp no_wid = {
        .focused = &dlg,
        .main_win = &main_w,
        .windows = { &main_w, &dlg },
        .window_count = 2u,
        .has_get_wid = false,
    };
    SbWinTargetIo nio = make_target_io(&no_wid);
    const void *dlg_res = sb_win_resolve_set_target(&nio, 0u, false, SB_WIN_TARGET_CENTER, fake_find_by_wid);
    assert(dlg_res == &dlg);
    fake_release(&no_wid, dlg_res);

    dlg.pos_settable = false;
    assert(sb_win_resolve_set_target(&nio, 0u, false, SB_WIN_TARGET_CENTER, fake_find_by_wid) == NULL);

    assert(main_w.retains == 0 && dlg.retains == 0);
}

int main(void) {
    test_center_fixed_and_resizable_dialog_with_main();
    test_center_dialog_without_main_and_variants();
    test_center_blocks_immovable_and_attached_panels();
    test_center_fixed_size_standard_window();
    test_standard_mode_keeps_strict_rule();
    test_resolve_set_target_race_and_no_wid();
    printf("windows_mac_center_test: PASSED\n");
    return 0;
}

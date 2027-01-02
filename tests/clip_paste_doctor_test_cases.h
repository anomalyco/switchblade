// Unit tests for GNOME/KDE Wayland paste-tool selection and --doctor clipboard/paste-back
// readiness diagnostics (#2449). Included by tests/clip_paste_linux_test.c.

static void test_gnome_kde_paste_and_doctor_status(const char *root) {
    char bin_empty[256], bin_wt[256], bin_both[256], bin_yd[256], bin_x11[256], bin_xsel[256];
    char bin_wlc[256], bin_wlp[256], sock_path[256], clip[256], paste[256];
    snprintf(bin_empty, sizeof(bin_empty), "%s/doc_empty", root);
    snprintf(bin_wt, sizeof(bin_wt), "%s/doc_wt", root);
    snprintf(bin_both, sizeof(bin_both), "%s/doc_both", root);
    snprintf(bin_yd, sizeof(bin_yd), "%s/doc_yd", root);
    snprintf(bin_x11, sizeof(bin_x11), "%s/doc_x11", root);
    snprintf(bin_xsel, sizeof(bin_xsel), "%s/doc_xsel", root);
    snprintf(bin_wlc, sizeof(bin_wlc), "%s/doc_wlc", root);
    snprintf(bin_wlp, sizeof(bin_wlp), "%s/doc_wlp", root);
    snprintf(sock_path, sizeof(sock_path), "%s/doc_yd.sock", root);
    CHECK(mkdir(bin_empty, 0700) == 0);
    CHECK(mkdir(bin_wt, 0700) == 0);
    CHECK(mkdir(bin_both, 0700) == 0);
    CHECK(mkdir(bin_yd, 0700) == 0);
    CHECK(mkdir(bin_x11, 0700) == 0);
    CHECK(mkdir(bin_xsel, 0700) == 0);
    CHECK(mkdir(bin_wlc, 0700) == 0);
    CHECK(mkdir(bin_wlp, 0700) == 0);

    static const char *const kNoop = "#!/bin/sh\nexit 0\n";
    write_script(bin_wt, "wtype", kNoop);
    write_script(bin_wt, "wl-copy", kNoop);
    write_script(bin_wt, "wl-paste", kNoop);
    write_script(bin_both, "wtype", kNoop);
    write_script(bin_both, "ydotool", kNoop);
    write_script(bin_both, "wl-copy", kNoop);
    write_script(bin_both, "wl-paste", kNoop);
    write_script(bin_yd, "ydotool", kNoop);
    write_script(bin_x11, "xclip", kNoop);
    write_script(bin_x11, "xdotool", kNoop);
    write_script(bin_xsel, "xsel", kNoop);
    write_script(bin_wlc, "wl-copy", kNoop);
    write_script(bin_wlp, "wl-paste", kNoop);

    // No display environment.
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("DISPLAY");
    unsetenv("XDG_CURRENT_DESKTOP");
    unsetenv("XDG_SESSION_DESKTOP");
    setenv("PATH", bin_empty, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    os_lin_format_paste_status(paste, sizeof(paste));
    CHECK(strcmp(clip, "unavailable (no WAYLAND_DISPLAY or DISPLAY)") == 0);
    CHECK(strcmp(paste, "unavailable (no WAYLAND_DISPLAY or DISPLAY)") == 0);

    // GNOME (ubuntu:GNOME) and KDE Wayland skip wtype even when installed alongside ydotool.
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    setenv("YDOTOOL_SOCKET", sock_path, 1);
    static const char *const kNoWtype[][2] = {
        { "ubuntu:GNOME", "GNOME" },
        { "GNOME", "GNOME" },
        { "KDE", "KDE" },
        { "COSMIC:GNOME", "COSMIC" },
    };
    for (size_t i = 0; i < sizeof(kNoWtype) / sizeof(kNoWtype[0]); i++) {
        setenv("XDG_CURRENT_DESKTOP", kNoWtype[i][0], 1);

        setenv("PATH", bin_empty, 1);
        CHECK(pick_paste_tool() == PASTE_TOOL_NONE);
        os_lin_format_paste_status(paste, sizeof(paste));
        CHECK(strstr(paste, "install ydotool") != NULL && strstr(paste, kNoWtype[i][1]) != NULL);

        setenv("PATH", bin_wt, 1);
        CHECK(pick_paste_tool() == PASTE_TOOL_NONE);
        os_lin_format_paste_status(paste, sizeof(paste));
        CHECK(strstr(paste, "wtype is unsupported on ") != NULL && strstr(paste, kNoWtype[i][1]) != NULL);

        // Both wtype and ydotool present, but ydotoold socket is not running.
        setenv("PATH", bin_both, 1);
        CHECK(pick_paste_tool() == PASTE_TOOL_NONE);
        os_lin_format_paste_status(paste, sizeof(paste));
        CHECK(strstr(paste, "ydotoold socket unreachable") != NULL && strstr(paste, sock_path) != NULL);

        // Live ydotoold socket selects ydotool over wtype.
        int dfd = bind_unix_sock(sock_path, SOCK_DGRAM);
        CHECK(pick_paste_tool() == PASTE_TOOL_YDOTOOL);
        os_lin_format_paste_status(paste, sizeof(paste));
        CHECK(strcmp(paste, "ready (ydotool)") == 0);
        close(dfd);
        unlink(sock_path);
    }

    // XDG_SESSION_DESKTOP=plasma fallback applies only when XDG_CURRENT_DESKTOP is unset/empty.
    unsetenv("XDG_CURRENT_DESKTOP");
    setenv("XDG_SESSION_DESKTOP", "plasma", 1);
    setenv("PATH", bin_wt, 1);
    CHECK(pick_paste_tool() == PASTE_TOOL_NONE);
    setenv("XDG_CURRENT_DESKTOP", "sway", 1);
    CHECK(pick_paste_tool() == PASTE_TOOL_WTYPE);
    os_lin_format_paste_status(paste, sizeof(paste));
    CHECK(strcmp(paste, "ready (wtype)") == 0);
    unsetenv("XDG_SESSION_DESKTOP");

    // Empty YDOTOOL_SOCKET reports invalid socket config on GNOME Wayland.
    setenv("XDG_CURRENT_DESKTOP", "GNOME", 1);
    setenv("PATH", bin_both, 1);
    setenv("YDOTOOL_SOCKET", "", 1);
    os_lin_format_paste_status(paste, sizeof(paste));
    CHECK(strstr(paste, "YDOTOOL_SOCKET/XDG_RUNTIME_DIR invalid") != NULL);
    setenv("YDOTOOL_SOCKET", sock_path, 1);

    // Other Wayland (Sway/Hyprland): missing tools, and ydotool without ydotoold warns in doctor.
    setenv("XDG_CURRENT_DESKTOP", "Hyprland", 1);
    setenv("PATH", bin_empty, 1);
    CHECK(pick_paste_tool() == PASTE_TOOL_NONE);
    os_lin_format_paste_status(paste, sizeof(paste));
    CHECK(strcmp(paste, "missing (install wtype, or ydotool with ydotoold)") == 0);
    setenv("PATH", bin_yd, 1);
    CHECK(pick_paste_tool() == PASTE_TOOL_YDOTOOL);
    os_lin_format_paste_status(paste, sizeof(paste));
    CHECK(strstr(paste, "ydotoold socket unreachable") != NULL);

    // Wayland clipboard readiness: full, partial, XWayland fallback, and missing.
    setenv("PATH", bin_wt, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    CHECK(strcmp(clip, "ready (wl-clipboard)") == 0);
    setenv("PATH", bin_wlc, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    CHECK(strstr(clip, "missing wl-paste") != NULL && strstr(clip, "wl-clipboard") != NULL);
    setenv("PATH", bin_wlp, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    CHECK(strstr(clip, "missing wl-copy") != NULL && strstr(clip, "wl-clipboard") != NULL);
    setenv("PATH", bin_empty, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    CHECK(strstr(clip, "install wl-clipboard") != NULL);
    setenv("DISPLAY", ":0", 1);
    setenv("PATH", bin_x11, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    CHECK(strstr(clip, "xclip via XWayland") != NULL && strstr(clip, "wl-clipboard") != NULL);
    setenv("PATH", bin_xsel, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    CHECK(strstr(clip, "xsel write-only via XWayland") != NULL);

    // X11 clipboard and paste-back readiness.
    unsetenv("WAYLAND_DISPLAY");
    setenv("DISPLAY", ":0", 1);
    setenv("XDG_CURRENT_DESKTOP", "GNOME", 1);
    setenv("PATH", bin_x11, 1);
    CHECK(pick_paste_tool() == PASTE_TOOL_XDOTOOL);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    os_lin_format_paste_status(paste, sizeof(paste));
    CHECK(strcmp(clip, "ready (xclip)") == 0);
    CHECK(strcmp(paste, "ready (xdotool)") == 0);

    setenv("PATH", bin_xsel, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    os_lin_format_paste_status(paste, sizeof(paste));
    CHECK(strstr(clip, "xsel write-only") != NULL);
    CHECK(strcmp(paste, "missing (install xdotool for X11)") == 0);

    setenv("PATH", bin_empty, 1);
    os_lin_format_clipboard_status(clip, sizeof(clip));
    CHECK(strcmp(clip, "missing (install xclip)") == 0);

    // Doctor printer emits wl-paste, ydotool, xsel, clipboard, and paste-back lines.
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    unsetenv("DISPLAY");
    setenv("XDG_CURRENT_DESKTOP", "ubuntu:GNOME", 1);
    setenv("PATH", bin_both, 1);
    char doc_buf[1024] = { 0 };
    FILE *mf = fmemopen(doc_buf, sizeof(doc_buf) - 1u, "w");
    CHECK(mf != NULL);
    os_lin_print_doctor_clip_paste(mf);
    fclose(mf);
    CHECK(strstr(doc_buf, "wl-copy=1 wl-paste=1 wtype=1 ydotool=1 xclip=0 xsel=0 xdotool=0") != NULL);
    CHECK(strstr(doc_buf, "  clipboard       : ready (wl-clipboard)\n") != NULL);
    CHECK(strstr(doc_buf, "  paste-back      : unavailable (ydotool found, ydotoold socket unreachable") != NULL);

    unsetenv("WAYLAND_DISPLAY");
    unsetenv("DISPLAY");
    unsetenv("XDG_CURRENT_DESKTOP");
    unsetenv("XDG_SESSION_DESKTOP");
    unsetenv("YDOTOOL_SOCKET");
    printf("PASS test_gnome_kde_paste_and_doctor_status\n");
}

// Additional unit tests included by tests/os_linux_test.c (#113, #114, #115, #133, #143, #144).
#pragma once

static int     g_color_events = 0;
static int32_t g_color_menu   = 0;
static int32_t g_color_val    = 0;

static void wait_color_event(int prev, int32_t *menu_out, int32_t *val_out) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 5;
    pthread_mutex_lock(&g_ev_mu);
    while (g_color_events <= prev) {
        int rc = pthread_cond_timedwait(&g_ev_cv, &g_ev_mu, &ts);
        CHECK(rc == 0);
    }
    *menu_out = g_color_menu;
    *val_out = g_color_val;
    pthread_mutex_unlock(&g_ev_mu);
}

// ---- #113 & #133: Clipboard MIME priority & dedup hash resets ----
static void test_clip_mime_and_recopy(const char *root) {
    char bin[256], imgs[256], png[256], logp[256], script[1024];
    snprintf(bin, sizeof(bin), "%s/mbin", root);
    snprintf(imgs, sizeof(imgs), "%s/mimgs", root);
    snprintf(png, sizeof(png), "%s/small.png", root);
    snprintf(logp, sizeof(logp), "%s/wl.log", root);
    CHECK(mkdir(bin, 0700) == 0);
    CHECK(mkdir(imgs, 0700) == 0);
    write_fake_png(png, 64u, 12, 34);

    // Fake wl-paste driven by SB_TYPES, SB_TEXT, SB_PNG, SB_EMPTY.
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "if [ \"$1\" = \"--list-types\" ]; then\n"
             "  if [ -n \"$SB_EMPTY\" ]; then exit 1; fi\n"
             "  printf '%%b' \"$SB_TYPES\"\n"
             "  exit 0\n"
             "fi\n"
             "printf '%%s\\n' \"$*\" >> '%s'\n"
             "case \"$*\" in\n"
             "  *image/png*) exec /bin/cat \"$SB_PNG\" ;;\n"
             "  *text/plain*|*UTF8_STRING*) printf '%%s' \"$SB_TEXT\" ;;\n"
             "  *) printf '<img src=bad>' ;;\n"
             "esac\n", logp);
    write_script(bin, "wl-paste", script);
    setenv("PATH", bin, 1);
    setenv("WAYLAND_DISPLAY", "wayland-test-none", 1);
    unsetenv("DISPLAY");
    unsetenv("SB_EMPTY");
    setenv("SB_PNG", png, 1);

    uint8_t buf[512], out[512];
    char logbuf[1024];

    // #113: image/png + text/html (no text/plain) is NOT read as text; image poll records the PNG.
    setenv("SB_TYPES", "text/html\\ntext/_moz_htmlcontext\\nimage/png\\n", 1);
    setenv("SB_TEXT", "", 1);
    unlink(logp);
    sleep_ms(140);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);
    CHECK(read_file_str(logp, logbuf, sizeof(logbuf)) == 0u);
    uint64_t n = switchblade_mac_clipboard_poll_image(1, (const uint8_t *)imgs, strlen(imgs), out, sizeof(out));
    CHECK(n > 0);
    out[n] = '\0';
    CHECK(strstr((char *)out, "\t12\t34\t64") != NULL);

    // #113: text/plain;charset=utf-8 + text/html requests explicit plain-text MIME type.
    setenv("SB_TYPES", "text/html\\ntext/plain\\ntext/plain;charset=utf-8\\n", 1);
    setenv("SB_TEXT", "first", 1);
    unlink(logp);
    sleep_ms(140);
    n = switchblade_mac_clipboard_poll(1, buf, sizeof(buf));
    CHECK(n == 5u && memcmp(buf, "first", 5) == 0);
    CHECK(read_file_str(logp, logbuf, sizeof(logbuf)) > 0);
    CHECK(strstr(logbuf, "--type text/plain;charset=utf-8") != NULL);

    // Same text without any intervening change is deduplicated.
    sleep_ms(140);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);

    // #133: text -> image -> same text records the text again (and the image again!).
    setenv("SB_TYPES", "image/png\\n", 1);
    sleep_ms(140);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);
    CHECK(switchblade_mac_clipboard_poll_image(1, (const uint8_t *)imgs, strlen(imgs), out, sizeof(out)) > 0u);

    setenv("SB_TYPES", "text/plain\\n", 1);
    setenv("SB_TEXT", "first", 1);
    sleep_ms(140);
    n = switchblade_mac_clipboard_poll(1, buf, sizeof(buf));
    CHECK(n == 5u && memcmp(buf, "first", 5) == 0);

    // #133: text -> empty clipboard -> same text records the text again.
    setenv("SB_EMPTY", "1", 1);
    sleep_ms(140);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);
    unsetenv("SB_EMPTY");
    sleep_ms(140);
    n = switchblade_mac_clipboard_poll(1, buf, sizeof(buf));
    CHECK(n == 5u && memcmp(buf, "first", 5) == 0);

    // #133: text -> concealed secret -> same text records the text again (never the secret).
    setenv("SB_TYPES", "text/plain\\nx-kde-passwordManagerHint\\n", 1);
    setenv("SB_TEXT", "top-secret", 1);
    sleep_ms(140);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);
    setenv("SB_TYPES", "text/plain\\n", 1);
    setenv("SB_TEXT", "first", 1);
    sleep_ms(140);
    n = switchblade_mac_clipboard_poll(1, buf, sizeof(buf));
    CHECK(n == 5u && memcmp(buf, "first", 5) == 0);

    // #113 + #133: simultaneous text/plain + image/png does not ping-pong or double-record.
    setenv("SB_TYPES", "text/plain\\nimage/png\\n", 1);
    setenv("SB_TEXT", "cell", 1);
    sleep_ms(140);
    n = switchblade_mac_clipboard_poll(1, buf, sizeof(buf));
    CHECK(n == 4u && memcmp(buf, "cell", 4) == 0);
    sleep_ms(140);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);
    CHECK(switchblade_mac_clipboard_poll_image(1, (const uint8_t *)imgs, strlen(imgs), out, sizeof(out)) == 0u);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);

    // Empty text/plain alongside image/png falls through to the PNG.
    setenv("SB_TEXT", "", 1);
    sleep_ms(140);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);
    CHECK(switchblade_mac_clipboard_poll_image(1, (const uint8_t *)imgs, strlen(imgs), out, sizeof(out)) > 0u);

    // #113: text/uri-list alone is not recorded as plain text.
    setenv("SB_TYPES", "text/uri-list\\n", 1);
    sleep_ms(140);
    CHECK(switchblade_mac_clipboard_poll(1, buf, sizeof(buf)) == 0u);

    unsetenv("SB_TYPES");
    unsetenv("SB_TEXT");
    unsetenv("SB_PNG");
    printf("PASS test_clip_mime_and_recopy\n");
}

// ---- #114: Session-aware Color Picker & fallback ----
static void test_color_picker(const char *root) {
    char bin[256], rt[256], hdir[256], hsock[256], logp[256], script[512];
    snprintf(bin, sizeof(bin), "%s/cpbin", root);
    snprintf(rt, sizeof(rt), "%s/cprt", root);
    snprintf(hdir, sizeof(hdir), "%s/hypr/inst1", rt);
    snprintf(hsock, sizeof(hsock), "%s/.socket.sock", hdir);
    snprintf(logp, sizeof(logp), "%s/cp.log", root);
    CHECK(mkdir(bin, 0700) == 0);
    CHECK(os_lin_mkdir_p_0700(hdir));

    snprintf(script, sizeof(script),
             "#!/bin/sh\nprintf 'hp:%%s\\n' \"$*\" >> '%s'\n"
             "if [ -n \"$SB_HP_OK\" ]; then echo '#112233'; exit 0; fi\n"
             "if [ -n \"$SB_HP_CANCEL\" ]; then exit 0; fi\n"
             "exit 1\n", logp);
    write_script(bin, "hyprpicker", script);
    snprintf(script, sizeof(script),
             "#!/bin/sh\nprintf 'zn\\n' >> '%s'\n"
             "if [ -n \"$SB_ZN_CANCEL\" ]; then exit 1; fi\n"
             "echo 'rgb(17, 34, 51)'\n", logp);
    write_script(bin, "zenity", script);

    setenv("PATH", bin, 1);
    setenv("XDG_RUNTIME_DIR", rt, 1);
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    unsetenv("XDG_CURRENT_DESKTOP");
    unsetenv("SB_HP_OK");
    unsetenv("SB_HP_CANCEL");
    unsetenv("SB_ZN_CANCEL");

    int32_t menu = 0, val = 0;
    char logbuf[256];

    // Non-Hyprland Wayland: skips hyprpicker, uses zenity, parses rgb(r, g, b).
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    unsetenv("DISPLAY");
    unlink(logp);
    int prev = g_color_events;
    CHECK(switchblade_mac_pick_color(1) == 1u);
    wait_color_event(prev, &menu, &val);
    CHECK(menu == GUI2_MENU_COLOR_PICKED && val == 0x112233);
    CHECK(read_file_str(logp, logbuf, sizeof(logbuf)) > 0);
    CHECK(strcmp(logbuf, "zn\n") == 0);

    // X11 with stale HYPRLAND_INSTANCE_SIGNATURE (no socket, no Wayland): skips hyprpicker.
    unsetenv("WAYLAND_DISPLAY");
    setenv("XDG_SESSION_TYPE", "x11", 1);
    setenv("DISPLAY", ":99", 1);
    setenv("HYPRLAND_INSTANCE_SIGNATURE", "inst1", 1);
    unlink(logp);
    prev = g_color_events;
    CHECK(switchblade_mac_pick_color(1) == 1u);
    wait_color_event(prev, &menu, &val);
    CHECK(menu == GUI2_MENU_COLOR_PICKED && val == 0x112233);
    CHECK(read_file_str(logp, logbuf, sizeof(logbuf)) > 0 && strcmp(logbuf, "zn\n") == 0);

    // Hyprland with real socket: runs hyprpicker WITHOUT -n; if it fails (exit 1), falls back to zenity.
    int sfd = bind_unix(hsock);
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    unlink(logp);
    prev = g_color_events;
    CHECK(switchblade_mac_pick_color(1) == 1u);
    wait_color_event(prev, &menu, &val);
    CHECK(menu == GUI2_MENU_COLOR_PICKED && val == 0x112233);
    CHECK(read_file_str(logp, logbuf, sizeof(logbuf)) > 0);
    CHECK(strcmp(logbuf, "hp:\nzn\n") == 0);

    // Hyprland success: uses hyprpicker directly without -n and does not invoke zenity.
    setenv("SB_HP_OK", "1", 1);
    unlink(logp);
    prev = g_color_events;
    CHECK(switchblade_mac_pick_color(1) == 1u);
    wait_color_event(prev, &menu, &val);
    CHECK(menu == GUI2_MENU_COLOR_PICKED && val == 0x112233);
    CHECK(read_file_str(logp, logbuf, sizeof(logbuf)) > 0 && strcmp(logbuf, "hp:\n") == 0);
    unsetenv("SB_HP_OK");

    // Hyprland user cancel (exit 0, empty stdout): does NOT fall through to zenity.
    setenv("SB_HP_CANCEL", "1", 1);
    unlink(logp);
    prev = g_color_events;
    CHECK(switchblade_mac_pick_color(1) == 1u);
    wait_color_event(prev, &menu, &val);
    CHECK(menu == GUI2_MENU_COLOR_CANCELLED);
    CHECK(read_file_str(logp, logbuf, sizeof(logbuf)) > 0 && strcmp(logbuf, "hp:\n") == 0);
    unsetenv("SB_HP_CANCEL");

    // Dialog cancel (zenity exit 1): stops and does not launch gpick.
    close(sfd);
    unlink(hsock);
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    snprintf(script, sizeof(script), "#!/bin/sh\nprintf 'gp\\n' >> '%s'\necho '#abcdef'\n", logp);
    write_script(bin, "gpick", script);
    setenv("SB_ZN_CANCEL", "1", 1);
    unlink(logp);
    prev = g_color_events;
    CHECK(switchblade_mac_pick_color(1) == 1u);
    wait_color_event(prev, &menu, &val);
    CHECK(menu == GUI2_MENU_COLOR_CANCELLED);
    CHECK(read_file_str(logp, logbuf, sizeof(logbuf)) > 0 && strcmp(logbuf, "zn\n") == 0);
    unsetenv("SB_ZN_CANCEL");
    unsetenv("XDG_SESSION_TYPE");
    printf("PASS test_color_picker\n");
}

// ---- #115, #143, #144: $TERMINAL splitting, AppImage ARGV0 stripping, and open_url length ----
static void test_spawn_env_terminal_and_url(const char *root) {
    char bin[256], outp[256], script[512], buf[8192];
    snprintf(bin, sizeof(bin), "%s/tbin", root);
    snprintf(outp, sizeof(outp), "%s/out.txt", root);
    CHECK(mkdir(bin, 0700) == 0);

    // #143: ARGV0/APPIMAGE/APPDIR/OWD are stripped from spawned children, while parent keeps APPIMAGE.
    setenv("ARGV0", "/tmp/sb.AppImage", 1);
    setenv("APPIMAGE", "/tmp/sb.AppImage", 1);
    setenv("APPDIR", "/tmp/.mount_sb", 1);
    setenv("OWD", "/tmp", 1);

    snprintf(script, sizeof(script),
             "#!/bin/sh\nprintf 'A=%%s|I=%%s|D=%%s|O=%%s' \"${ARGV0-}\" \"${APPIMAGE-}\" \"${APPDIR-}\" \"${OWD-}\" > '%s'\n",
             outp);
    write_script(bin, "dump-env", script);
    setenv("PATH", bin, 1);

    char *dargv[] = { (char *)"dump-env", NULL };
    unlink(outp);
    CHECK(gui2_linux_spawn_detached(dargv));
    CHECK(wait_for_file(outp, 2000));
    CHECK(read_file_str(outp, buf, sizeof(buf)) > 0 && strcmp(buf, "A=|I=|D=|O=") == 0);

    unlink(outp);
    CHECK(os_lin_spawn_detached_exec(NULL, dargv, NULL, false, 1u));
    CHECK(wait_for_file(outp, 2000));
    CHECK(read_file_str(outp, buf, sizeof(buf)) > 0 && strcmp(buf, "A=|I=|D=|O=") == 0);

    char *rargv[] = { (char *)"/bin/sh", (char *)"-c",
                      (char *)"printf 'A=%s|I=%s' \"${ARGV0-}\" \"${APPIMAGE-}\"", NULL };
    Gui2LinuxChildOpts opts = { .timeout_ms = 2000 };
    int code = 127;
    CHECK(gui2_linux_run_child(rargv, &opts, buf, sizeof(buf), &code) > 0 && code == 0);
    CHECK(strcmp(buf, "A=|I=") == 0);
    CHECK(getenv("APPIMAGE") && strcmp(getenv("APPIMAGE"), "/tmp/sb.AppImage") == 0);
    unsetenv("ARGV0");
    unsetenv("APPIMAGE");
    unsetenv("APPDIR");
    unsetenv("OWD");

    // #115: os_lin_has_terminal and exec_in_terminal split $TERMINAL args cleanly and fall back.
    snprintf(script, sizeof(script),
             "#!/bin/sh\nfor a in \"$@\"; do printf '[%%s]' \"$a\"; done > '%s'\n", outp);
    write_script(bin, "myterm", script);
    setenv("TERMINAL", "myterm --single-instance --title 'hello world'", 1);
    CHECK(os_lin_has_terminal());
    char *cargv[] = { (char *)"htop", NULL };
    unlink(outp);
    CHECK(os_lin_spawn_detached_exec(NULL, cargv, NULL, true, 1u));
    CHECK(wait_for_file(outp, 2000));
    CHECK(read_file_str(outp, buf, sizeof(buf)) > 0);
    CHECK(strcmp(buf, "[--single-instance][--title][hello world][-e][htop]") == 0);

    // Invalid $TERMINAL (and shell metacharacters) falls back to foot without running a shell.
    char pwn[256];
    snprintf(pwn, sizeof(pwn), "%s/pwned", root);
    write_script(bin, "foot", script);
    char bad_term[384];
    snprintf(bad_term, sizeof(bad_term), "/nonexistent/term; /bin/touch %s", pwn);
    setenv("TERMINAL", bad_term, 1);
    CHECK(os_lin_has_terminal());
    unlink(outp);
    CHECK(os_lin_spawn_detached_exec(NULL, cargv, NULL, true, 1u));
    CHECK(wait_for_file(outp, 2000));
    CHECK(read_file_str(outp, buf, sizeof(buf)) > 0 && strcmp(buf, "[htop]") == 0);
    CHECK(access(pwn, F_OK) != 0);
    unsetenv("TERMINAL");

    // #144: switchblade_mac_open_url passes URLs up to 4095 bytes intact and rejects >=4096 / NUL.
    snprintf(script, sizeof(script), "#!/bin/sh\nprintf '%%s' \"$1\" > '%s'\n", outp);
    write_script(bin, "xdg-open", script);
    char url[4200];
    const char *prefix = "https://example.com/search?q=";
    size_t plen = strlen(prefix);
    memcpy(url, prefix, plen);
    memset(url + plen, 'a', 4095u - plen);
    url[4095] = '\0';

    unlink(outp);
    CHECK(switchblade_mac_open_url((const uint8_t *)url, 1500u) == 1u);
    CHECK(wait_for_file(outp, 2000));
    sleep_ms(30);
    CHECK(read_file_str(outp, buf, sizeof(buf)) == 1500u && memcmp(buf, url, 1500u) == 0);

    unlink(outp);
    CHECK(switchblade_mac_open_url((const uint8_t *)url, 4095u) == 1u);
    CHECK(wait_for_file(outp, 2000));
    sleep_ms(30);
    CHECK(read_file_str(outp, buf, sizeof(buf)) == 4095u && memcmp(buf, url, 4095u) == 0);

    url[4095] = 'b';
    unlink(outp);
    CHECK(switchblade_mac_open_url((const uint8_t *)url, 4096u) == 0u);
    CHECK(switchblade_mac_open_url((const uint8_t *)"https://a\0b", 11u) == 0u);
    CHECK(switchblade_mac_open_url((const uint8_t *)"", 0u) == 0u);
    sleep_ms(50);
    CHECK(access(outp, F_OK) != 0);

    printf("PASS test_spawn_env_terminal_and_url\n");
}

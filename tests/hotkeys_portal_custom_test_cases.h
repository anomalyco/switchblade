// Included by tests/hotkeys_portal_linux_test.c (keeps hotkeys_portal_linux_test.c under 800 lines).
// Regression tests for #1187 part A: custom hotkey trigger_description tracking via GlobalShortcuts.

static void assert_id_trigger_eq(SbHotkeyMgr *mgr, uint32_t id, const char *want) {
    uint8_t buf[256] = { 0 };
    uint64_t n = sb_hk_portal_read_trigger(mgr, id, buf, sizeof(buf) - 1u);
    buf[n] = '\0';
    assert(n == strlen(want) && strcmp((const char *)buf, want) == 0);
}

static bool wait_status_for(ClientLog *cl, size_t from, uint32_t id, bool want_bound, int ms) {
    struct timespec dl = deadline_ms(ms);
    pthread_mutex_lock(&cl->mu);
    for (;;) {
        for (size_t i = from; i < cl->n_evs; i++) {
            if (cl->evs[i].id == id && cl->evs[i].bound == want_bound) {
                pthread_mutex_unlock(&cl->mu);
                return true;
            }
        }
        if (pthread_cond_timedwait(&cl->cv, &cl->mu, &dl) == ETIMEDOUT) {
            pthread_mutex_unlock(&cl->mu);
            return false;
        }
    }
}

static void test_custom_hotkey_assigned_triggers(void) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *sender = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    assert(sender && !dbus_error_is_set(&err));
    dbus_connection_set_exit_on_disconnect(sender, FALSE);

    ClientLog cl = { 0 };
    pthread_mutex_init(&cl.mu, NULL);
    pthread_cond_init(&cl.cv, NULL);
    PortalMock pm;
    start_mock(&pm, 120, false, 0u, 0u, false);
    pthread_mutex_lock(&pm.mu);
    snprintf(pm.bind_trigger, sizeof(pm.bind_trigger), "Alt+Space");
    pm.bind_include_custom = true;
    snprintf(pm.custom_trigger, sizeof(pm.custom_trigger), "Alt+Space");
    pthread_mutex_unlock(&pm.mu);

    SbHotkeyMgr mgr = { 0 };
    // 1. KWin-style reassignment: sb-100 requested Alt+Shift+F, portal assigned Alt+Space.
    assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &cl, 1u, 49u, UI_MOD_OPT));
    assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &cl, 100u, 3u, UI_MOD_OPT | UI_MOD_SHIFT));
    assert(wait_status_for(&cl, 0u, 1u, true, 2000));
    assert(wait_status_for(&cl, 0u, 100u, true, 2000));
    assert_id_trigger_eq(&mgr, 1u, "Alt+Space");
    assert_id_trigger_eq(&mgr, 100u, "Alt+Space");
    assert_id_trigger_eq(&mgr, 101u, "");

    char ses[256];
    pthread_mutex_lock(&pm.mu);
    snprintf(ses, sizeof(ses), "%s", pm.last_session);
    pthread_mutex_unlock(&pm.mu);

    // 2. ShortcutsChanged reassigns sb-100 (trimmed); duplicate does not re-emit.
    size_t base = cl.n_evs;
    emit_shortcuts_changed(sender, ses, "sb-100", "  Meta+F \n", true);
    assert(wait_status_for(&cl, base, 100u, true, 2000));
    assert_id_trigger_eq(&mgr, 100u, "Meta+F");
    base = cl.n_evs;
    emit_shortcuts_changed(sender, ses, "sb-100", "Meta+F", true);
    sleep_ms(50);
    assert(cl.n_evs == base);

    // 3. ShortcutsChanged clears sb-100 -> emits (100, false) and removes stored trigger.
    emit_shortcuts_changed(sender, ses, "sb-100", "", true);
    assert(wait_status_for(&cl, base, 100u, false, 2000));
    assert_id_trigger_eq(&mgr, 100u, "");

    // 4. Custom-only session (no sb-1) still tracks BindShortcuts and ShortcutsChanged.
    pthread_mutex_lock(&pm.mu);
    snprintf(pm.custom_trigger, sizeof(pm.custom_trigger), "Ctrl+Alt+F");
    pthread_mutex_unlock(&pm.mu);
    base = cl.n_evs;
    assert(sb_hk_portal_unregister(&mgr, 1u));
    assert(wait_status_for(&cl, base, 100u, true, 2000));
    assert_id_trigger_eq(&mgr, 100u, "Ctrl+Alt+F");
    assert_id_trigger_eq(&mgr, 1u, "");

    pthread_mutex_lock(&pm.mu);
    snprintf(ses, sizeof(ses), "%s", pm.last_session);
    pthread_mutex_unlock(&pm.mu);
    base = cl.n_evs;
    emit_shortcuts_changed(sender, ses, "sb-100", "Meta+Shift+F", true);
    assert(wait_status_for(&cl, base, 100u, true, 2000));
    assert_id_trigger_eq(&mgr, 100u, "Meta+Shift+F");

    // 5. Session.Closed clears stored custom trigger and notifies (100, false).
    base = cl.n_evs;
    emit_session_closed(sender, ses);
    assert(wait_status_for(&cl, base, 100u, false, 2000));
    assert_id_trigger_eq(&mgr, 100u, "");

    // 6. Unregistering sb-100 clears its stored trigger immediately.
    base = cl.n_evs;
    assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &cl, 100u, 3u, UI_MOD_OPT | UI_MOD_SHIFT));
    assert(wait_status_for(&cl, base, 100u, true, 2000));
    assert_id_trigger_eq(&mgr, 100u, "Ctrl+Alt+F");
    assert(sb_hk_portal_unregister(&mgr, 100u));
    assert_id_trigger_eq(&mgr, 100u, "");

    sb_hk_portal_destroy(mgr.portal);
    stop_mock(&pm);
    dbus_connection_close(sender);
    dbus_connection_unref(sender);
    pthread_cond_destroy(&cl.cv);
    pthread_mutex_destroy(&cl.mu);
}

// Regression tests for #1860: slow portal probe timeout retries with backoff,
// unsupported backend stops retrying and reports unbound, and a portal that
// appears later via NameOwnerChanged is picked up without restarting.
static void test_portal_slow_start_and_late_owner(void) {
    // 1. First Properties.Get exceeds 250 ms probe timeout -> queued, retried, and bound.
    {
        PortalMock pm;
        start_mock(&pm, 40, false, 0u, 0u, false);
        pthread_mutex_lock(&pm.mu);
        pm.probe_delay_ms = 400;
        snprintf(pm.bind_trigger, sizeof(pm.bind_trigger), "Alt+Space");
        pthread_mutex_unlock(&pm.mu);

        ClientLog cl = { 0 };
        pthread_mutex_init(&cl.mu, NULL);
        pthread_cond_init(&cl.cv, NULL);
        SbHotkeyMgr mgr = { 0 };
        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 1u, 49u, UI_MOD_OPT));
        assert(wait_status(&cl, 1u, 3000) && cl.evs[0].id == 1u && cl.evs[0].bound);
        pthread_mutex_lock(&pm.mu);
        assert(pm.probe_calls >= 2);
        snprintf(pm.bind_trigger, sizeof(pm.bind_trigger), "Ctrl+Space");
        pthread_mutex_unlock(&pm.mu);
        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 1u, 49u, UI_MOD_CMD));
        assert(wait_status(&cl, 2u, 3000) && cl.evs[1].id == 1u && cl.evs[1].bound);

        sb_hk_portal_destroy(mgr.portal);
        stop_mock(&pm);
        pthread_cond_destroy(&cl.cv);
        pthread_mutex_destroy(&cl.mu);
    }

    // 2. Timeout followed by UnknownInterface stops retrying and emits (1, false).
    {
        PortalMock pm;
        start_mock(&pm, 41, false, 0u, 0u, false);
        pthread_mutex_lock(&pm.mu);
        pm.probe_delay_ms = 400;
        pm.probe_reject_iface = true;
        pthread_mutex_unlock(&pm.mu);

        ClientLog cl = { 0 };
        pthread_mutex_init(&cl.mu, NULL);
        pthread_cond_init(&cl.cv, NULL);
        SbHotkeyMgr mgr = { 0 };
        assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &cl, 1u, 49u, UI_MOD_OPT));
        assert(wait_status(&cl, 1u, 3000) && cl.evs[0].id == 1u && !cl.evs[0].bound);
        pthread_mutex_lock(&mgr.portal->mu);
        assert(!mgr.portal->available && !mgr.portal->retrying);
        pthread_mutex_unlock(&mgr.portal->mu);

        sb_hk_portal_destroy(mgr.portal);
        stop_mock(&pm);
        pthread_cond_destroy(&cl.cv);
        pthread_mutex_destroy(&cl.mu);
    }

    // 3. No portal at launch (ServiceUnknown) -> returns false, then recovers on NameOwnerChanged.
    {
        ClientLog cl = { 0 };
        pthread_mutex_init(&cl.mu, NULL);
        pthread_cond_init(&cl.cv, NULL);
        SbHotkeyMgr mgr = { 0 };
        assert(!sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &cl, 1u, 49u, UI_MOD_OPT));

        PortalMock pm;
        start_mock(&pm, 42, false, 0u, 0u, false);
        struct timespec dl = deadline_ms(2000);
        bool ready = false;
        for (;;) {
            pthread_mutex_lock(&mgr.portal->mu);
            ready = mgr.portal->available;
            pthread_mutex_unlock(&mgr.portal->mu);
            if (ready) break;
            struct timespec now;
            clock_gettime(CLOCK_REALTIME, &now);
            if (now.tv_sec > dl.tv_sec || (now.tv_sec == dl.tv_sec && now.tv_nsec >= dl.tv_nsec)) break;
            sleep_ms(20);
        }
        assert(ready);
        assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &cl, 1u, 49u, UI_MOD_CMD));
        assert(wait_status(&cl, 1u, 2000) && cl.evs[0].id == 1u && cl.evs[0].bound);

        sb_hk_portal_destroy(mgr.portal);
        stop_mock(&pm);
        pthread_cond_destroy(&cl.cv);
        pthread_mutex_destroy(&cl.mu);
    }
}

#include <sys/stat.h>

static void handle_mock_register(PortalMock *pm, DBusConnection *c, DBusMessage *m) {
    const char *sig = dbus_message_get_signature(m);
    const char *app_id = "";
    int opts_empty = 0;
    DBusMessageIter it, dict;
    if (dbus_message_iter_init(m, &it) &&
        dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
        dbus_message_iter_get_basic(&it, &app_id);
        if (dbus_message_iter_next(&it) &&
            dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&it, &dict);
            opts_empty = (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_INVALID) ? 1 : 0;
        }
    }
    pthread_mutex_lock(&pm->mu);
    pm->reg_calls++;
    if (pm->probe_calls == 0) pm->reg_before_probe = 1;
    if (pm->create_calls == 0) pm->reg_before_create = 1;
    pm->reg_opts_empty = opts_empty;
    snprintf(pm->reg_sig, sizeof(pm->reg_sig), "%s", sig ? sig : "");
    snprintf(pm->reg_app_id, sizeof(pm->reg_app_id), "%s", app_id ? app_id : "");
    bool reject = pm->reg_reject;
    pthread_mutex_unlock(&pm->mu);

    DBusMessage *rep = reject
        ? dbus_message_new_error(m, DBUS_ERROR_UNKNOWN_INTERFACE, "no Registry")
        : dbus_message_new_method_return(m);
    dbus_connection_send(c, rep, NULL);
    dbus_message_unref(rep);
}

static void write_empty_file(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0);
    close(fd);
}

static void restore_env(const char *name, const char *val) {
    if (val) assert(setenv(name, val, 1) == 0);
    else assert(unsetenv(name) == 0);
}

// Regression tests for #2385: best-effort org.freedesktop.host.portal.Registry.Register
// guards (cgroup app-*switchblade* detection, XDG desktop lookup, Flatpak/Snap skip)
// and D-Bus wire encoding / ordering / error tolerance.
static void test_portal_registry_app_id(void) {
    // 1. cgroup detection: skip only when already in a switchblade app-*.service/.scope.
    assert(!sb_hk_portal_cgroup_has_switchblade_app(NULL));
    assert(!sb_hk_portal_cgroup_has_switchblade_app(""));
    assert(!sb_hk_portal_cgroup_has_switchblade_app("0::/"));
    assert(!sb_hk_portal_cgroup_has_switchblade_app("0::/user.slice/user-1000.slice/session-2.scope\n"));
    assert(!sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-org.gnome.Terminal.slice/vte-spawn-1.scope\n"));
    assert(!sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-org.gnome.Terminal.slice\n"));
    assert(!sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-ptyxis-1234.scope\n"));
    assert(!sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-org.gnome.Ptyxis-42.scope\n"));
    assert(!sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/switchblade.service\n"));
    assert(!sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-switchblade.slice/vte-1.scope\n"));
    assert(sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-switchblade@autostart.service\n"));
    assert(sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-com.anomaly.switchblade@autostart.service\n"));
    assert(sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-switchblade.scope"));
    assert(sb_hk_portal_cgroup_has_switchblade_app(
        "0::/user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-Switchblade-99.scope\r\n"));
    assert(sb_hk_portal_cgroup_has_switchblade_app(
        "1:name=systemd:/user.slice/app-switchblade@autostart.service\n0::/user.slice/session-1.scope\n"));

    // 2. XDG desktop lookup and Flatpak/Snap sandbox checks.
    char root[] = "/tmp/sb_portal_reg_XXXXXX";
    assert(mkdtemp(root) != NULL);
    char dhome[256], dhome_apps[256], dhome_file[256];
    char empty_dir[256], home[256], home_local[256], home_share[256], home_apps[256], home_file[256];
    char ddir[256], ddir_apps[256], ddir_file[256], ddirs[512], fp_file[256], fp_missing[256];
    snprintf(dhome, sizeof(dhome), "%s/dhome", root);
    snprintf(dhome_apps, sizeof(dhome_apps), "%s/applications", dhome);
    snprintf(dhome_file, sizeof(dhome_file), "%s/switchblade.desktop", dhome_apps);
    snprintf(empty_dir, sizeof(empty_dir), "%s/empty", root);
    snprintf(home, sizeof(home), "%s/home", root);
    snprintf(home_local, sizeof(home_local), "%s/.local", home);
    snprintf(home_share, sizeof(home_share), "%s/share", home_local);
    snprintf(home_apps, sizeof(home_apps), "%s/applications", home_share);
    snprintf(home_file, sizeof(home_file), "%s/switchblade.desktop", home_apps);
    snprintf(ddir, sizeof(ddir), "%s/ddir", root);
    snprintf(ddir_apps, sizeof(ddir_apps), "%s/applications", ddir);
    snprintf(ddir_file, sizeof(ddir_file), "%s/switchblade.desktop", ddir_apps);
    snprintf(ddirs, sizeof(ddirs), ":%s:rel/path:%s/", empty_dir, ddir);
    snprintf(fp_file, sizeof(fp_file), "%s/flatpak-info", root);
    snprintf(fp_missing, sizeof(fp_missing), "%s/no-flatpak", root);
    assert(mkdir(dhome, 0700) == 0 && mkdir(dhome_apps, 0700) == 0);
    assert(mkdir(empty_dir, 0700) == 0);
    assert(mkdir(home, 0700) == 0 && mkdir(home_local, 0700) == 0 &&
           mkdir(home_share, 0700) == 0 && mkdir(home_apps, 0700) == 0);
    assert(mkdir(ddir, 0700) == 0 && mkdir(ddir_apps, 0700) == 0);

    assert(!sb_hk_portal_has_desktop_entry(empty_dir, home, empty_dir));
    write_empty_file(home_file);
    assert(sb_hk_portal_has_desktop_entry(NULL, home, empty_dir));
    assert(sb_hk_portal_has_desktop_entry("", home, empty_dir));
    // Explicit absolute XDG_DATA_HOME does not fall back to HOME/.local/share.
    assert(!sb_hk_portal_has_desktop_entry(empty_dir, home, empty_dir));
    write_empty_file(dhome_file);
    assert(sb_hk_portal_has_desktop_entry(dhome, NULL, empty_dir));
    write_empty_file(ddir_file);
    assert(sb_hk_portal_has_desktop_entry(empty_dir, NULL, ddirs));

    assert(!sb_hk_portal_is_sandboxed(fp_missing, NULL));
    assert(!sb_hk_portal_is_sandboxed(fp_missing, ""));
    assert(sb_hk_portal_is_sandboxed(fp_missing, "/snap/switchblade/1"));
    write_empty_file(fp_file);
    assert(sb_hk_portal_is_sandboxed(fp_file, NULL));

    const char *term_cg = "0::/user.slice/app-gnome-ptyxis-1.scope\n";
    const char *sb_cg = "0::/user.slice/app-com.anomaly.switchblade@autostart.service\n";
    assert(sb_hk_portal_should_register_app_id(fp_missing, NULL, term_cg, dhome, NULL, empty_dir));
    assert(!sb_hk_portal_should_register_app_id(fp_file, NULL, term_cg, dhome, NULL, empty_dir));
    assert(!sb_hk_portal_should_register_app_id(fp_missing, "/snap/sb/1", term_cg, dhome, NULL, empty_dir));
    assert(!sb_hk_portal_should_register_app_id(fp_missing, NULL, sb_cg, dhome, NULL, empty_dir));
    assert(!sb_hk_portal_should_register_app_id(fp_missing, NULL, term_cg, empty_dir, NULL, empty_dir));

    // 3. Live D-Bus: Register(sa{sv}) fires once before Properties.Get and CreateSession,
    //    and an UnknownInterface error is ignored without blocking GlobalShortcuts.
    char *old_dhome = getenv("XDG_DATA_HOME") ? strdup(getenv("XDG_DATA_HOME")) : NULL;
    char *old_ddirs = getenv("XDG_DATA_DIRS") ? strdup(getenv("XDG_DATA_DIRS")) : NULL;
    char *old_snap = getenv("SNAP") ? strdup(getenv("SNAP")) : NULL;
    assert(setenv("XDG_DATA_HOME", dhome, 1) == 0);
    assert(setenv("XDG_DATA_DIRS", empty_dir, 1) == 0);
    assert(unsetenv("SNAP") == 0);

    for (int mode = 0; mode < 3; mode++) {
        if (mode == 2) assert(setenv("SNAP", "/snap/switchblade/1", 1) == 0);
        PortalMock pm;
        start_mock(&pm, 150 + mode, false, 0u, 0u, false);
        pthread_mutex_lock(&pm.mu);
        pm.reg_reject = (mode == 1);
        snprintf(pm.bind_trigger, sizeof(pm.bind_trigger), "Alt+Space");
        pthread_mutex_unlock(&pm.mu);

        ClientLog cl = { 0 };
        pthread_mutex_init(&cl.mu, NULL);
        pthread_cond_init(&cl.cv, NULL);
        SbHotkeyMgr mgr = { 0 };
        assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &cl, 1u, 49u, UI_MOD_OPT));
        assert(wait_status(&cl, 1u, 2000) && cl.evs[0].bound);
        if (mode == 0) {
            assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &cl, 1u, 49u, UI_MOD_CMD));
            assert(wait_status(&cl, 2u, 2000) && cl.evs[1].bound);
        }

        pthread_mutex_lock(&pm.mu);
        if (mode == 2) {
            assert(pm.reg_calls == 0);
        } else {
            assert(pm.reg_calls == 1);
            assert(pm.reg_before_probe == 1 && pm.reg_before_create == 1);
            assert(strcmp(pm.reg_sig, "sa{sv}") == 0);
            assert(strcmp(pm.reg_app_id, "switchblade") == 0);
            assert(pm.reg_opts_empty == 1);
        }
        pthread_mutex_unlock(&pm.mu);

        sb_hk_portal_destroy(mgr.portal);
        stop_mock(&pm);
        pthread_cond_destroy(&cl.cv);
        pthread_mutex_destroy(&cl.mu);
    }

    restore_env("XDG_DATA_HOME", old_dhome);
    restore_env("XDG_DATA_DIRS", old_ddirs);
    restore_env("SNAP", old_snap);
    free(old_dhome);
    free(old_ddirs);
    free(old_snap);

    unlink(fp_file);
    unlink(dhome_file); rmdir(dhome_apps); rmdir(dhome);
    unlink(home_file); rmdir(home_apps); rmdir(home_share); rmdir(home_local); rmdir(home);
    unlink(ddir_file); rmdir(ddir_apps); rmdir(ddir);
    rmdir(empty_dir); rmdir(root);
}

// Regression tests for #2389:
// 1. Holding initial BindShortcuts until the first poll coalesces sb-1 and sb-100 across a slow
//    startup gap (> SB_HK_PORTAL_DEBOUNCE_NS) into one BindShortcuts call.
// 2. Summon-only startup (no custom hotkeys) still binds sb-1 cleanly once released.
// 3. Runtime unregister/re-register bursts and hotkey-recorder suspension coalesce without
//    sending a partial BindShortcuts([sb-1]) that would drop sb-100 from GNOME dconf.
// 4. Declining/cancelling a rebind that adds a new shortcut restores the previously approved
//    subset once (and stops without looping if the restore itself is also declined).
static void test_portal_startup_hold_and_rebind_restore(void) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *sender = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    assert(sender && !dbus_error_is_set(&err));
    dbus_connection_set_exit_on_disconnect(sender, FALSE);

    // 1. Slow gap between sb-1 and sb-100 while held -> single BindShortcuts with both.
    {
        ClientLog cl = { 0 };
        pthread_mutex_init(&cl.mu, NULL);
        pthread_cond_init(&cl.cv, NULL);
        PortalMock pm;
        start_mock(&pm, 230, false, 0u, 0u, false);
        pthread_mutex_lock(&pm.mu);
        snprintf(pm.bind_trigger, sizeof(pm.bind_trigger), "Alt+Space");
        pm.bind_include_custom = true;
        snprintf(pm.custom_trigger, sizeof(pm.custom_trigger), "Ctrl+Alt+E");
        pthread_mutex_unlock(&pm.mu);

        SbHotkeyMgr mgr = { 0 };
        sb_hk_portal_set_hold(&mgr, true);
        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 1u, 49u, UI_MOD_OPT));
        sleep_ms(90); // Well past 25 ms SB_HK_PORTAL_DEBOUNCE_NS.
        pthread_mutex_lock(&pm.mu);
        assert(pm.create_calls == 0 && pm.bind_calls == 0);
        pthread_mutex_unlock(&pm.mu);

        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 100u, 14u, UI_MOD_CTRL | UI_MOD_OPT));
        sleep_ms(60);
        pthread_mutex_lock(&pm.mu);
        assert(pm.create_calls == 0 && pm.bind_calls == 0);
        pthread_mutex_unlock(&pm.mu);

        sb_hk_portal_set_hold(&mgr, false);
        assert(wait_mock(&pm, 1, 1, 0, 2000));
        assert(wait_status_for(&cl, 0u, 1u, true, 2000));
        assert(wait_status_for(&cl, 0u, 100u, true, 2000));
        sleep_ms(60);
        pthread_mutex_lock(&pm.mu);
        assert(pm.create_calls == 1 && pm.bind_calls == 1);
        assert(pm.bind_counts[0] == 2 && pm.last_bound_count == 2);
        pthread_mutex_unlock(&pm.mu);

        // 3a. Runtime burst (app_sync_custom_hotkeys: unregister then re-register) coalesces to one bind of 2.
        size_t base = cl.n_evs;
        assert(sb_hk_portal_unregister(&mgr, 100u));
        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 100u, 14u, UI_MOD_CTRL | UI_MOD_OPT));
        assert(wait_mock(&pm, 2, 2, 1, 2000));
        assert(wait_status_for(&cl, base, 1u, true, 2000));
        sleep_ms(60);
        pthread_mutex_lock(&pm.mu);
        assert(pm.bind_calls == 2 && pm.bind_counts[1] == 2);
        pthread_mutex_unlock(&pm.mu);

        // 3b. Recorder suspension: unregister sb-100 + set_recording(true) must not send BindShortcuts([sb-1]).
        assert(sb_hk_portal_unregister(&mgr, 100u));
        sb_hk_portal_set_recording(&mgr, true);
        sleep_ms(80);
        pthread_mutex_lock(&pm.mu);
        assert(pm.bind_calls == 2);
        pthread_mutex_unlock(&pm.mu);

        // Closing the recorder (set_recording(false) then re-register sb-100) coalesces into one bind of 2.
        sb_hk_portal_set_recording(&mgr, false);
        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 100u, 14u, UI_MOD_CTRL | UI_MOD_OPT));
        assert(wait_mock(&pm, 3, 3, 2, 2000));
        sleep_ms(60);
        pthread_mutex_lock(&pm.mu);
        assert(pm.bind_calls == 3 && pm.bind_counts[2] == 2);
        pthread_mutex_unlock(&pm.mu);

        sb_hk_portal_destroy(mgr.portal);
        stop_mock(&pm);
        pthread_cond_destroy(&cl.cv);
        pthread_mutex_destroy(&cl.mu);
    }

    // 2. Summon-only startup with hold_bind binds sb-1 once when released.
    {
        ClientLog cl = { 0 };
        pthread_mutex_init(&cl.mu, NULL);
        pthread_cond_init(&cl.cv, NULL);
        PortalMock pm;
        start_mock(&pm, 231, false, 0u, 0u, false);

        SbHotkeyMgr mgr = { 0 };
        sb_hk_portal_set_hold(&mgr, true);
        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 1u, 49u, UI_MOD_OPT));
        sleep_ms(60);
        pthread_mutex_lock(&pm.mu);
        assert(pm.bind_calls == 0);
        pthread_mutex_unlock(&pm.mu);

        sb_hk_portal_set_hold(&mgr, false);
        assert(wait_status_for(&cl, 0u, 1u, true, 2000));
        pthread_mutex_lock(&pm.mu);
        assert(pm.bind_calls == 1 && pm.bind_counts[0] == 1);
        pthread_mutex_unlock(&pm.mu);

        // 4a. Adding sb-100 when user cancels (code 1) restores previously approved sb-1 once.
        pthread_mutex_lock(&pm.mu);
        pm.bind_fail_min_count = 2;
        pm.bind_fail_code = 1u;
        snprintf(pm.bind_trigger, sizeof(pm.bind_trigger), "Alt+Space");
        pthread_mutex_unlock(&pm.mu);

        size_t base = cl.n_evs;
        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 100u, 14u, UI_MOD_CTRL | UI_MOD_OPT));
        assert(wait_mock(&pm, 3, 3, 2, 2000));
        assert(wait_status_for(&cl, base, 1u, false, 2000));
        assert(wait_status_for(&cl, base + 1u, 1u, true, 2000));
        sleep_ms(80);
        char ses[256];
        pthread_mutex_lock(&pm.mu);
        assert(pm.bind_calls == 3 && pm.bind_counts[1] == 2 && pm.bind_counts[2] == 1);
        snprintf(ses, sizeof(ses), "%s", pm.last_session);
        pthread_mutex_unlock(&pm.mu);
        assert_id_trigger_eq(&mgr, 1u, "Alt+Space");
        assert_id_trigger_eq(&mgr, 100u, "");
        emit_activated(sender, ses, "sb-1");
        assert(wait_fired(&cl, 1u, 2000) && cl.fired[0] == 1u);

        // 4b. If both the rebind (code 2) and the restore itself fail, stop without looping.
        pthread_mutex_lock(&pm.mu);
        pm.bind_fail_min_count = 0;
        pm.bind_code = 2u;
        pthread_mutex_unlock(&pm.mu);

        base = cl.n_evs;
        assert(sb_hk_portal_register_ex(&mgr, NULL, on_fire, &cl, on_status, &cl, 101u, 3u, UI_MOD_CTRL | UI_MOD_OPT));
        assert(wait_mock(&pm, 5, 5, 5, 2000));
        assert(wait_status_for(&cl, base, 1u, false, 2000));
        sleep_ms(100);
        pthread_mutex_lock(&pm.mu);
        assert(pm.create_calls == 5 && pm.bind_calls == 5 && pm.close_calls == 5);
        assert(pm.bind_counts[3] == 3 && pm.bind_counts[4] == 1);
        pthread_mutex_unlock(&pm.mu);
        assert_id_trigger_eq(&mgr, 1u, "");

        sb_hk_portal_destroy(mgr.portal);
        stop_mock(&pm);
        pthread_cond_destroy(&cl.cv);
        pthread_mutex_destroy(&cl.mu);
    }

    dbus_connection_close(sender);
    dbus_connection_unref(sender);
}

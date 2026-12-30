// Focused regression tests for Linux battery capacity fallback (#672),
// escaped .desktop Path/TryExec (#674), >62 Exec arguments (#676),
// and env wrapper option handling (#678) (no display required):
//   clang-23 -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     tests/desktop_launch_linux_test.c \
//     libs/gui2/linux/os_linux_sysmon.c \
//     libs/gui2/linux/os_linux_apps.c \
//     libs/gui2/linux/os_linux_procs.c \
//     -lpthread -o .build/desktop_launch_linux_test && .build/desktop_launch_linux_test
#define _GNU_SOURCE
#include "os_linux_internal.h"
#include "os_linux_desktop.h"
#include <assert.h>

static int    g_spawn_calls = 0;
static char   g_spawn_wd[1024];
static size_t g_spawn_argc = 0u;
static char **g_spawn_argv = NULL;
static bool   g_spawn_null_term = false;

static void reset_spawn(void) {
    for (size_t i = 0u; i < g_spawn_argc; i++) free(g_spawn_argv[i]);
    free(g_spawn_argv);
    g_spawn_argv = NULL;
    g_spawn_argc = 0u;
    g_spawn_calls = 0;
    g_spawn_wd[0] = '\0';
    g_spawn_null_term = false;
}

// Minimal link stubs for unrelated host modules.
bool gui2_linux_has_cmd(const char *cmd) {
    if (!cmd || !cmd[0]) return false;
    if (strcmp(cmd, "env") == 0) return true;
    if (strcmp(cmd, "/usr/bin/env") == 0 || strcmp(cmd, "/bin/env") == 0) return true;
    if (strcmp(cmd, "/bin/pwd") == 0 || strcmp(cmd, "/bin/true") == 0 || strcmp(cmd, "/bin/echo") == 0) {
        return true;
    }
    if (cmd[0] == '/') return os_lin_file_is_regular_exec(cmd);
    return false;
}
bool gui2_linux_spawn_detached(char *const argv[]) { (void)argv; return false; }
bool gui2_linux_find_desktop_icon(const char *p, char *o, uint64_t sz) { (void)p; (void)o; (void)sz; return false; }
void os_lin_detach_stdio(void) {}
void os_lin_write_all_fd(int fd, const void *buf, size_t len) { (void)fd; (void)buf; (void)len; }
int  os_lin_move_fd_above_stdio_cloexec(int fd) { return fd; }
bool os_lin_has_terminal(void) { return true; }
bool os_lin_spawn_detached_exec(const char *p, char *const argv[], const char *wd, bool term, size_t argc) {
    (void)p; (void)term;
    for (size_t i = 0u; i < g_spawn_argc; i++) free(g_spawn_argv[i]);
    free(g_spawn_argv);
    g_spawn_calls++;
    snprintf(g_spawn_wd, sizeof(g_spawn_wd), "%s", wd ? wd : "");
    g_spawn_argc = argc;
    g_spawn_null_term = (argv != NULL && argv[argc] == NULL);
    g_spawn_argv = argc ? (char **)calloc(argc, sizeof(char *)) : NULL;
    for (size_t i = 0u; i < argc; i++) {
        g_spawn_argv[i] = strdup(argv[i] ? argv[i] : "");
        assert(g_spawn_argv[i] != NULL);
    }
    return true;
}
size_t gui2_linux_run_child(char *const argv[], const Gui2LinuxChildOpts *opts,
                            char *out, size_t cap, int *out_exit_code) {
    (void)argv; (void)opts; (void)out; (void)cap;
    if (out_exit_code) *out_exit_code = -1;
    return 0u;
}

static void write_file(const char *path, const char *body) {
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    size_t n = strlen(body);
    assert(fwrite(body, 1u, n, f) == n);
    assert(fclose(f) == 0);
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                char child[1024];
                int n = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
                assert(n > 0 && (size_t)n < sizeof(child));
                rm_rf(child);
            }
            closedir(d);
        }
        assert(rmdir(path) == 0);
    } else {
        assert(unlink(path) == 0);
    }
}

static int count_substr(const char *hay, const char *needle) {
    int c = 0;
    size_t nl = strlen(needle);
    for (const char *p = hay; (p = strstr(p, needle)) != NULL; p += nl) c++;
    return c;
}

static void make_psu_file(const char *dir, const char *name, const char *val) {
    char p[1024];
    int n = snprintf(p, sizeof(p), "%s/%s", dir, name);
    assert(n > 0 && (size_t)n < sizeof(p));
    write_file(p, val);
}

static void test_sysmon_battery_capacity_fallback(void) {
    char base[] = "/tmp/sb-bat-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char bat[512], dev[512], ac[512], out[4096];
    snprintf(bat, sizeof(bat), "%s/BAT0", base);
    snprintf(dev, sizeof(dev), "%s/hidpp_mouse", base);
    snprintf(ac, sizeof(ac), "%s/AC", base);
    assert(mkdir(bat, 0700) == 0);
    assert(mkdir(dev, 0700) == 0);
    assert(mkdir(ac, 0700) == 0);

    // Peripheral battery (scope=Device) must be skipped; Mains online=1 is reported.
    make_psu_file(dev, "type", "Battery\n");
    make_psu_file(dev, "scope", "Device\n");
    make_psu_file(dev, "capacity", "12\n");
    make_psu_file(ac, "type", "Mains\n");
    make_psu_file(ac, "online", "1\n");

    // #672 repro: Full battery with charge_now == charge_full and no capacity attribute.
    make_psu_file(bat, "type", "Battery\n");
    make_psu_file(bat, "status", "Full\n");
    make_psu_file(bat, "charge_now", "5000000\n");
    make_psu_file(bat, "charge_full", "5000000\n");
    size_t n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strstr(out, "PSU\tac_online\t1\n") != NULL);
    assert(strstr(out, "PSU\tstatus\tFull\n") != NULL);
    assert(strstr(out, "PSU\tcapacity\t100\n") != NULL);
    assert(count_substr(out, "PSU\tcapacity\t") == 1);

    // energy_* is preferred over charge_* when both are present and capacity is absent.
    make_psu_file(bat, "status", "Discharging\n");
    make_psu_file(bat, "energy_now", "30000000\n");
    make_psu_file(bat, "energy_full", "50000000\n");
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strstr(out, "PSU\tcapacity\t60\n") != NULL);
    assert(count_substr(out, "PSU\tcapacity\t") == 1);

    // Over-full reading clamps to 100; large uint64_t counters do not overflow.
    make_psu_file(bat, "energy_now", "55000000\n");
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strstr(out, "PSU\tcapacity\t100\n") != NULL);

    make_psu_file(bat, "energy_now", "9000000000000000000\n");
    make_psu_file(bat, "energy_full", "18000000000000000000\n");
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strstr(out, "PSU\tcapacity\t50\n") != NULL);

    // Explicit measured capacity=0 is preserved and never overwritten by counters.
    make_psu_file(bat, "capacity", "0\n");
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strstr(out, "PSU\tcapacity\t0\n") != NULL);
    assert(count_substr(out, "PSU\tcapacity\t") == 1);

    // Measured zero from charge_now=0 without capacity file still emits 0.
    char p[640];
    snprintf(p, sizeof(p), "%s/capacity", bat); assert(unlink(p) == 0);
    snprintf(p, sizeof(p), "%s/energy_now", bat); assert(unlink(p) == 0);
    snprintf(p, sizeof(p), "%s/energy_full", bat); assert(unlink(p) == 0);
    make_psu_file(bat, "charge_now", "0\n");
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strstr(out, "PSU\tcapacity\t0\n") != NULL);

    // Zero charge_full cannot derive a percentage: omit capacity.
    make_psu_file(bat, "charge_full", "0\n");
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strstr(out, "PSU\tcapacity\t") == NULL);

    // Status-only Full battery with no counters omits capacity (unknown, not 0%).
    snprintf(p, sizeof(p), "%s/charge_now", bat); assert(unlink(p) == 0);
    snprintf(p, sizeof(p), "%s/charge_full", bat); assert(unlink(p) == 0);
    make_psu_file(bat, "status", "Full\n");
    n = os_lin_sysmon_battery_from(base, out, sizeof(out) - 1u);
    out[n] = '\0';
    assert(strstr(out, "PSU\tstatus\tFull\n") != NULL);
    assert(strstr(out, "PSU\tcapacity\t") == NULL);

    rm_rf(base);
}

static bool scan_has_id(const char *tsv, const char *id) {
    char needle[300];
    snprintf(needle, sizeof(needle), "\t%s\t", id);
    return strstr(tsv, needle) != NULL;
}

static void test_desktop_escaped_path_and_tryexec(void) {
    char u[128];
    assert(os_lin_desktop_unescape_string("a\\sb\\tc\\nd\\re\\\\f\\q", u, sizeof(u)) == 13u);
    assert(strcmp(u, "a b\tc\nd\re\\f\\q") == 0);

    char base[] = "/tmp/sb-path-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char apps[512], work[512], slash_work[512], probe[512], empty_dirs[512], entry[512];
    snprintf(apps, sizeof(apps), "%s/applications", base);
    snprintf(work, sizeof(work), "%s/Test Folder", base);
    snprintf(slash_work, sizeof(slash_work), "%s/A\\B C", base);
    snprintf(probe, sizeof(probe), "%s/Test Folder/probe", base);
    snprintf(empty_dirs, sizeof(empty_dirs), "%s/empty", base);
    snprintf(entry, sizeof(entry), "%s/org.example.WorkingDirProbe.desktop", apps);
    assert(mkdir(apps, 0700) == 0);
    assert(mkdir(work, 0700) == 0);
    assert(mkdir(slash_work, 0700) == 0);
    assert(mkdir(empty_dirs, 0700) == 0);

    char *save_xh = getenv("XDG_DATA_HOME") ? strdup(getenv("XDG_DATA_HOME")) : NULL;
    char *save_xd = getenv("XDG_DATA_DIRS") ? strdup(getenv("XDG_DATA_DIRS")) : NULL;
    assert(setenv("XDG_DATA_HOME", base, 1) == 0);
    assert(setenv("XDG_DATA_DIRS", empty_dirs, 1) == 0);

    uint8_t *scan = (uint8_t *)calloc(1u, 131072u);
    assert(scan != NULL);
    char body[2048];

    // 1. Escaped space in Path.
    snprintf(body, sizeof(body),
             "[Desktop Entry]\nType=Application\nName=Working Dir Probe\nExec=/bin/pwd\nPath=%s/Test\\sFolder\n",
             base);
    write_file(entry, body);
    memset(scan, 0, 131072u);
    (void)gui2_linux_scan_apps_buf(scan, 131072u);
    assert(scan_has_id((const char *)scan, "org.example.WorkingDirProbe"));
    reset_spawn();
    assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 1u);
    assert(g_spawn_calls == 1 && strcmp(g_spawn_wd, work) == 0);

    // 2. Literal space in Path.
    snprintf(body, sizeof(body),
             "[Desktop Entry]\nType=Application\nName=Working Dir Probe\nExec=/bin/pwd\nPath=%s/Test Folder\n",
             base);
    write_file(entry, body);
    reset_spawn();
    assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 1u);
    assert(g_spawn_calls == 1 && strcmp(g_spawn_wd, work) == 0);

    // 3. Escaped backslash and space in Path.
    snprintf(body, sizeof(body),
             "[Desktop Entry]\nType=Application\nName=Working Dir Probe\nExec=/bin/pwd\nPath=%s/A\\\\B\\sC\n",
             base);
    write_file(entry, body);
    reset_spawn();
    assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 1u);
    assert(g_spawn_calls == 1 && strcmp(g_spawn_wd, slash_work) == 0);

    // 4. Escaped space in TryExec pointing to an executable symlink.
    assert(symlink("/bin/pwd", probe) == 0);
    snprintf(body, sizeof(body),
             "[Desktop Entry]\nType=Application\nName=Working Dir Probe\nExec=/bin/pwd\n"
             "Path=%s/Test Folder\nTryExec=%s/Test\\sFolder/probe\n",
             base, base);
    write_file(entry, body);
    memset(scan, 0, 131072u);
    (void)gui2_linux_scan_apps_buf(scan, 131072u);
    assert(scan_has_id((const char *)scan, "org.example.WorkingDirProbe"));
    reset_spawn();
    assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 1u);
    assert(g_spawn_calls == 1 && strcmp(g_spawn_wd, work) == 0);

    // 5. Removing the TryExec target excludes the entry from scan and rejects launch.
    assert(unlink(probe) == 0);
    memset(scan, 0, 131072u);
    (void)gui2_linux_scan_apps_buf(scan, 131072u);
    assert(!scan_has_id((const char *)scan, "org.example.WorkingDirProbe"));
    reset_spawn();
    assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 0u);
    assert(g_spawn_calls == 0);

    free(scan);
    if (save_xh) { setenv("XDG_DATA_HOME", save_xh, 1); free(save_xh); } else unsetenv("XDG_DATA_HOME");
    if (save_xd) { setenv("XDG_DATA_DIRS", save_xd, 1); free(save_xd); } else unsetenv("XDG_DATA_DIRS");
    rm_rf(base);
}

static char *build_echo_exec(size_t nx) {
    size_t cap = 32u + nx * 2u;
    char *s = (char *)malloc(cap);
    assert(s != NULL);
    size_t off = (size_t)snprintf(s, cap, "/bin/echo");
    for (size_t i = 0u; i < nx; i++) {
        s[off++] = ' ';
        s[off++] = 'x';
    }
    memcpy(s + off, " END", 5u);
    return s;
}

static void write_exec_desktop(const char *path, const char *exec_val) {
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    assert(fprintf(f, "[Desktop Entry]\nType=Application\nName=ArgCount\nExec=%s\n", exec_val) > 0);
    assert(fclose(f) == 0);
}

static void test_desktop_exec_many_args(void) {
    char base[] = "/tmp/sb-args-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char entry[512];
    snprintf(entry, sizeof(entry), "%s/org.example.ArgCount.desktop", base);

    // 61, 62 (exact #676 repro), and 600 (past old 1024-byte line/pool buffers).
    const size_t counts[] = { 61u, 62u, 600u };
    for (size_t ci = 0u; ci < sizeof(counts) / sizeof(counts[0]); ci++) {
        size_t nx = counts[ci];
        char *exec_val = build_echo_exec(nx);
        write_exec_desktop(entry, exec_val);
        reset_spawn();
        assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 1u);
        assert(g_spawn_calls == 1);
        assert(g_spawn_null_term);
        assert(g_spawn_argc == nx + 2u);
        assert(strcmp(g_spawn_argv[0], "/bin/echo") == 0);
        for (size_t i = 1u; i <= nx; i++) assert(strcmp(g_spawn_argv[i], "x") == 0);
        assert(strcmp(g_spawn_argv[nx + 1u], "END") == 0);
        free(exec_val);
    }

    // Fixed-buffer parser fits 63 args in 64 slots, and fails closed (0) on 64 args or tiny pool.
    char pool[1024];
    char *argv[64];
    char *e61 = build_echo_exec(61u);
    char *e62 = build_echo_exec(62u);
    assert(os_lin_parse_desktop_exec_argv_ex(e61, NULL, NULL, NULL, pool, sizeof(pool), argv, 64u) == 63u);
    assert(strcmp(argv[62], "END") == 0 && argv[63] == NULL);
    assert(os_lin_parse_desktop_exec_argv_ex(e62, NULL, NULL, NULL, pool, sizeof(pool), argv, 64u) == 0u);
    assert(argv[0] == NULL);
    assert(os_lin_parse_desktop_exec_argv_ex(e61, NULL, NULL, NULL, pool, 16u, argv, 64u) == 0u);
    assert(argv[0] == NULL);
    free(e61);
    free(e62);

    // %i expands to two arguments cleanly across the 64-slot boundary.
    char icon_exec[256];
    size_t off = (size_t)snprintf(icon_exec, sizeof(icon_exec), "/bin/echo");
    for (size_t i = 0u; i < 61u; i++) { icon_exec[off++] = ' '; icon_exec[off++] = 'x'; }
    memcpy(icon_exec + off, " %i", 4u);
    assert(os_lin_parse_desktop_exec_argv_ex(icon_exec, "App", "my-icon", NULL, pool, sizeof(pool), argv, 64u) == 0u);
    OsLinExecArgv parsed = { 0 };
    assert(os_lin_parse_desktop_exec_argv_alloc(icon_exec, "App", "my-icon", NULL, &parsed));
    assert(parsed.argc == 64u);
    assert(strcmp(parsed.argv[62], "--icon") == 0 && strcmp(parsed.argv[63], "my-icon") == 0);
    assert(parsed.argv[64] == NULL);
    os_lin_exec_argv_free(&parsed);

    // Process-target basename extraction still works past 63 args.
    char *e100 = build_echo_exec(100u);
    char bname[64] = { 0 };
    os_lin_exec_line_basename(e100, bname, sizeof(bname));
    assert(strcmp(bname, "echo") == 0);
    free(e100);

    // Safety bound: OS_LIN_DESKTOP_EXEC_MAX_ARGS + 1 fails closed without spawning.
    char *over = build_echo_exec(OS_LIN_DESKTOP_EXEC_MAX_ARGS - 1u);
    assert(!os_lin_parse_desktop_exec_argv_alloc(over, NULL, NULL, NULL, &parsed));
    write_exec_desktop(entry, over);
    reset_spawn();
    assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 0u);
    assert(g_spawn_calls == 0);
    free(over);

    // Exact bound OS_LIN_DESKTOP_EXEC_MAX_ARGS succeeds.
    char *exact = build_echo_exec(OS_LIN_DESKTOP_EXEC_MAX_ARGS - 2u);
    assert(os_lin_parse_desktop_exec_argv_alloc(exact, NULL, NULL, NULL, &parsed));
    assert(parsed.argc == OS_LIN_DESKTOP_EXEC_MAX_ARGS);
    assert(strcmp(parsed.argv[parsed.argc - 1u], "END") == 0);
    os_lin_exec_argv_free(&parsed);
    free(exact);

    rm_rf(base);
}

static void test_desktop_env_wrapper_options(void) {
    char base[] = "/tmp/sb-env-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char entry[512];
    snprintf(entry, sizeof(entry), "%s/org.example.EnvCheck.desktop", base);

    static const char *const ok_cases[] = {
        "/usr/bin/env -C / /bin/pwd",
        "/usr/bin/env --chdir=/ /bin/pwd",
        "/usr/bin/env --chdir / /bin/pwd",
        "/usr/bin/env -C/ /bin/pwd",
        "/usr/bin/env --unset=BAR -- /bin/true",
        "/usr/bin/env --unset BAR -u BAZ -uQUX -i -- FOO=1 /bin/true",
        "env - FOO=1 /bin/true",
        "/bin/env -C / /bin/pwd",
        "/usr/bin/env -v -0 --ignore-environment /bin/true",
    };
    for (size_t i = 0u; i < sizeof(ok_cases) / sizeof(ok_cases[0]); i++) {
        write_exec_desktop(entry, ok_cases[i]);
        reset_spawn();
        assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 1u);
        assert(g_spawn_calls == 1 && g_spawn_null_term);
    }

    static const char *const bad_cases[] = {
        "/usr/bin/env -C / /nonexistent/cmd",
        "/usr/bin/env --unset=BAR -- /nonexistent/cmd",
        "/usr/bin/env -C",
        "/usr/bin/env --chdir",
        "/usr/bin/env -u",
        "/usr/bin/env -C /",
        "/usr/bin/env --",
        "/usr/bin/env -S \"FOO=1 /bin/true\"",
        "/usr/bin/env --unknown=1 /bin/true",
        "/usr/bin/env -- -C /bin/true",
    };
    for (size_t i = 0u; i < sizeof(bad_cases) / sizeof(bad_cases[0]); i++) {
        write_exec_desktop(entry, bad_cases[i]);
        reset_spawn();
        assert(switchblade_mac_open_app_url((const uint8_t *)entry, strlen(entry)) == 0u);
        assert(g_spawn_calls == 0);
    }

    rm_rf(base);
}

int main(void) {
    test_sysmon_battery_capacity_fallback();
    test_desktop_escaped_path_and_tryexec();
    test_desktop_exec_many_args();
    test_desktop_env_wrapper_options();
    reset_spawn();
    printf("desktop_launch_linux_test: ok\n");
    return 0;
}

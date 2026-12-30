// Focused regression tests for Linux per-process CPU sampling (#649) and
// .desktop whitespace around '=' (#650) (no display required):
//   clang -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     tests/proc_desktop_linux_test.c \
//     libs/gui2/linux/os_linux_sysmon.c \
//     libs/gui2/linux/os_linux_apps.c \
//     libs/gui2/linux/os_linux_procs.c \
//     -lpthread -o .build/proc_desktop_linux_test && .build/proc_desktop_linux_test
#define _GNU_SOURCE
#include "os_linux_internal.h"
#include <assert.h>

static int  g_spawn_calls = 0;
static bool g_spawn_term = false;
static char g_spawn_wd[512];
static char g_spawn_argv0[256];
static char g_spawn_argv1[256];

// Minimal link stubs for unrelated host modules.
bool gui2_linux_has_cmd(const char *cmd) {
    return cmd && strcmp(cmd, "/bin/true") == 0;
}
bool gui2_linux_spawn_detached(char *const argv[]) { (void)argv; return false; }
bool gui2_linux_find_desktop_icon(const char *p, char *o, uint64_t sz) { (void)p; (void)o; (void)sz; return false; }
void os_lin_detach_stdio(void) {}
void os_lin_write_all_fd(int fd, const void *buf, size_t len) { (void)fd; (void)buf; (void)len; }
int  os_lin_move_fd_above_stdio_cloexec(int fd) { return fd; }
bool os_lin_has_terminal(void) { return true; }
bool os_lin_spawn_detached_exec(const char *p, char *const argv[], const char *wd, bool term, size_t argc) {
    (void)p;
    g_spawn_calls++;
    g_spawn_term = term;
    snprintf(g_spawn_wd, sizeof(g_spawn_wd), "%s", wd ? wd : "");
    snprintf(g_spawn_argv0, sizeof(g_spawn_argv0), "%s", (argc > 0 && argv[0]) ? argv[0] : "");
    snprintf(g_spawn_argv1, sizeof(g_spawn_argv1), "%s", (argc > 1 && argv[1]) ? argv[1] : "");
    return true;
}
size_t gui2_linux_run_child(char *const argv[], const Gui2LinuxChildOpts *opts,
                            char *out, size_t cap, int *out_exit_code) {
    (void)argv; (void)opts; (void)out; (void)cap;
    if (out_exit_code) *out_exit_code = -1;
    return 0u;
}

static void write_file(const char *path, const char *content) {
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    size_t n = strlen(content);
    assert(fwrite(content, 1, n, f) == n);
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
                snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
                rm_rf(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

static void write_proc_stat(const char *proc_root, uint64_t pid, const char *comm,
                            uint64_t utime, uint64_t stime, uint64_t starttime) {
    char dir[512], path[600], body[512];
    snprintf(dir, sizeof(dir), "%s/%llu", proc_root, (unsigned long long)pid);
    (void)mkdir(dir, 0700);
    snprintf(path, sizeof(path), "%s/stat", dir);
    // Fields: 1 pid, 2 (comm), 3..13 (11 fields), 14 utime, 15 stime, 16..21 (6 fields), 22 starttime.
    snprintf(body, sizeof(body),
             "%llu (%s) R 1 1 1 0 -1 0 0 0 0 0 %llu %llu 0 0 20 0 1 0 %llu 0 0\n",
             (unsigned long long)pid, comm,
             (unsigned long long)utime, (unsigned long long)stime,
             (unsigned long long)starttime);
    write_file(path, body);
}

static uint32_t expected_bucket(uint64_t pid) {
    uint64_t h = pid * 11400714819323198485uLL;
    return (uint32_t)((h ^ (h >> 32)) & 4095u);
}

static void test_proc_cpu_collisions_and_reuse(void) {
    char proc_root[] = "/tmp/sb-proc-cpu-XXXXXX";
    assert(mkdtemp(proc_root) != NULL);

    long tck = sysconf(_SC_CLK_TCK);
    if (tck <= 0) tck = 100;
    uint64_t half_sec_ticks = (uint64_t)tck / 2u;
    assert(half_sec_ticks > 0);
    uint64_t sec_ns = 1000000000uLL;
    uint64_t t0 = 10uLL * sec_ns;

    // 1. Issue #649: PIDs 1000, 3048 (diff 2048), 3049, and 5096 (diff 4096).
    const uint64_t pids[4] = { 1000u, 3048u, 3049u, 5096u };
    for (int i = 0; i < 4; i++) {
        write_proc_stat(proc_root, pids[i], i == 0 ? "my ) app" : "worker", 100u, 10u, 500u + (uint64_t)i);
        assert(os_lin_proc_cpu_x10_from(proc_root, pids[i], t0) == 0u);
    }
    // Two subsequent 1-second scans, each advancing utime by 0.5 s -> 500 (50.0%).
    for (uint64_t scan = 1; scan <= 2; scan++) {
        uint64_t now = t0 + scan * sec_ns;
        for (int i = 0; i < 4; i++) {
            write_proc_stat(proc_root, pids[i], i == 0 ? "my ) app" : "worker",
                            100u + scan * half_sec_ticks, 10u, 500u + (uint64_t)i);
            assert(os_lin_proc_cpu_x10_from(proc_root, pids[i], now) == 500u);
        }
    }
    // Hold only PID 1000 constant for one interval -> 0, 500, 500, 500.
    uint64_t t3 = t0 + 3uLL * sec_ns;
    for (int i = 1; i < 4; i++) {
        write_proc_stat(proc_root, pids[i], "worker", 100u + 3u * half_sec_ticks, 10u, 500u + (uint64_t)i);
    }
    assert(os_lin_proc_cpu_x10_from(proc_root, pids[0], t3) == 0u);
    for (int i = 1; i < 4; i++) {
        assert(os_lin_proc_cpu_x10_from(proc_root, pids[i], t3) == 500u);
    }

    // 2. Sub-50ms sample returns 0 without overwriting the previous baseline.
    write_proc_stat(proc_root, pids[0], "my ) app", 100u + 3u * half_sec_ticks, 10u, 500u);
    assert(os_lin_proc_cpu_x10_from(proc_root, pids[0], t3 + 10000000uLL) == 0u);
    assert(os_lin_proc_cpu_x10_from(proc_root, pids[0], t3 + sec_ns) == 500u);

    // 3. PID reuse (same PID, new starttime) resets instead of returning a bogus delta.
    write_proc_stat(proc_root, pids[0], "reused", 100u + 10u * half_sec_ticks, 10u, 9999u);
    assert(os_lin_proc_cpu_x10_from(proc_root, pids[0], t3 + 2uLL * sec_ns) == 0u);
    write_proc_stat(proc_root, pids[0], "reused", 100u + 11u * half_sec_ticks, 10u, 9999u);
    assert(os_lin_proc_cpu_x10_from(proc_root, pids[0], t3 + 3uLL * sec_ns) == 500u);

    // 4. Eight PIDs that genuinely collide in the exact same hash bucket all coexist via probing.
    uint64_t coll[8];
    size_t nc = 0;
    uint32_t target = expected_bucket(20000u);
    for (uint64_t cand = 20000u; nc < 8u && cand < 200000u; cand++) {
        if (expected_bucket(cand) == target) coll[nc++] = cand;
    }
    assert(nc == 8u);
    uint64_t tc = t3 + 10uLL * sec_ns;
    for (size_t i = 0; i < nc; i++) {
        write_proc_stat(proc_root, coll[i], "coll", 50u, 0u, 777u);
        assert(os_lin_proc_cpu_x10_from(proc_root, coll[i], tc) == 0u);
    }
    for (size_t i = 0; i < nc; i++) {
        write_proc_stat(proc_root, coll[i], "coll", 50u + half_sec_ticks, 0u, 777u);
        assert(os_lin_proc_cpu_x10_from(proc_root, coll[i], tc + sec_ns) == 500u);
    }

    // 5. Sentinel PID 0 and missing stat fail cleanly.
    assert(os_lin_proc_cpu_x10_from(proc_root, 0u, tc + 2uLL * sec_ns) == 0u);
    assert(os_lin_proc_cpu_x10_from(proc_root, 999999u, tc + 2uLL * sec_ns) == 0u);

    rm_rf(proc_root);
}

static size_t count_desktop_rows(const char *tsv, const char *desktop_id, const char *name) {
    char needle[256];
    snprintf(needle, sizeof(needle), "\t%s\t%s\t", desktop_id, name);
    size_t count = 0;
    const char *p = tsv;
    while ((p = strstr(p, needle)) != NULL) {
        count++;
        p += strlen(needle);
    }
    return count;
}

static void test_desktop_split_kv_unit(void) {
    const char *k = NULL, *v = NULL;
    char a[] = "Name = Notes";
    assert(gui2_linux_desktop_split_kv(a, &k, &v) && strcmp(k, "Name") == 0 && strcmp(v, "Notes") == 0);
    char b[] = "Exec\t =\t env FOO=bar /bin/true";
    assert(gui2_linux_desktop_split_kv(b, &k, &v) && strcmp(k, "Exec") == 0 && strcmp(v, "env FOO=bar /bin/true") == 0);
    char c[] = "Name[fr] = Bloc-notes";
    assert(gui2_linux_desktop_split_kv(c, &k, &v) && strcmp(k, "Name[fr]") == 0 && strcmp(v, "Bloc-notes") == 0);
    char d[] = "Exec =   \t ";
    assert(gui2_linux_desktop_split_kv(d, &k, &v) && strcmp(k, "Exec") == 0 && strcmp(v, "") == 0);
    char e[] = "# Name = Comment";
    assert(!gui2_linux_desktop_split_kv(e, &k, &v));
    char f[] = "   = orphan";
    assert(!gui2_linux_desktop_split_kv(f, &k, &v));
    char g[] = "NoEqualsHere";
    assert(!gui2_linux_desktop_split_kv(g, &k, &v));
    char h[] = "[Desktop Entry]";
    assert(!gui2_linux_desktop_split_kv(h, &k, &v));
}

static void test_desktop_spaces_around_equals(void) {
    char base[] = "/tmp/sb-desktop-eq-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char xh[256], xd[256], apps_h[320], apps_d[320], file[400];
    snprintf(xh, sizeof(xh), "%s/home", base);
    snprintf(xd, sizeof(xd), "%s/sys", base);
    snprintf(apps_h, sizeof(apps_h), "%s/applications", xh);
    snprintf(apps_d, sizeof(apps_d), "%s/applications", xd);
    assert(mkdir(xh, 0700) == 0 && mkdir(xd, 0700) == 0);
    assert(mkdir(apps_h, 0700) == 0 && mkdir(apps_d, 0700) == 0);
    snprintf(file, sizeof(file), "%s/org.example.Notes.desktop", apps_h);

    const char *old_xh = getenv("XDG_DATA_HOME");
    const char *old_xd = getenv("XDG_DATA_DIRS");
    char *save_xh = old_xh ? strdup(old_xh) : NULL;
    char *save_xd = old_xd ? strdup(old_xd) : NULL;
    assert(setenv("XDG_DATA_HOME", xh, 1) == 0);
    assert(setenv("XDG_DATA_DIRS", xd, 1) == 0);

    struct {
        const char *body;
        size_t      want;
    } cases[] = {
        { "[Desktop Entry]\nType=Application\nName=Notes\nExec=/bin/true\n", 1u },
        { "[Desktop Entry]\nType=Application\nName = Notes\nExec=/bin/true\n", 1u },
        { "[Desktop Entry]\nType=Application\nName=Notes\nExec = /bin/true\n", 1u },
        { "[Desktop Entry]\nType = Application\nName\t=\tNotes\nExec \t= /bin/true\n", 1u },
        { "[Desktop Entry]\nType=Application\nName=Notes\nExec=/bin/true\nHidden = true\n", 0u },
        { "[Desktop Entry]\nType=Application\nName=Notes\nExec=/bin/true\nHidden=true\n", 0u },
        { "[Desktop Entry]\nType=Application\nName=Notes\nExec=/bin/true\nNoDisplay = true\n", 0u },
        { "[Desktop Entry]\nType = Link\nName=Notes\nExec=/bin/true\n", 0u },
        { "[Desktop Entry]\nType=Application\nName=Notes\nExec =   \n", 0u },
        { "[Desktop Entry]\nType=Application\nName =   \nExec=/bin/true\n", 0u },
    };

    uint8_t *buf = (uint8_t *)calloc(1, 131072u);
    assert(buf != NULL);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        write_file(file, cases[i].body);
        memset(buf, 0, 131072u);
        uint64_t n = gui2_linux_scan_apps_buf(buf, 131072u);
        assert(n < 131072u);
        assert(count_desktop_rows((const char *)buf, "org.example.Notes", "Notes") == cases[i].want);
    }

    // User-level `Hidden = true` masks a visible system entry with the same desktop ID.
    char sys_file[400];
    snprintf(sys_file, sizeof(sys_file), "%s/org.example.Notes.desktop", apps_d);
    write_file(sys_file, "[Desktop Entry]\nType=Application\nName=Notes\nExec=/bin/true\n");
    write_file(file, "[Desktop Entry]\nType=Application\nName=Notes\nExec=/bin/true\nHidden = true\n");
    memset(buf, 0, 131072u);
    (void)gui2_linux_scan_apps_buf(buf, 131072u);
    assert(count_desktop_rows((const char *)buf, "org.example.Notes", "Notes") == 0u);
    unlink(sys_file);

    // Launching a .desktop file with spaces around '=' parses Exec/Name/TryExec/Path/Terminal.
    char launch_body[512];
    snprintf(launch_body, sizeof(launch_body),
             "[Desktop Entry]\nType = Application\nName = Notes\nTryExec = /bin/true\n"
             "Path = %s\nExec = /bin/true %%c\nTerminal = true\n", base);
    write_file(file, launch_body);
    g_spawn_calls = 0;
    assert(switchblade_mac_open_app_url((const uint8_t *)file, (uint64_t)strlen(file)) == 1u);
    assert(g_spawn_calls == 1);
    assert(g_spawn_term == true);
    assert(strcmp(g_spawn_wd, base) == 0);
    assert(strcmp(g_spawn_argv0, "/bin/true") == 0);
    assert(strcmp(g_spawn_argv1, "Notes") == 0);

    // Running-app matcher (read_desktop_target) also honors spaces around '=' on Exec and Hidden.
    char fake_proc[256], pdir[320], pcomm[360];
    snprintf(fake_proc, sizeof(fake_proc), "%s/proc", base);
    snprintf(pdir, sizeof(pdir), "%s/4242", fake_proc);
    snprintf(pcomm, sizeof(pcomm), "%s/comm", pdir);
    assert(mkdir(fake_proc, 0700) == 0 && mkdir(pdir, 0700) == 0);
    write_file(pcomm, "sbnotes\n");
    Gui2LinuxAppDir dir = { .prio = 0 };
    snprintf(dir.dir, sizeof(dir.dir), "%s", apps_h);
    write_file(file, "[Desktop Entry]\nType = Application\nName = Notes\nExec = /usr/bin/sbnotes\n");
    memset(buf, 0, 131072u);
    uint64_t rn = os_lin_running_apps_from(fake_proc, &dir, 1, geteuid(), getpid(), buf, 131072u);
    assert(rn > 0 && strstr((const char *)buf, "org.example.Notes.desktop") != NULL);
    write_file(file, "[Desktop Entry]\nType = Application\nName = Notes\nExec = /usr/bin/sbnotes\nHidden = true\n");
    memset(buf, 0, 131072u);
    rn = os_lin_running_apps_from(fake_proc, &dir, 1, geteuid(), getpid(), buf, 131072u);
    assert(rn == 0 || strstr((const char *)buf, "org.example.Notes.desktop") == NULL);

    free(buf);
    if (save_xh) { setenv("XDG_DATA_HOME", save_xh, 1); free(save_xh); } else unsetenv("XDG_DATA_HOME");
    if (save_xd) { setenv("XDG_DATA_DIRS", save_xd, 1); free(save_xd); } else unsetenv("XDG_DATA_DIRS");
    rm_rf(base);
}

int main(void) {
    test_proc_cpu_collisions_and_reuse();
    test_desktop_split_kv_unit();
    test_desktop_spaces_around_equals();
    printf("proc_desktop_linux_test: ok\n");
    return 0;
}

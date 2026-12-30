// Included by host_sec_tests.m. Exercise the final pipe read of a long speed test
// without connecting to a server. Other scripts must still keep the first 32 KiB.
static void test_speedtest_capture(void) {
    // A line-buffered child sees a terminal only on output. The callback
    // must precede exit and exclude the unterminated next reading.
    __block NSString *first = nil;
    int code = -1;
    NSString *result = gui2_subtask_run_streaming(@"/bin/sh",
        @[@"-c", @"test -t 1 && ! test -t 0 || exit 1; printf 'Download: 4 Mbps\\rUpl'; /bin/sleep 0.4; printf 'oad: 2 Mbps\\n'"],
        nil, nil, nil, nil, ^(NSString *lines) { if (!first) first = lines; }, 3, &code);
    SEC_CHECK(code == 0 && [first isEqualToString:@"Download: 4 Mbps\r"]);
    SEC_CHECK([result containsString:@"Upload: 2 Mbps"]);
    gui2_scripts_push_progress(@"speedtest:1:1", 0, @"first");
    gui2_scripts_push_progress(@"speedtest:1:1", 0, @"latest");
    gui2_scripts_push_result_record(@"other", 0, 0, @"done");
    uint8_t wire[256];
    uint64_t n1 = switchblade_mac_script_read(0, wire, sizeof wire);
    SEC_CHECK(n1 > 0uLL && n1 <= sizeof wire && memmem(wire, (size_t)n1, "other\tdone", 10) != NULL);
    uint64_t n2 = switchblade_mac_script_read(0, wire, sizeof wire);
    SEC_CHECK(n2 > 0uLL && n2 <= sizeof wire && memmem(wire, (size_t)n2, "speedtest:1:1:live\tlatest", 25) != NULL);

    NSData *summary = [@"\rDownload: 88.2 Mbps\nUpload: 8.7 Mbps\n" dataUsingEncoding:NSUTF8StringEncoding];
    for (int tail = 0; tail <= 1; tail++) {
        NSPipe *pipe = [NSPipe pipe];
        [pipe.fileHandleForWriting writeData:summary];
        [pipe.fileHandleForWriting closeFile];
        NSMutableData *buffer = [NSMutableData dataWithLength:SCRIPT_OUTPUT_MAX];
        SEC_CHECK(subtask_io_loop(pipe.fileHandleForReading.fileDescriptor, NULL, nil, subtask_now_s() + 1, tail != 0, buffer, nil, nil, NULL));
        SEC_CHECK(buffer.length == SCRIPT_OUTPUT_MAX);
        NSData *end = [buffer subdataWithRange:NSMakeRange(buffer.length - summary.length, summary.length)];
        SEC_CHECK([end isEqualToData:summary] == (tail != 0));
    }

    // Multi-argument NUL-encoded script argv (#351): preserves empty positional slots, caps at 3,
    // never invokes a shell, and rejects oversized or invalid-UTF-8 payloads.
    bool ok = false;
    const uint8_t sparse[] = "\0second\0$(echo bad)\0fourth\0";
    NSArray<NSString *> *decoded = script_decode_args(sparse, sizeof(sparse) - 1u, true, &ok);
    SEC_CHECK(ok && decoded.count == 3u);
    SEC_CHECK([decoded[0] isEqualToString:@""]);
    SEC_CHECK([decoded[1] isEqualToString:@"second"]);
    SEC_CHECK([decoded[2] isEqualToString:@"$(echo bad)"]);

    const uint8_t bad_utf8[] = { 0xff, 0x00 };
    SEC_CHECK(script_decode_args(bad_utf8, sizeof(bad_utf8), true, &ok) == nil && !ok);
    SEC_CHECK(script_decode_args(sparse, (uint64_t)GUI2_SUBTASK_ENV_MAX + 1u, true, &ok) == nil && !ok);
    SEC_CHECK(script_decode_args(NULL, 1u, true, &ok) == nil && !ok);
    NSArray<NSString *> *empty = script_decode_args(NULL, 0u, true, &ok);
    SEC_CHECK(ok && empty.count == 0u);

    NSString *tmp_dir = [NSTemporaryDirectory() stringByAppendingPathComponent:
        [NSString stringWithFormat:@"sb-args-%d", (int)getpid()]];
    [[NSFileManager defaultManager] createDirectoryAtPath:tmp_dir withIntermediateDirectories:YES attributes:nil error:nil];
    NSString *probe = [tmp_dir stringByAppendingPathComponent:@"argv.sh"];
    NSString *body = @"#!/bin/sh\nprintf '%s|%s|%s|%s|%s' \"$#\" \"$1\" \"$2\" \"$3\" \"${SWITCHBLADE_ARG:-NONE}\"\n";
    SEC_CHECK([body writeToFile:probe atomically:YES encoding:NSUTF8StringEncoding error:nil]);
    SEC_CHECK(chmod(probe.fileSystemRepresentation, 0700) == 0);
    const char *pp = probe.UTF8String;
    const uint8_t payload[] = "\0two words\0;id\0";
    SEC_CHECK(gui2_scripts_run_async(NULL, NULL, false, (const uint8_t *)pp, strlen(pp),
        2uLL | SCRIPT_ARGV_NUL_BIT, payload, sizeof(payload) - 1u, NULL, 0u, NULL, 0u, NULL, 0u) == 1uLL);
    uint8_t out_buf[512];
    uint64_t got_n = 0;
    for (int tries = 0; tries < 100 && got_n == 0; tries++) {
        got_n = switchblade_mac_script_read(0, out_buf, sizeof(out_buf));
        if (got_n == 0) usleep(10000);
    }
    const char *want = "3||two words|;id|NONE";
    SEC_CHECK(got_n > 0uLL && memmem(out_buf, (size_t)got_n, want, strlen(want)) != NULL);

    // Direct child exit must not wait for pipe EOF when a background descendant holds
    // stdout/stderr open (#823).
    {
        NSPipe *open_pipe = [NSPipe pipe];
        NSData *msg = [@"buffered before exit\n" dataUsingEncoding:NSUTF8StringEncoding];
        [open_pipe.fileHandleForWriting writeData:msg];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        dispatch_semaphore_signal(done);
        NSMutableData *buf = [NSMutableData data];
        bool saw_exit = false;
        double t0 = subtask_now_s();
        SEC_CHECK(subtask_io_loop(open_pipe.fileHandleForReading.fileDescriptor, NULL, nil,
                                  t0 + 5.0, false, buf, nil, done, &saw_exit));
        SEC_CHECK(saw_exit && (subtask_now_s() - t0) < 1.0);
        SEC_CHECK([buf isEqualToData:msg]);
        [open_pipe.fileHandleForWriting closeFile];
        [open_pipe.fileHandleForReading closeFile];
    }
    int want_codes[2] = { 0, 7 };
    for (int ci = 0; ci < 2; ci++) {
        NSString *pid_file = [tmp_dir stringByAppendingPathComponent:
            [NSString stringWithFormat:@"bg-%d.pid", ci]];
        NSString *cmd = [NSString stringWithFormat:
            @"echo 'Keeping the display awake'; /bin/sleep 20 & echo $! > \"$1\"; exit %d", want_codes[ci]];
        int bg_code = -1;
        double t0 = subtask_now_s();
        NSString *bg_out = gui2_subtask_run_blocking(@"/bin/sh", @[ @"-c", cmd, @"_", pid_file ],
                                                     nil, nil, nil, nil, 5.0, &bg_code);
        double elapsed = subtask_now_s() - t0;
        SEC_CHECK(bg_code == want_codes[ci]);
        SEC_CHECK(elapsed < 2.0);
        SEC_CHECK([bg_out isEqualToString:@"Keeping the display awake\n"]);
        NSString *pid_str = [NSString stringWithContentsOfFile:pid_file encoding:NSUTF8StringEncoding error:nil];
        pid_t bg_pid = (pid_t)[pid_str intValue];
        SEC_CHECK(bg_pid > 1);
        if (bg_pid > 1) {
            SEC_CHECK(kill(bg_pid, 0) == 0);
            (void)kill(bg_pid, SIGTERM);
        }
    }
    [[NSFileManager defaultManager] removeItemAtPath:tmp_dir error:nil];
}

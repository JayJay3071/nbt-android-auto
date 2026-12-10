/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * Host tests for nbt_decoder_policy.h: may another nbt_decoder start in this boot, and the marker files that decide it.
 *
 * Scope: the pure decision table and the marker files in a temporary directory. The car, its stream, the window server
 * and nbt_decoder's real calls are NOT involved: a "crash" below is the test stopping after one step of the same
 * dec_mark_* calls nbt_decoder.c makes, and "a reboot" is the directory being emptied (the runtime folder is RAM).
 * The order of those calls inside nbt_decoder.c is checked as a source contract (test_source_order): it reads
 * nbt_decoder.c as text and checks that the marker calls sit where this header's documentation says. That is a check on
 * the text of the file, not a run of it.
 *
 * Build and run (from the repository root; add -fsanitize=address,undefined for the sanitizers):
 *   gcc -std=gnu99 -Wall -Wextra -Werror -pedantic -I src/android_auto/decoder \
 *       -DDECODER_SOURCE='"src/android_auto/decoder/nbt_decoder.c"' \
 *       src/android_auto/decoder/test_decoder_policy.c -o <tmp>/t && <tmp>/t
 * Negative controls (these builds are expected to FAIL tests; they model the behaviour before the change):
 *   -DNEG_LEGACY_POLICY  a decoder is started whatever the markers say (the service before decoder_ready() looked at
 *                        decoder.creating / streamed for anything but a flag)
 *   -DNEG_NO_CREATING    no marker before the car's stream calls (the crash window is open)
 */
#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nbt_decoder_policy.h"

#ifndef DECODER_SOURCE
#define DECODER_SOURCE "nbt_decoder.c"
#endif

#ifdef NEG_LEGACY_POLICY
static int legacy_decision(int running, int streamed, int creating, int hwfail)
{
    (void)streamed;
    (void)creating;
    return running ? DEC_RUNNING : hwfail ? DEC_SPAWN_CPU : DEC_SPAWN;
}
#define dec_decision_for legacy_decision
#endif

#ifdef NEG_NO_CREATING
static int legacy_before_create(void)
{
    return 0;
}
#define dec_mark_before_create legacy_before_create
#endif

static char g_msg[240];
static int g_checks;

#define EXPECT_EQ(actual, expected) \
    do { \
        const long long a_ = (long long)(actual); \
        const long long e_ = (long long)(expected); \
        ++g_checks; \
        if (a_ != e_) { \
            snprintf(g_msg, sizeof g_msg, "line %d: %s is %lld, expected %lld", __LINE__, #actual, a_, e_); \
            return 1; \
        } \
    } while (0)

static char g_dir[128];

static void fresh(void)
{
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf %s && mkdir -p %s", g_dir, g_dir);
    if (system(cmd) != 0)
        exit(2);
    if (chdir(g_dir) != 0)
        exit(2);
}

/* ---- decision table ---- */

static int test_decision_table(void)
{
    int running, streamed, creating, hwfail;
    for (running = 0; running < 2; ++running)
        for (streamed = 0; streamed < 2; ++streamed)
            for (creating = 0; creating < 2; ++creating)
                for (hwfail = 0; hwfail < 2; ++hwfail) {
                    const int d = dec_decision_for(running, streamed, creating, hwfail);
                    int want;
                    if (running)
                        want = DEC_RUNNING;
                    else if (streamed || creating)
                        want = DEC_BLOCKED;
                    else
                        want = hwfail ? DEC_SPAWN_CPU : DEC_SPAWN;
                    EXPECT_EQ(d, want);
                }
    return 0;
}

static int test_running_is_never_ended_by_the_decision(void)
{
    /* the decision never asks to end a running decoder, whatever the markers say */
    int streamed, creating, hwfail;
    for (streamed = 0; streamed < 2; ++streamed)
        for (creating = 0; creating < 2; ++creating)
            for (hwfail = 0; hwfail < 2; ++hwfail)
                EXPECT_EQ(dec_decision_for(1, streamed, creating, hwfail), DEC_RUNNING);
    return 0;
}

static int test_adopt_table(void)
{
    EXPECT_EQ(dec_adopt_mismatched(1, 1), DEC_ADOPT);   /* decoder mode, a stream may exist: kept */
    EXPECT_EQ(dec_adopt_mismatched(1, 0), DEC_END);     /* no stream yet: may be replaced */
    EXPECT_EQ(dec_adopt_mismatched(0, 1), DEC_ADOPT);   /* no decoder mode, a stream may exist: still kept */
    EXPECT_EQ(dec_adopt_mismatched(0, 0), DEC_END);
    return 0;
}

/* ---- the marker protocol, as nbt_decoder.c runs it ---- */

static int test_fresh_boot_spawns(void)
{
    fresh();
    EXPECT_EQ(dec_stream_may_exist(), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_SPAWN);
    return 0;
}

static int test_normal_stream_blocks_second_decoder(void)
{
    fresh();
    EXPECT_EQ(dec_mark_before_create(), 0);
    EXPECT_EQ(dec_mark_after_create(), 0);
    EXPECT_EQ(dec_stream_may_exist(), 1);
    EXPECT_EQ(dec_decide_from_files(0), DEC_BLOCKED);
    EXPECT_EQ(dec_decide_from_files(1), DEC_RUNNING);   /* the one that has the stream keeps running */
    return 0;
}

static int test_crash_after_before_create_blocks(void)
{
    /* the process died inside the car's calls: the stream may exist, no streamed marker was written */
    fresh();
    EXPECT_EQ(dec_mark_before_create(), 0);
    EXPECT_EQ(dec_mark_exists(DEC_MARK_STREAMED), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_BLOCKED);
    return 0;
}

static int test_error_return_allows_cpu_retry(void)
{
    /* the calls returned an error (the car refused the hardware decoder): no stream is assumed, a retry in the same
     * process (the CPU path) writes the marker again and succeeds */
    fresh();
    EXPECT_EQ(dec_mark_before_create(), 0);
    dec_mark_create_failed();
    EXPECT_EQ(dec_stream_may_exist(), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_SPAWN);
    EXPECT_EQ(dec_mark_before_create(), 0);
    EXPECT_EQ(dec_mark_after_create(), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_BLOCKED);
    return 0;
}

static int test_late_error_keeps_creating_and_retry_tolerates_it(void)
{
    /* VideoConfigure succeeded, then VideoBufferCreate / VideoStreamCreate returned an error: the marker stays */
    fresh();
    EXPECT_EQ(dec_mark_before_create(), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_BLOCKED);
    EXPECT_EQ(dec_mark_before_create(), 0);   /* the in-process retry writes it again */
    EXPECT_EQ(dec_mark_after_create(), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_BLOCKED);
    return 0;
}

static int test_creating_marker_cannot_be_written(void)
{
    /* a directory of that name: open() fails; nbt_decoder then makes no call at all */
    fresh();
    if (mkdir(DEC_MARK_CREATING, 0755) != 0)
        return 2;
    EXPECT_EQ(dec_mark_before_create(), -1);
    return 0;
}

static int test_streamed_marker_cannot_be_written_creating_still_blocks(void)
{
    fresh();
    EXPECT_EQ(dec_mark_before_create(), 0);
    if (mkdir(DEC_MARK_STREAMED, 0755) != 0)
        return 2;
    EXPECT_EQ(dec_mark_after_create(), -1);   /* reported by nbt_decoder, does not change the decision */
    rmdir(DEC_MARK_STREAMED);
    EXPECT_EQ(dec_decide_from_files(0), DEC_BLOCKED);
    return 0;
}

static int test_hwfail_without_stream_marker(void)
{
    fresh();
    EXPECT_EQ(dec_mark_write(DEC_MARK_HWFAIL), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_SPAWN_CPU);
    return 0;
}

static int test_hwfail_after_stream_is_blocked_not_cpu(void)
{
    /* hw_give_up() is always after the stream: no second decoder, with or without --hw */
    fresh();
    EXPECT_EQ(dec_mark_before_create(), 0);
    EXPECT_EQ(dec_mark_after_create(), 0);
    EXPECT_EQ(dec_mark_write(DEC_MARK_HWFAIL), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_BLOCKED);
    return 0;
}

static int test_markers_are_empty_files(void)
{
    struct stat st;
    fresh();
    EXPECT_EQ(dec_mark_before_create(), 0);
    EXPECT_EQ(dec_mark_after_create(), 0);
    EXPECT_EQ(stat(DEC_MARK_CREATING, &st), 0);
    EXPECT_EQ((long long)st.st_size, 0);   /* existence is the information: no partial content to read */
    EXPECT_EQ(stat(DEC_MARK_STREAMED, &st), 0);
    EXPECT_EQ((long long)st.st_size, 0);
    return 0;
}

static int test_new_boot_clears_everything(void)
{
    /* /fs/ram3 is RAM: after a restart of the head unit the directory is new */
    fresh();
    EXPECT_EQ(dec_mark_before_create(), 0);
    EXPECT_EQ(dec_mark_after_create(), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_BLOCKED);
    fresh();   /* the model of the reboot */
    EXPECT_EQ(dec_decide_from_files(0), DEC_SPAWN);
    return 0;
}

static int test_markers_of_other_names_do_not_block(void)
{
    /* only decoder.creating and decoder.streamed take part in the protocol: a file of another name (here
     * decoder.picture) left behind by hand is not read */
    fresh();
    EXPECT_EQ(dec_mark_write("decoder.picture"), 0);
    EXPECT_EQ(dec_decide_from_files(0), DEC_SPAWN);
    return 0;
}

/* ---- source contract: where nbt_decoder.c makes the calls ---- */

static char* read_all(const char* path)
{
    FILE* f = fopen(path, "rb");
    long n;
    char* buf;
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (char*)malloc((size_t)n + 1);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = 0;
    }
    fclose(f);
    if (buf)
        buf[n] = 0;
    return buf;
}

static const char* find_after(const char* from, const char* needle)
{
    return from ? strstr(from, needle) : 0;
}

static int count_in(const char* from, const char* to, const char* needle)
{
    int n = 0;
    const char* p = from;
    const size_t len = strlen(needle);
    while ((p = strstr(p, needle)) != 0 && p < to) {
        ++n;
        p += len;
    }
    return n;
}

static char* g_src;   /* nbt_decoder.c, read before the tests change the working directory */

static int test_source_order(void)
{
    const char *fn, *end, *before, *configure, *stream, *after, *source;
    const char* all_end;
    if (!g_src) {
        snprintf(g_msg, sizeof g_msg, "cannot read %s", DECODER_SOURCE);
        return 1;
    }
    all_end = g_src + strlen(g_src);
    fn = strstr(g_src, "static int car_stream_with(");
    EXPECT_EQ(fn != 0, 1);
    end = find_after(fn, "static int car_stream(int w, int h)");
    EXPECT_EQ(end != 0, 1);
    before = find_after(fn, "dec_mark_before_create()");
    configure = find_after(fn, "nv_method(nv, NV_CONFIGURE)");
    stream = find_after(fn, "nv_method(nv, NV_STREAM)");
    after = find_after(fn, "dec_mark_after_create()");
    source = find_after(fn, "nv_method(nv, NV_SOURCE)");
    EXPECT_EQ(before != 0 && configure != 0 && stream != 0 && after != 0 && source != 0, 1);
    EXPECT_EQ(before < end && source < end, 1);
    EXPECT_EQ(before < configure, 1);   /* creating before the first call that takes the stream's id */
    EXPECT_EQ(configure < stream, 1);
    EXPECT_EQ(stream < after, 1);       /* streamed after VideoStreamCreate succeeded ... */
    EXPECT_EQ(after < source, 1);       /* ... and before anything else is done with the stream */
    /* only the VideoConfigure error return takes the creating marker away; the buffer and VideoStreamCreate errors keep
     * it; the failed-write path before it must not */
    EXPECT_EQ(count_in(configure, after, "dec_mark_create_failed()"), 1);
    EXPECT_EQ(find_after(configure, "dec_mark_create_failed()") < find_after(configure, "sub_mixer(w, h, out_h)"), 1);
    EXPECT_EQ(count_in(fn, before, "dec_mark_create_failed()"), 0);
    /* nothing else in the file names the marker files directly */
    EXPECT_EQ(count_in(g_src, all_end, "\"decoder.streamed\"") + count_in(g_src, all_end, "\"decoder.creating\""), 0);
    return 0;
}

struct test {
    const char* name;
    int (*fn)(void);
};

static const struct test g_tests[] = {
    {"decision table (all 16 combinations)", test_decision_table},
    {"a running decoder is never ended by the decision", test_running_is_never_ended_by_the_decision},
    {"adopt / end table for a decoder with other arguments", test_adopt_table},
    {"fresh boot: a decoder may start", test_fresh_boot_spawns},
    {"normal stream: no second decoder, the owner keeps running", test_normal_stream_blocks_second_decoder},
    {"crash after the creating marker: blocked", test_crash_after_before_create_blocks},
    {"error return: no stream assumed, CPU retry allowed, then blocked", test_error_return_allows_cpu_retry},
    {"late error keeps creating; retry tolerates the existing marker", test_late_error_keeps_creating_and_retry_tolerates_it},
    {"creating marker cannot be written: no call", test_creating_marker_cannot_be_written},
    {"streamed marker cannot be written: creating still blocks", test_streamed_marker_cannot_be_written_creating_still_blocks},
    {"decoder.hwfail without a stream marker: CPU start", test_hwfail_without_stream_marker},
    {"decoder.hwfail after the stream: blocked, not a CPU start", test_hwfail_after_stream_is_blocked_not_cpu},
    {"markers are empty files", test_markers_are_empty_files},
    {"new boot (empty RAM folder): start allowed", test_new_boot_clears_everything},
    {"foreign marker names are not read", test_markers_of_other_names_do_not_block},
    {"nbt_decoder.c: marker calls in the documented order (text contract)", test_source_order},
};

int main(void)
{
    unsigned i, failed = 0;
    const unsigned n = sizeof g_tests / sizeof g_tests[0];
    snprintf(g_dir, sizeof g_dir, "/tmp/nbt-policy-test-%d", (int)getpid());
    g_src = read_all(DECODER_SOURCE);
    for (i = 0; i < n; ++i) {
        int r;
        g_msg[0] = 0;
        r = g_tests[i].fn();
        printf("%s %s%s%s\n", r ? "FAIL" : "PASS", g_tests[i].name, r ? ": " : "", r ? g_msg : "");
        if (r)
            ++failed;
    }
    {
        char cmd[300];
        if (chdir("/") == 0) {
            snprintf(cmd, sizeof cmd, "rm -rf %s", g_dir);
            if (system(cmd) != 0)
                printf("cleanup failed\n");
        }
    }
    free(g_src);
    printf("%u tests, %d checks, %u passed, %u failed, 0 skipped\n", n, g_checks, n - failed, failed);
    return failed ? 1 : 0;
}

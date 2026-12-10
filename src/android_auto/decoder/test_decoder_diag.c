/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * Host tests for nbt_decoder_diag.h (which video-call results get a passive diagnostic line, and its text) and a text
 * contract on nbt_decoder.c: the diagnostic code only writes log lines.
 *
 * Scope: the pure sampling rule and the line format. The text contract reads nbt_decoder.c as text and checks that the
 * diagnostic helpers contain no call into the car and that no `if (g_diag)` statement is followed closely by one; that
 * is a check on the text of the file, not a proof about the compiled program (a reviewer still reads the diff).
 *
 * Build and run (from the repository root):
 *   gcc -std=gnu99 -Wall -Wextra -Werror -pedantic -I src/android_auto/decoder \
 *       -DDECODER_SOURCE='"src/android_auto/decoder/nbt_decoder.c"' \
 *       src/android_auto/decoder/test_decoder_diag.c -o <tmp>/t && <tmp>/t
 * Negative controls (expected to FAIL tests):
 *   -DNEG_LOG_EVERYTHING  every result is written (a long run floods the log)
 *   -DNEG_NO_TRANSITION   the change from successes to failures and back is not marked
 */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nbt_decoder_diag.h"

#ifndef DECODER_SOURCE
#define DECODER_SOURCE "nbt_decoder.c"
#endif

#ifdef NEG_LOG_EVERYTHING
static int everything(struct diag_run* r, int failed, long* ended)
{
    (void)r;
    (void)failed;
    *ended = 0;
    return DIAG_LOG;
}
#define diag_sample everything
#endif

#ifdef NEG_NO_TRANSITION
static int no_transition(struct diag_run* r, int failed, long* ended)
{
    const int what = diag_sample(r, failed, ended);
    return what == DIAG_LOG_TRANSITION ? DIAG_QUIET : what;
}
#define diag_sample no_transition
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

static int count_kind(int ok_count, int fail_count, int* logged_ok, int* logged_fail, int* transitions)
{
    struct diag_run r = {0};
    long ended;
    int i;
    *logged_ok = *logged_fail = *transitions = 0;
    for (i = 0; i < ok_count; ++i) {
        const int w = diag_sample(&r, 0, &ended);
        if (w == DIAG_LOG)
            ++*logged_ok;
        else if (w == DIAG_LOG_TRANSITION)
            ++*transitions;
    }
    for (i = 0; i < fail_count; ++i) {
        const int w = diag_sample(&r, 1, &ended);
        if (w == DIAG_LOG)
            ++*logged_fail;
        else if (w == DIAG_LOG_TRANSITION)
            ++*transitions;
    }
    return 0;
}

static int test_first_result_is_a_transition(void)
{
    struct diag_run r = {0};
    long ended = 99;
    EXPECT_EQ(diag_sample(&r, 0, &ended), DIAG_LOG_TRANSITION);
    EXPECT_EQ(ended, 0);
    return 0;
}

static int test_success_run_is_sampled(void)
{
    int ok, fail, tr;
    count_kind(1000, 0, &ok, &fail, &tr);
    EXPECT_EQ(tr, 1);      /* the first success */
    EXPECT_EQ(ok, 10);     /* every 100th of the rest: 100, 200 ... 1000 */
    EXPECT_EQ(fail, 0);
    return 0;
}

static int test_failure_run_is_bounded(void)
{
    int ok, fail, tr;
    count_kind(5, 1000, &ok, &fail, &tr);
    /* the first failure is the transition; then results 2..10 and every 50th (50, 100 ... 1000): 9 + 20 */
    EXPECT_EQ(tr, 2);
    EXPECT_EQ(fail, 9 + 20);
    return 0;
}

static int test_transitions_report_the_run_that_ended(void)
{
    struct diag_run r = {0};
    long ended = -1;
    int i;
    for (i = 0; i < 7; ++i)
        diag_sample(&r, 0, &ended);
    EXPECT_EQ(diag_sample(&r, 1, &ended), DIAG_LOG_TRANSITION);
    EXPECT_EQ(ended, 7);     /* 7 successes ended */
    for (i = 0; i < 4; ++i)
        diag_sample(&r, 1, &ended);
    EXPECT_EQ(diag_sample(&r, 0, &ended), DIAG_LOG_TRANSITION);
    EXPECT_EQ(ended, 5);     /* 5 failures ended */
    return 0;
}

static int test_each_call_has_its_own_state(void)
{
    struct diag_run run[DIAG_CALLS];
    long ended;
    memset(run, 0, sizeof(run));
    diag_sample(&run[DIAG_VIDEOFRAME], 1, &ended);
    diag_sample(&run[DIAG_VIDEOFRAME], 1, &ended);
    EXPECT_EQ(run[DIAG_VIDEOFRAME].run, -2);
    EXPECT_EQ(run[DIAG_RENDERFRAME].run, 0);
    EXPECT_EQ(run[DIAG_VIDEODECODE].run, 0);
    return 0;
}

static int test_format_failed_and_ok(void)
{
    char b[300];
    EXPECT_EQ(diag_format(b, sizeof b, 123456, 1765000000123LL, DIAG_VIDEOFRAME, 1, (int)0x800f0053u, 3000123, 1, 12,
                          "window=1024"),
              0);
    EXPECT_EQ(strcmp(b, "diag: mono=123456 wall=1765000000123 VideoFrame failed 0x800f0053 3000123 us run-ended=12 window=1024"), 0);
    EXPECT_EQ(diag_format(b, sizeof b, 5, 6, DIAG_RENDERFRAME, 0, 0, 11200, 0, 0, 0), 0);
    EXPECT_EQ(strcmp(b, "diag: mono=5 wall=6 VideoRenderFrame ok 0x00000000 11200 us"), 0);
    EXPECT_EQ(diag_format(b, sizeof b, 1, 2, DIAG_VIDEODECODE, 1, (int)0x80110053u, 3000000, 0, 0, ""), 0);
    EXPECT_EQ(strcmp(b, "diag: mono=1 wall=2 VideoDecode failed 0x80110053 3000000 us"), 0);
    return 0;
}

static int test_format_overflow_is_reported(void)
{
    char b[20];
    EXPECT_EQ(diag_format(b, sizeof b, 1, 2, DIAG_VIDEOFRAME, 1, -1, 3, 0, 0, "x"), -1);
    return 0;
}

static int test_clocks_are_separate_fields(void)
{
    char b[300];
    /* different values: the format must carry both, not one converted from the other */
    EXPECT_EQ(diag_format(b, sizeof b, 10, 99999, DIAG_VIDEOFRAME, 0, 0, 1, 0, 0, 0), 0);
    EXPECT_EQ(strstr(b, "mono=10 ") != 0 && strstr(b, "wall=99999 ") != 0, 1);
    return 0;
}

/* ---- text contract on nbt_decoder.c ---- */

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

static int has_between(const char* from, const char* to, const char* needle)
{
    const char* p = strstr(from, needle);
    return p && p < to;
}

static int test_source_diag_only_logs(void)
{
    char* src = read_all(DECODER_SOURCE);
    const char *begin, *end, *p;
    int uses = 0;
    if (!src) {
        snprintf(g_msg, sizeof g_msg, "cannot read %s", DECODER_SOURCE);
        return 1;
    }
    begin = strstr(src, "static int g_diag;");
    end = strstr(src, "static long read_number(");
    EXPECT_EQ(begin != 0 && end != 0 && begin < end, 1);
    /* the helper block makes no call into the car or the window */
    EXPECT_EQ(has_between(begin, end, "nv_method("), 0);
    EXPECT_EQ(has_between(begin, end, "window_set("), 0);
    EXPECT_EQ(has_between(begin, end, "g_car.visible"), 0);
    EXPECT_EQ(has_between(begin, end, "g_car.place"), 0);
    EXPECT_EQ(has_between(begin, end, "g_car.order"), 0);
    /* the statement of an `if (g_diag)` (one line ending in ";" or a block closed by a line of 4 spaces and "}") has no
     * car call in it */
    for (p = strstr(end, "if (g_diag)"); p; p = strstr(p + 1, "if (g_diag)")) {
        char stmt[600];
        const char* q = p + strlen("if (g_diag)");
        size_t len;
        const char* stop;
        while (*q == ' ' || *q == '\n')
            ++q;
        stop = *q == '{' ? strstr(q, "\n    }\n") : strstr(q, ";\n");
        len = stop ? (size_t)(stop - p) : strlen(p);
        if (len > sizeof(stmt) - 1)
            len = sizeof(stmt) - 1;
        memcpy(stmt, p, len);
        stmt[len] = 0;
        EXPECT_EQ(strstr(stmt, "nv_method(") != 0, 0);
        EXPECT_EQ(strstr(stmt, "window_set(") != 0, 0);
        EXPECT_EQ(strstr(stmt, "g_car.") != 0 && strstr(stmt, "g_car.window") == 0 && strstr(stmt, "g_car.stream") == 0 &&
                      strstr(stmt, "g_car.buffers") == 0,
                  0);
        ++uses;
    }
    free(src);
    EXPECT_EQ(uses >= 6, 1);   /* it is used: identity, window, VideoFrame, VideoRenderFrame (2), VideoDecode, notes */
    return 0;
}

static int test_source_diag_is_off_by_default(void)
{
    char* src = read_all(DECODER_SOURCE);
    const char* p;
    if (!src) {
        snprintf(g_msg, sizeof g_msg, "cannot read %s", DECODER_SOURCE);
        return 1;
    }
    p = strstr(src, "g_diag = !g_opt.bench && access(RT_DIR \"/decoder.diag\", F_OK) == 0;");
    EXPECT_EQ(p != 0, 1);
    EXPECT_EQ(strstr(src, "static int g_diag;") != 0, 1);   /* zero initialised: off unless the file is there */
    free(src);
    return 0;
}

struct test {
    const char* name;
    int (*fn)(void);
};

static const struct test g_tests[] = {
    {"the first result is a transition", test_first_result_is_a_transition},
    {"a long success run is sampled (every 100th)", test_success_run_is_sampled},
    {"a long failure run is bounded (10, then every 50th)", test_failure_run_is_bounded},
    {"transitions report the length of the run that ended", test_transitions_report_the_run_that_ended},
    {"every call kind has its own state", test_each_call_has_its_own_state},
    {"line format: failed and ok", test_format_failed_and_ok},
    {"line format: overflow is reported", test_format_overflow_is_reported},
    {"line format: monotonic and wall clock are separate fields", test_clocks_are_separate_fields},
    {"nbt_decoder.c: diagnostic code only writes log lines (text contract)", test_source_diag_only_logs},
    {"nbt_decoder.c: diagnostics are off unless decoder.diag exists (text contract)", test_source_diag_is_off_by_default},
};

int main(void)
{
    unsigned i, failed = 0;
    const unsigned n = sizeof g_tests / sizeof g_tests[0];
    for (i = 0; i < n; ++i) {
        int r;
        g_msg[0] = 0;
        r = g_tests[i].fn();
        printf("%s %s%s%s\n", r ? "FAIL" : "PASS", g_tests[i].name, r ? ": " : "", r ? g_msg : "");
        if (r)
            ++failed;
    }
    printf("%u tests, %d checks, %u passed, %u failed, 0 skipped\n", n, g_checks, n - failed, failed);
    return failed ? 1 : 0;
}

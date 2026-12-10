/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * Host test for native_service's decoder-spawn decisions (keep_decoder, decoder_ready) against the marker files of
 * decoder/nbt_decoder_policy.h. The code under test is not copied: the harness includes the text of
 * nbt_native_service.c between "static void argv_text(" and the end of decoder_ready() (extract_spawn_block.sh makes
 * that file), so the same test source can run against the service as it is on this branch AND against an older
 * revision of the file.
 *
 * What is real: the decision code, the marker files (in a temporary directory that is the working directory, as for the
 * service in /fs/ram3/nbt-aa-native). What is a stand-in: the processes (Child, alive, end, spawn, kill, pidin), so no
 * process is started or signalled, and the car, its stream and the window server do not exist here. A pass is no proof
 * that the head unit behaves this way; it shows that the service asks nbt_decoder to start, or does not, in the
 * situations below.
 *
 * Build and run (from the repository root; BLOCK = the extracted block, see extract_spawn_block.sh):
 *   src/android_auto/extract_spawn_block.sh <file> > <tmp>/block.inc
 *   gcc -std=gnu99 -Wall -Wextra -DBLOCK_FILE='"<tmp>/block.inc"' -I src/android_auto \
 *       src/android_auto/test_decoder_spawn.c -o <tmp>/t && <tmp>/t
 * Against an older nbt_native_service.c (git show <rev>:src/android_auto/nbt_native_service.c > <tmp>/old.c): the same
 * with -DBLOCK_FILE for the block extracted from that file. The tests of the new behaviour are expected to FAIL there.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "decoder/nbt_decoder_policy.h"

#define DECODER_LIBRARY_PATH "/lib"
#define CINEMO_LIBRARY_PATH "/lib"

typedef struct {
    pid_t pid;
    int status;
    int adopted;
} Child;

static volatile sig_atomic_t stopping;
static int g_reboot;

/* ---- stand-ins for processes ---- */
static int g_running[8];      /* pids that "exist" */
static int g_nrunning;
static int g_ended;           /* end() calls */
static int g_spawned;         /* spawn() calls */
static char g_spawn_args[512];
static const char* g_pidin_text = "";

static int running_pid(pid_t pid)
{
    int i;
    for (i = 0; i < g_nrunning; ++i)
        if (g_running[i] == (int)pid)
            return 1;
    return 0;
}

static void forget_pid(pid_t pid)
{
    int i;
    for (i = 0; i < g_nrunning; ++i)
        if (g_running[i] == (int)pid)
            g_running[i] = 0;
}

static int fake_kill(pid_t pid, int sig)
{
    if (sig == 0)
        return running_pid(pid) ? 0 : -1;
    return 0;
}

static FILE* fake_popen(const char* cmd, const char* mode)
{
    FILE* f = tmpfile();
    (void)cmd;
    (void)mode;
    if (f) {
        fputs(g_pidin_text, f);
        rewind(f);
    }
    return f;
}

static int fake_pclose(FILE* f)
{
    return fclose(f);
}

#define kill fake_kill
#define popen fake_popen
#define pclose fake_pclose

static int alive(Child* c)
{
    if (!c->pid)
        return 0;
    if (running_pid(c->pid))
        return 1;
    c->pid = 0;
    c->adopted = 0;
    return 0;
}

static void end(Child* c)
{
    if (!alive(c))
        return;
    ++g_ended;
    forget_pid(c->pid);
    c->pid = 0;
    c->adopted = 0;
}

static long long ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* the decoder "starts": http.ready appears at once, as when nbt_decoder waits for a writer */
static Child spawn(char* const args[], const char* input, const char* log)
{
    Child c = {4242, 0, 0};
    size_t n = 0;
    int i;
    (void)input;
    (void)log;
    g_spawn_args[0] = 0;
    for (i = 0; args[i]; ++i)
        n += (size_t)snprintf(g_spawn_args + n, sizeof(g_spawn_args) - n, "%s%s", n ? " " : "", args[i]);
    ++g_spawned;
    g_running[g_nrunning++] = 4242;
    {
        int fd = open("http.ready", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
            close(fd);
    }
    return c;
}

/* ---- the code under test ---- */
#include BLOCK_FILE

/* ---- test plumbing ---- */
static int g_checks, g_failed_checks;
static char g_dir[256];

#define CHECK(cond) \
    do { \
        ++g_checks; \
        if (!(cond)) { \
            ++g_failed_checks; \
            printf("    check failed: %s (line %d)\n", #cond, __LINE__); \
            ok_ = 0; \
        } \
    } while (0)

static void touch_file(const char* name)
{
    int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
        close(fd);
}

static int exists(const char* name)
{
    return access(name, F_OK) == 0;
}

/* a fresh runtime directory and fresh stand-ins */
static void fresh(void)
{
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p %s", g_dir, g_dir);
    if (system(cmd) != 0)
        exit(2);
    if (chdir(g_dir) != 0)
        exit(2);
    memset(g_running, 0, sizeof(g_running));
    g_nrunning = 0;
    g_ended = 0;
    g_spawned = 0;
    g_spawn_args[0] = 0;
    g_pidin_text = "";
    g_reboot = 0;
}

static void write_text(const char* name, const char* text)
{
    FILE* f = fopen(name, "w");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static char* g_argv_hw[] = {"./nbt_decoder", "--input", "annexb.fifo", "--hw", 0};
static char* g_argv_cpu[] = {"./nbt_decoder", "--input", "annexb.fifo", 0};

/* ---- decoder_ready ---- */

static int t_spawn_without_markers(void)
{
    int ok_ = 1;
    Child d = {0, 0, 0};
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    CHECK(decoder_ready(&d, argv, 1) == 1);
    CHECK(g_spawned == 1);
    CHECK(strstr(g_spawn_args, "--hw") != 0);
    CHECK(!exists("reboot.required"));
    CHECK(g_reboot == 0);
    CHECK(exists("decoder.pid"));
    return ok_;
}

static int t_no_second_decoder_after_streamed(void)
{
    int ok_ = 1;
    Child d = {0, 0, 0};
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    touch_file("decoder.streamed");
    CHECK(decoder_ready(&d, argv, 2) == 0);
    CHECK(g_spawned == 0);
    CHECK(exists("reboot.required"));
    CHECK(g_reboot == 1);
    CHECK(d.pid == 0);
    return ok_;
}

static int t_no_second_decoder_after_creating(void)
{
    int ok_ = 1;
    Child d = {0, 0, 0};
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    touch_file("decoder.creating");   /* it ended inside the calls that make the stream */
    CHECK(decoder_ready(&d, argv, 2) == 0);
    CHECK(g_spawned == 0);
    CHECK(exists("reboot.required"));
    return ok_;
}

static int t_hwfail_without_stream_marker_spawns_cpu(void)
{
    int ok_ = 1;
    Child d = {0, 0, 0};
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    touch_file("decoder.hwfail");
    CHECK(decoder_ready(&d, argv, 2) == 1);
    CHECK(g_spawned == 1);
    CHECK(strstr(g_spawn_args, "--hw") == 0);
    CHECK(!exists("reboot.required"));
    return ok_;
}

static int t_hwfail_with_stream_marker_blocked(void)
{
    int ok_ = 1;
    Child d = {0, 0, 0};
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    touch_file("decoder.streamed");   /* hw_give_up() is always after the stream */
    touch_file("decoder.hwfail");
    CHECK(decoder_ready(&d, argv, 2) == 0);
    CHECK(g_spawned == 0);
    CHECK(exists("reboot.required"));
    return ok_;
}

static int t_running_decoder_is_used_not_replaced(void)
{
    int ok_ = 1;
    Child d = {4242, 0, 1};
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    g_running[g_nrunning++] = 4242;
    touch_file("decoder.streamed");
    touch_file("http.ready");
    CHECK(decoder_ready(&d, argv, 3) == 1);
    CHECK(g_spawned == 0);
    CHECK(g_ended == 0);
    CHECK(!exists("reboot.required"));
    return ok_;
}

static int t_blocked_is_stable_over_calls(void)
{
    int ok_ = 1;
    Child d = {0, 0, 0};
    char* argv[8];
    int i;
    memcpy(argv, g_argv_cpu, sizeof(g_argv_cpu));
    fresh();
    touch_file("decoder.streamed");
    for (i = 0; i < 5; ++i)
        CHECK(decoder_ready(&d, argv, 10 + i) == 0);
    CHECK(g_spawned == 0);
    return ok_;
}

static int t_decoder_dies_after_stream_no_respawn(void)
{
    int ok_ = 1;
    Child d = {0, 0, 0};
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    CHECK(decoder_ready(&d, argv, 1) == 1);   /* first start */
    CHECK(g_spawned == 1);
    touch_file("decoder.streamed");           /* nbt_decoder created its stream */
    forget_pid(4242);                         /* ... and later ended (crash, hw_give_up) */
    unlink("http.ready");
    CHECK(alive(&d) == 0);
    CHECK(decoder_ready(&d, argv, 2) == 0);
    CHECK(g_spawned == 1);                    /* still only the first */
    CHECK(exists("reboot.required"));
    return ok_;
}

/* ---- keep_decoder ---- */

static void adopted_decoder(Child* d, const char* argv_line)
{
    d->pid = 0;
    d->status = 0;
    d->adopted = 0;
    write_text("decoder.pid", "4242\n");
    write_text("decoder.argv", argv_line);
    g_running[g_nrunning++] = 4242;
    g_pidin_text = "     4242      1 ./nbt_decoder --input annexb.fifo\n";
}

static int t_keep_same_arguments(void)
{
    int ok_ = 1;
    Child d;
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    adopted_decoder(&d, "./nbt_decoder --input annexb.fifo --hw\n");
    keep_decoder(&d, argv, 1);
    CHECK(d.pid == 4242);
    CHECK(g_ended == 0);
    CHECK(!exists("reboot.required"));
    return ok_;
}

static int t_keep_after_hwfail_cpu_arguments(void)
{
    int ok_ = 1;
    Child d;
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    adopted_decoder(&d, "./nbt_decoder --input annexb.fifo\n");   /* it runs without --hw: that is what it was given */
    keep_decoder(&d, argv, 1);
    CHECK(d.pid == 4242);
    CHECK(g_ended == 0);
    return ok_;
}

static int t_other_arguments_with_stream_not_ended(void)
{
    int ok_ = 1;
    Child d;
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    adopted_decoder(&d, "./nbt_decoder --input annexb.fifo --size 800x480\n");
    touch_file("decoder.streamed");
    keep_decoder(&d, argv, 1);
    CHECK(g_ended == 0);                 /* a healthy decoder is never ended */
    CHECK(d.pid == 4242);
    CHECK(running_pid(4242));
    CHECK(exists("reboot.required"));    /* the new arguments need a restart: the page says so */
    CHECK(g_reboot == 1);
    return ok_;
}

static int t_other_arguments_with_creating_marker_not_ended(void)
{
    int ok_ = 1;
    Child d;
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    adopted_decoder(&d, "./nbt_decoder --input annexb.fifo --size 800x480\n");
    touch_file("decoder.creating");
    keep_decoder(&d, argv, 1);
    CHECK(g_ended == 0);
    CHECK(running_pid(4242));
    return ok_;
}

static int t_other_arguments_before_any_stream_may_be_replaced(void)
{
    int ok_ = 1;
    Child d;
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    adopted_decoder(&d, "./nbt_decoder --input annexb.fifo --size 800x480\n");
    keep_decoder(&d, argv, 1);
    CHECK(g_ended == 1);                 /* it never got as far as a stream: as before */
    CHECK(!exists("decoder.pid"));
    CHECK(!exists("reboot.required"));
    return ok_;
}

static int t_no_decoder_mode_ends_decoder(void)
{
    int ok_ = 1;
    Child d;
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    adopted_decoder(&d, "./nbt_decoder --input annexb.fifo --hw\n");
    touch_file("decoder.streamed");
    keep_decoder(&d, argv, 0);           /* a car stream may exist: never ended, the mode applies after a restart */
    CHECK(g_ended == 0);
    CHECK(running_pid(4242));
    CHECK(exists("reboot.required"));
    return ok_;
}

static int t_no_decoder_mode_without_stream_ends_decoder(void)
{
    int ok_ = 1;
    Child d;
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    adopted_decoder(&d, "./nbt_decoder --input annexb.fifo --hw\n");
    keep_decoder(&d, argv, 0);           /* it never got as far as a stream: ended as before */
    CHECK(g_ended == 1);
    return ok_;
}

static int t_recorded_pid_is_another_program(void)
{
    int ok_ = 1;
    Child d;
    char* argv[8];
    memcpy(argv, g_argv_hw, sizeof(g_argv_hw));
    fresh();
    adopted_decoder(&d, "./nbt_decoder --input annexb.fifo --hw\n");
    g_pidin_text = "     4242      1 /bin/sh\n";   /* the pid belongs to something else now */
    keep_decoder(&d, argv, 1);
    CHECK(g_ended == 0);                 /* not touched */
    CHECK(d.pid == 0);
    CHECK(!exists("decoder.pid"));
    return ok_;
}

struct test {
    const char* name;
    int (*fn)(void);
    int new_behaviour;   /* 1 = covers the behaviour this change introduces (expected to fail on the old service) */
};

static const struct test g_tests[] = {
    {"decoder_ready: start without markers", t_spawn_without_markers, 0},
    {"decoder_ready: no second decoder after decoder.streamed", t_no_second_decoder_after_streamed, 1},
    {"decoder_ready: no second decoder after decoder.creating", t_no_second_decoder_after_creating, 1},
    {"decoder_ready: decoder.hwfail without stream marker starts without --hw", t_hwfail_without_stream_marker_spawns_cpu, 0},
    {"decoder_ready: decoder.hwfail with a stream marker starts nothing", t_hwfail_with_stream_marker_blocked, 1},
    {"decoder_ready: a running decoder is used, not replaced", t_running_decoder_is_used_not_replaced, 0},
    {"decoder_ready: blocked stays blocked over repeated calls", t_blocked_is_stable_over_calls, 1},
    {"decoder_ready: decoder dies after its stream, no respawn", t_decoder_dies_after_stream_no_respawn, 1},
    {"keep_decoder: same arguments kept", t_keep_same_arguments, 0},
    {"keep_decoder: running without --hw after a give-up kept", t_keep_after_hwfail_cpu_arguments, 0},
    {"keep_decoder: other arguments with decoder.streamed: not ended", t_other_arguments_with_stream_not_ended, 1},
    {"keep_decoder: other arguments with decoder.creating: not ended", t_other_arguments_with_creating_marker_not_ended, 1},
    {"keep_decoder: other arguments before any stream: replaced as before", t_other_arguments_before_any_stream_may_be_replaced, 0},
    {"keep_decoder: no decoder mode with a stream: not ended, restart prompt", t_no_decoder_mode_ends_decoder, 1},
    {"keep_decoder: no decoder mode without a stream ends the decoder", t_no_decoder_mode_without_stream_ends_decoder, 0},
    {"keep_decoder: recorded pid is another program: nothing signalled", t_recorded_pid_is_another_program, 0},
};

int main(void)
{
    unsigned i, failed = 0, new_failed = 0;
    const unsigned n = sizeof(g_tests) / sizeof(g_tests[0]);
    snprintf(g_dir, sizeof(g_dir), "/tmp/nbt-spawn-test-%d", (int)getpid());
    for (i = 0; i < n; ++i) {
        const int before = g_failed_checks;
        const int r = g_tests[i].fn();
        printf("%s %s\n", r ? "PASS" : "FAIL", g_tests[i].name);
        if (!r) {
            ++failed;
            if (g_tests[i].new_behaviour)
                ++new_failed;
        }
        (void)before;
    }
    {
        char cmd[300];
        if (chdir("/") == 0) {
            snprintf(cmd, sizeof(cmd), "rm -rf %s", g_dir);
            if (system(cmd) != 0)
                printf("cleanup failed\n");
        }
    }
    printf("%u tests, %d checks, %u passed, %u failed (%u of them cover the new behaviour), 0 skipped\n", n, g_checks,
           n - failed, failed, new_failed);
    return failed ? 1 : 0;
}

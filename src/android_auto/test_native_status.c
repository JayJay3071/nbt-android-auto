/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 the NBT Android Auto contributors
 *
 * Host test for what native_service writes about a running session into the HMI state file: native_status.h (the lines)
 * and the service's own report() / keep_reported() / status_poll(), which are not copied: the harness includes the text of
 * nbt_native_service.c between "static int g_phone_present;" and the end of status_poll() (the awk line below), so the same
 * test source runs against the service of this branch and against an older revision of the file (where report() has no
 * lines and status_poll() does not exist: the tests of the new behaviour fail there, by behaviour or by build error).
 *
 * What is real: the file formats, the checks of pid and time, the rewrite of the state file. What is a stand-in: the clock
 * (ms()), the processes (nothing is started), the files' paths (a temporary folder is the working directory). Whether
 * nbt_carplay and nbt_decoder write those files at the right moments is tested elsewhere (scripts/carplay_test.py with a
 * stage file, decoder/test_decoder_presented.c); a pass here does not show anything about a car.
 *
 * Build and run (repository root):
 *   awk '/^static int g_phone_present;/{on=1} on{print} /^static void status_poll\(/{p=1} p&&/^}/{exit}' \
 *       src/android_auto/nbt_native_service.c > <tmp>/block.inc
 *   gcc -std=gnu99 -Wall -Wextra -DBLOCK_FILE='"<tmp>/block.inc"' -I src/android_auto src/android_auto/test_native_status.c \
 *       -o <tmp>/t -lpthread && <tmp>/t
 * Against a revision without status_poll(): the same with the block of that revision (git show <rev>:src/android_auto/
 * nbt_native_service.c), cut up to the end of keep_reported() instead, and -DOLD_SERVICE (stand-ins for what that revision
 * does not have). The tests of the new behaviour fail there.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define HMI_STATE_FILE "hmi-state"   /* relative to the temporary working folder */

#include "native_status.h"

static char g_stage_path[300], g_presented_path[300];
#undef CP_STAGE_FILE
#define CP_STAGE_FILE g_stage_path
#undef DEC_PRESENTED_FILE
#define DEC_PRESENTED_FILE g_presented_path

static long long g_now;
static long long ms(void) { return g_now; }

#ifdef OLD_SERVICE
/* the block of a revision before native_status.h: it has no g_ns and no status_poll(); these stand in so that the tests run
 * and fail by what the file says, not by the build */
static struct ns_session g_ns;
#define status_poll(session) keep_reported(session)
#endif
#include BLOCK_FILE

static int g_checks, g_failed;
#define CHECK(c)                                                                            \
    do {                                                                                    \
        ++g_checks;                                                                         \
        if (!(c)) {                                                                         \
            ++g_failed;                                                                     \
            printf("  FAILED: %s (line %d)\n", #c, __LINE__);                               \
        }                                                                                   \
    } while (0)

#define CARPLAY_PID 4242L
#define DECODER_PID 4343L
#define BEGAN 100000LL

static void put(const char* path, const char* text)
{
    FILE* f = fopen(path, "w");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static void stage_file(const char* name, long pid, long long ms_entered)
{
    char t[120];
    snprintf(t, sizeof(t), "stage=%s\npid=%ld\nms=%lld\n", name, pid, ms_entered);
    put(g_stage_path, t);
}

static void picture_file(long pid, long long ms_shown)
{
    char t[80];
    snprintf(t, sizeof(t), "pid=%ld\nms=%lld\n", pid, ms_shown);
    put(g_presented_path, t);
}

static void clean(void)
{
    unlink(g_stage_path);
    unlink(g_presented_path);
    unlink(HMI_STATE_FILE);
}

static const char* hmi(void)
{
    static char t[512];
    FILE* f = fopen(HMI_STATE_FILE, "r");
    size_t n = 0;
    if (f) {
        n = fread(t, 1, sizeof(t) - 1, f);
        fclose(f);
    }
    t[n] = 0;
    return t;
}

static int has(const char* line) { return strstr(hmi(), line) != 0; }

/* a CarPlay session as the service sets it up (the CarPlay branch of the control loop) */
static void begin_carplay(void)
{
    clean();
    memset(&g_ns, 0, sizeof(g_ns));
    g_ns.carplay = g_ns.decoder_mode = 1;
    g_ns.cp_pid = CARPLAY_PID;
    g_ns.dec_pid = DECODER_PID;
    g_ns.began_ms = BEGAN;
    g_ns.on = 1;
    g_phone_present = 1;
    g_phone_kind = 2;
    g_now = BEGAN + 10;
    report("running", 7);
}

static void begin_android(int decoder_mode)
{
    clean();
    memset(&g_ns, 0, sizeof(g_ns));
    g_ns.decoder_mode = decoder_mode;
    g_ns.dec_pid = decoder_mode ? DECODER_PID : 0;
    g_ns.began_ms = BEGAN;
    g_ns.on = 1;
    g_phone_present = 1;
    g_phone_kind = 1;
    g_now = BEGAN + 10;
    report("running", 8);
}

static void test_running_means_the_process_lives(void)
{
    printf("state=running is reported at once, as before; the lines only say how far it has come\n");
    begin_carplay();
    CHECK(!strncmp(hmi(), "state=running\nphone=1\nsession=7\nreboot=0\nkind=carplay\n", 54));
    CHECK(has("carplay=starting\n"));   /* no stage file yet */
    CHECK(has("picture=waiting\n"));
    CHECK(strstr(hmi(), "kind=carplay\n") - hmi() < 120);   /* an older plugin reads only the first 159 bytes */
}

static void test_stage_lines(void)
{
    int i;
    static const char* const names[] = {"attached", "iap2-authenticated", "session-requested", "airplay-connected",
                                        "pair-verify-done", "setup-done", "screen-connected", "streaming"};
    char want[64];
    printf("every stage reaches the page, with the process still running\n");
    begin_carplay();
    for (i = 0; i < 8; ++i) {
        stage_file(names[i], CARPLAY_PID, BEGAN + 100 + i);
        g_now += 200;
        status_poll(7);
        snprintf(want, sizeof(want), "carplay=%s\n", names[i]);
        CHECK(has(want));
        CHECK(has("state=running\n"));
        CHECK(!has("carplay_age="));
    }
}

static void test_status_poll_rewrites_at_once_on_a_change(void)
{
    printf("a change is written in the same pass, not up to 2 s later\n");
    begin_carplay();
    stage_file("setup-done", CARPLAY_PID, BEGAN + 50);
    g_now += 200;   /* 200 ms after the last report: keep_reported alone would not write */
    status_poll(7);
    CHECK(has("carplay=setup-done\n"));
    picture_file(DECODER_PID, g_now);
    g_now += 200;
    status_poll(7);
    CHECK(has("picture=presented\n"));
    g_now += 200;
    unlink(g_presented_path);
    status_poll(7);
    CHECK(has("picture=waiting\n"));
}

static void test_closed_session_with_a_living_process(void)
{
    printf("the AirPlay session ended while nbt_carplay lives: closed, with its age; never streaming\n");
    begin_carplay();
    stage_file("streaming", CARPLAY_PID, BEGAN + 1000);
    picture_file(DECODER_PID, BEGAN + 1200);
    g_now = BEGAN + 2000;
    status_poll(7);
    CHECK(has("carplay=streaming\n") && has("picture=presented\n"));
    stage_file("closed", CARPLAY_PID, BEGAN + 5000);
    g_now = BEGAN + 5300;
    status_poll(7);
    CHECK(has("state=running\n"));   /* the process lives: the state is what it was */
    CHECK(has("carplay=closed\n") && !has("carplay=streaming"));
    CHECK(has("carplay_age=0\n"));
    g_now = BEGAN + 5000 + 64000;   /* the car log: 64 s with no AirPlay */
    status_poll(7);
    CHECK(has("carplay=closed\n") && has("carplay_age=64\n"));
}

static void test_foreign_files_say_nothing(void)
{
    printf("a stage or a picture of another process or of an earlier session is not this session's\n");
    begin_carplay();
    stage_file("streaming", CARPLAY_PID + 1, BEGAN + 100);   /* another nbt_carplay */
    picture_file(DECODER_PID + 1, BEGAN + 100);              /* another nbt_decoder */
    g_now += 500;
    status_poll(7);
    CHECK(has("carplay=starting\n") && has("picture=waiting\n"));
    stage_file("streaming", CARPLAY_PID, BEGAN - 1);   /* written before this nbt_carplay was started */
    picture_file(DECODER_PID, BEGAN - 1);              /* a picture of the session before */
    g_now += 500;
    status_poll(7);
    CHECK(has("carplay=starting\n") && has("picture=waiting\n"));
    put(g_stage_path, "stage=no-such-stage\npid=4242\nms=100500\n");
    g_now += 500;
    status_poll(7);
    CHECK(has("carplay=starting\n"));
    put(g_stage_path, "stage=streaming\n");   /* torn / incomplete */
    g_now += 500;
    status_poll(7);
    CHECK(has("carplay=starting\n"));
}

static void test_only_while_running(void)
{
    printf("no lines in the other states\n");
    begin_carplay();
    stage_file("streaming", CARPLAY_PID, BEGAN + 100);
    picture_file(DECODER_PID, BEGAN + 150);
    g_now += 500;
    report("draining", 7);
    CHECK(has("state=draining\n") && !has("carplay=") && !has("picture="));
    report("connecting", 7);
    CHECK(has("state=connecting\n") && !has("carplay=") && !has("picture="));
    g_ns.on = 0;
    report("running", 7);
    CHECK(has("state=running\n") && !has("carplay=") && !has("picture="));
}

static void test_android_auto(void)
{
    printf("Android Auto: the process lives = state=running as before; the picture line says whether it was shown\n");
    begin_android(1);
    CHECK(has("state=running\n") && has("kind=android\n") && has("picture=waiting\n") && !has("carplay="));
    picture_file(DECODER_PID, BEGAN + 3000);
    g_now += 3000;
    status_poll(8);
    CHECK(has("picture=presented\n") && has("state=running\n"));
    begin_android(0);   /* the old modes: no evidence, no line, the page behaves as before */
    CHECK(has("state=running\n") && !has("picture=") && !has("carplay="));
}

static void test_keep_reported_still_every_two_seconds(void)
{
    long long first;
    struct stat st;
    printf("the 2 s rewrite is unchanged (a stale file still means the service is down)\n");
    begin_carplay();
    stage_file("setup-done", CARPLAY_PID, BEGAN + 50);
    g_now += 100;
    status_poll(7);
    first = g_last_report;
    g_now += 1500;
    status_poll(7);
    CHECK(g_last_report == first);
    g_now += 600;
    status_poll(7);
    CHECK(g_last_report == g_now);
    CHECK(stat(HMI_STATE_FILE, &st) == 0 && (st.st_mode & 0777) == 0644);
}

int main(void)
{
    char dir[] = "/tmp/native-status-XXXXXX";
    if (!mkdtemp(dir) || chdir(dir)) {
        perror("mkdtemp / chdir");
        return 2;
    }
    snprintf(g_stage_path, sizeof(g_stage_path), "%s/carplay.stage", dir);
    snprintf(g_presented_path, sizeof(g_presented_path), "%s/presented", dir);
    test_running_means_the_process_lives();
    test_stage_lines();
    test_status_poll_rewrites_at_once_on_a_change();
    test_closed_session_with_a_living_process();
    test_foreign_files_say_nothing();
    test_only_while_running();
    test_android_auto();
    test_keep_reported_still_every_two_seconds();
    clean();
    unlink("status.txt");
    unlink("status.tmp");
    chdir("/");
    rmdir(dir);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * Host test for nbt_decoder_presented.h: the file nbt_decoder writes when the car took its first picture of a stream
 * session, and the reader native_service uses. No car, no window server: the test calls what nbt_decoder calls after a
 * successful VideoRenderFrame (dec_presented_note) and at the session's ends (dec_presented_reset), in a temporary folder.
 * Whether a real car takes the pictures is not tested here.
 *
 * Build and run:
 *   gcc -std=gnu99 -Wall -Wextra -I src/android_auto/decoder src/android_auto/decoder/test_decoder_presented.c -o t -lpthread
 *   (also with -fsanitize=address,undefined and with -fsanitize=thread)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nbt_decoder_presented.h"

static int g_checks, g_failed;
#define CHECK(c)                                                                            \
    do {                                                                                    \
        ++g_checks;                                                                         \
        if (!(c)) {                                                                         \
            ++g_failed;                                                                     \
            printf("  FAILED: %s (line %d)\n", #c, __LINE__);                               \
        }                                                                                   \
    } while (0)

static char g_path[300];

static int exists(const char* p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

static void put(const char* path, const char* text)
{
    FILE* f = fopen(path, "w");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static void test_format_and_parse(void)
{
    char t[96];
    long pid = 0;
    long long ms = 0;
    printf("format / parse\n");
    CHECK(dec_presented_format(t, sizeof(t), 123, 4567) > 0);
    CHECK(!strcmp(t, "pid=123\nms=4567\n"));
    CHECK(dec_presented_format(t, 8, 123, 4567) == 0);   /* too small: nothing half-written is reported as good */
    CHECK(dec_presented_parse("pid=123\nms=4567\n", &pid, &ms) == 0 && pid == 123 && ms == 4567);
    CHECK(dec_presented_parse("ms=9\npid=5\n", &pid, &ms) == 0 && pid == 5 && ms == 9);   /* any order */
    CHECK(dec_presented_parse("pid=123\n", &pid, &ms) == -1);
    CHECK(dec_presented_parse("ms=1\n", &pid, &ms) == -1);
    CHECK(dec_presented_parse("", &pid, &ms) == -1);
    CHECK(dec_presented_parse("garbage", &pid, &ms) == -1);
}

static void test_read_rules(void)
{
    long long ms = 0;
    printf("the reader takes only this decoder's file, from this session\n");
    CHECK(dec_presented_read("/nonexistent/presented", 10, 0, &ms) == -1);
    put(g_path, "pid=10\nms=5000\n");
    CHECK(dec_presented_read(g_path, 10, 4000, &ms) == 0 && ms == 5000);
    CHECK(dec_presented_read(g_path, 10, 5000, &ms) == 0);   /* at the start of the session is still it */
    CHECK(dec_presented_read(g_path, 10, 5001, &ms) == -1);  /* a picture from before the session was started */
    CHECK(dec_presented_read(g_path, 11, 0, &ms) == -1);     /* another (or an earlier) decoder */
    put(g_path, "pid=10\n");
    CHECK(dec_presented_read(g_path, 10, 0, &ms) == -1);     /* incomplete */
    put(g_path, "");
    CHECK(dec_presented_read(g_path, 10, 0, &ms) == -1);
    unlink(g_path);
}

static void test_note_once_per_session(void)
{
    struct dec_presented d = DEC_PRESENTED_INIT;
    long long ms = 0;
    printf("written once per session, removed at its ends\n");
    unlink(g_path);
    CHECK(!exists(g_path));
    CHECK(dec_presented_note(&d, g_path, 77, 1000) == 1);
    CHECK(exists(g_path));
    CHECK(dec_presented_read(g_path, 77, 0, &ms) == 0 && ms == 1000);
    CHECK(dec_presented_note(&d, g_path, 77, 2000) == 0);   /* later pictures of the session do not touch it */
    CHECK(dec_presented_read(g_path, 77, 0, &ms) == 0 && ms == 1000);
    dec_presented_reset(&d, g_path);
    CHECK(!exists(g_path));
    CHECK(dec_presented_read(g_path, 77, 0, &ms) == -1);
    CHECK(dec_presented_note(&d, g_path, 77, 3000) == 1);   /* the next session marks again */
    CHECK(dec_presented_read(g_path, 77, 0, &ms) == 0 && ms == 3000);
    dec_presented_reset(&d, g_path);
    CHECK(!exists(g_path));
    dec_presented_reset(&d, g_path);   /* resetting with no file is harmless */
}

static void test_unwritable_is_retried_not_marked(void)
{
    struct dec_presented d = DEC_PRESENTED_INIT;
    char bad[320];
    printf("a file that cannot be written is not remembered as written\n");
    snprintf(bad, sizeof(bad), "%s-nodir/presented", g_path);
    CHECK(dec_presented_note(&d, bad, 1, 1) == 0);
    CHECK(d.marked == 0);
    CHECK(dec_presented_note(&d, g_path, 1, 2) == 1);   /* once it can be written, the next picture does it */
    dec_presented_reset(&d, g_path);
}

/* the display thread notes pictures while the main thread ends and starts sessions: the file is whole or not there at
 * all, and after the last reset with no picture after it there is none */
static struct dec_presented g_race = DEC_PRESENTED_INIT;
static pthread_mutex_t g_stop_m = PTHREAD_MUTEX_INITIALIZER;
static int g_stop;

static int stopped(void)
{
    int v;
    pthread_mutex_lock(&g_stop_m);
    v = g_stop;
    pthread_mutex_unlock(&g_stop_m);
    return v;
}

static void* noter(void* arg)
{
    long long t = 0;
    (void)arg;
    while (!stopped())
        dec_presented_note(&g_race, g_path, 99, ++t);
    return 0;
}

static void test_threads(void)
{
    pthread_t t;
    int i, torn = 0;
    long long ms;
    printf("note against reset from two threads\n");
    pthread_mutex_lock(&g_stop_m);
    g_stop = 0;
    pthread_mutex_unlock(&g_stop_m);
    pthread_create(&t, 0, noter, 0);
    for (i = 0; i < 400; ++i) {
        char text[96];
        FILE* f;
        size_t n = 0;
        long pid;
        long long m;
        dec_presented_reset(&g_race, g_path);
        usleep(200);
        f = fopen(g_path, "r");   /* either there whole or not there: never half a file */
        if (f) {
            n = fread(text, 1, sizeof(text) - 1, f);
            fclose(f);
            text[n] = 0;
            if (dec_presented_parse(text, &pid, &m) || pid != 99)
                ++torn;
        }
    }
    pthread_mutex_lock(&g_stop_m);
    g_stop = 1;
    pthread_mutex_unlock(&g_stop_m);
    pthread_join(t, 0);
    CHECK(torn == 0);
    dec_presented_reset(&g_race, g_path);
    CHECK(!exists(g_path));
    CHECK(dec_presented_read(g_path, 99, 0, &ms) == -1);
}

int main(void)
{
    char dir[] = "/tmp/dec-presented-XXXXXX";
    char tmp[320];
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        return 2;
    }
    snprintf(g_path, sizeof(g_path), "%s/presented", dir);
    test_format_and_parse();
    test_read_rules();
    test_note_once_per_session();
    test_unwritable_is_retried_not_marked();
    test_threads();
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_path);
    unlink(tmp);
    rmdir(dir);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

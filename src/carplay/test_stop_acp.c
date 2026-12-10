/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors */
/* Host test: acp_sign (cp_acp.c, compiled in here with a stand-in for the chip's I2C node) gives up when the program is
 * asked to end, instead of polling the chip for up to 5 s (the program has up to 5 s in total).
 *
 * Build (WSL, repository root):
 *   gcc -std=gnu99 -Wall -Wextra -I src/carplay src/carplay/test_stop_acp.c -o <tmp>/t -lpthread && <tmp>/t
 * The same file builds against the unmodified upstream cp_acp.c / cp.h (the stub below supplies the stop functions).
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* the chip: an in-memory register file behind open / read / write / close */
static unsigned char g_reg;                 /* register selected by the last write */
static long long g_started;                 /* when "start" was written (ms), 0: not started */
static long long g_ready_after = -1;        /* ms after the start the signature is ready (-1: never) */

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int fake_open(const char* path, int flags)
{
    (void)path;
    (void)flags;
    return 5;
}

static int fake_close(int fd)
{
    (void)fd;
    return 0;
}

static ssize_t fake_write(int fd, const void* data, size_t n)
{
    const unsigned char* b = (const unsigned char*)data;
    (void)fd;
    g_reg = b[0];
    if (g_reg == 0x10 && n > 1 && b[1] == 1)
        g_started = now_ms();
    return (ssize_t)n;
}

static ssize_t fake_read(int fd, void* out, size_t n)
{
    unsigned char* o = (unsigned char*)out;
    (void)fd;
    memset(o, 0, n);
    switch (g_reg) {
    case 0x00:
        o[0] = 0x03;
        o[2] = 2;
        break;
    case 0x30:
        o[1] = 4;   /* certificate: 4 bytes */
        break;
    case 0x10:
        o[0] = g_started && g_ready_after >= 0 && now_ms() - g_started >= g_ready_after ? 0x10 : 0x01;
        break;
    case 0x11:
        o[1] = 8;   /* signature: 8 bytes */
        break;
    default:
        break;
    }
    return (ssize_t)n;
}

#define open fake_open
#define close fake_close
#define read fake_read
#define write fake_write
#include "cp.h"
#include "cp_acp.c"   /* the unit under test */
#undef open
#undef close
#undef read
#undef write

volatile int g_stop;
struct cp_options g_opt;

/* the stop primitive as nbt_carplay.c has it (a mutex around the word); the handler side is tested in test_usb_lifecycle.c */
static pthread_mutex_t g_stop_m = PTHREAD_MUTEX_INITIALIZER;

int cp_stopping(void)
{
    int v;
    pthread_mutex_lock(&g_stop_m);
    v = g_stop;
    pthread_mutex_unlock(&g_stop_m);
    return v;
}

void cp_stop_request(void)
{
    pthread_mutex_lock(&g_stop_m);
    g_stop = 1;
    pthread_mutex_unlock(&g_stop_m);
}

void say(const char* fmt, ...)
{
    (void)fmt;
}

long long ms_now(void)
{
    return now_ms();
}

void put16(unsigned char* p, unsigned v)
{
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

unsigned get16(const unsigned char* p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

static int g_pass, g_fail;

#define CHECK(c)                                                              \
    do {                                                                      \
        if (c)                                                                \
            ++g_pass;                                                         \
        else {                                                                \
            ++g_fail;                                                         \
            fprintf(stderr, "  FAIL line %d: %s\n", __LINE__, #c);            \
        }                                                                     \
    } while (0)

static void* stopper(void* a)
{
    usleep((unsigned)(long)a * 1000);
    cp_stop_request();
    return 0;
}

static long long sign_once(int* rc)
{
    static const unsigned char challenge[20] = {1, 2, 3};
    unsigned char sig[128];
    unsigned slen = 0;
    const long long t = now_ms();
    *rc = acp_sign(challenge, sizeof(challenge), sig, &slen);
    return now_ms() - t;
}

int main(void)
{
    int rc;
    long long t;
    pthread_t th;
    alarm(60);
    printf("  healthy chip: the signature is ready after 100 ms\n");
    g_ready_after = 100;
    t = sign_once(&rc);
    printf("    acp_sign: rc %d after %lld ms\n", rc, t);
    CHECK(rc == 0);
    CHECK(t >= 90 && t < 1000);

    printf("  the program is asked to end 150 ms into a signing the chip never finishes\n");
    g_ready_after = -1;
    g_started = 0;
    pthread_create(&th, 0, stopper, (void*)150);
    t = sign_once(&rc);
    pthread_join(th, 0);
    printf("    acp_sign: rc %d after %lld ms\n", rc, t);
    CHECK(rc != 0);
    CHECK(t < 600);   /* the unpatched polling loop runs for ~5.3 s */

    printf("  the program was asked to end before the call\n");
    g_started = 0;
    t = sign_once(&rc);
    printf("    acp_sign: rc %d after %lld ms\n", rc, t);
    CHECK(rc != 0);
    CHECK(t < 600);
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors */
/* Host test: the RSA-2048 key generation of the pairing (gen_key in cp_lockdown.c, compiled in here) is given up when the
 * program is asked to end. On the head unit it takes 6 to 56 s (cp_lockdown.c), and nothing else in the program can
 * end it. Needs Mbed TLS (headers and libraries).
 *
 * Build (WSL, repository root; M = Mbed TLS tree):
 *   gcc -std=gnu99 -Wall -Wextra -I src/carplay -I $M/include src/carplay/test_stop_keygen.c -o <tmp>/t \
 *       -L$M/library -lmbedtls -lmbedx509 -lmbedcrypto -lpthread && <tmp>/t
 * Builds against the unpatched cp_lockdown.c too: there the key is made in full (the test fails on that).
 */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "cp.h"
#include "cp_lockdown.c"   /* the unit under test */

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

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void say(const char* fmt, ...)
{
    (void)fmt;
}

long long ms_now(void)
{
    return now_ms();
}

void sleep_ms(unsigned ms)
{
    usleep(ms * 1000);
}

void put16(unsigned char* p, unsigned v)
{
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

void put32(unsigned char* p, unsigned v)
{
    put16(p, v >> 16);
    put16(p + 2, v & 0xffff);
}

unsigned get16(const unsigned char* p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

unsigned get32(const unsigned char* p)
{
    return (get16(p) << 16) | get16(p + 2);
}

void cp_random(void* out, size_t n)
{
    FILE* f = fopen("/dev/urandom", "rb");
    if (!f || fread(out, 1, n, f) != n)
        abort();
    fclose(f);
}

static unsigned g_rng_calls, g_stop_after_calls;   /* 0: never */

/* the generator of the program; the "program is asked to end" comes from inside (the Nth call): no timing involved */
int cp_rng(void* ctx, unsigned char* out, size_t n)
{
    (void)ctx;
    cp_random(out, n);
    if (g_stop_after_calls && ++g_rng_calls >= g_stop_after_calls)
        cp_stop_request();
    return 0;
}

void flag_clear(const char* path)
{
    (void)path;
}

void flag_set(const char* path, const char* text)
{
    (void)path;
    (void)text;
}

int state_read(const char* name, void* buf, unsigned size)
{
    (void)name;
    (void)buf;
    (void)size;
    return -1;
}

int state_write(const char* name, const void* data, unsigned n)
{
    (void)name;
    (void)data;
    (void)n;
    return -1;
}

int usb_gone(void)
{
    return 0;
}

int usb_xfer(struct usb_pipe* p, void* data, unsigned n, unsigned ms, unsigned* actual)
{
    (void)p;
    (void)data;
    (void)n;
    (void)ms;
    *actual = 0;
    return -1;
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

int main(void)
{
    mbedtls_pk_context k;
    static char pem[4096];
    long long t;
    int rc;
    alarm(300);
    printf("  key generation, nothing asks the program to end\n");
    mbedtls_pk_init(&k);
    t = now_ms();
    rc = gen_key(&k, pem, sizeof(pem));
    t = now_ms() - t;
    printf("    gen_key: rc %d after %lld ms\n", rc, t);
    CHECK(rc == 0);
    mbedtls_pk_free(&k);

    printf("  the program is asked to end during the key generation (at its 3rd random number request)\n");
    mbedtls_pk_init(&k);
    g_stop_after_calls = 3;
    t = now_ms();
    rc = gen_key(&k, pem, sizeof(pem));
    t = now_ms() - t;
    printf("    gen_key: rc %d after %lld ms\n", rc, t);
    CHECK(rc != 0);       /* the unpatched code makes the whole key */
    CHECK(t < 400);
    mbedtls_pk_free(&k);
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

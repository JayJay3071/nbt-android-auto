/* nbt_carplay host test: the echo gate of cp_echo.c on made-up calls (speech-like bursts, an echo of them in the
 * microphone after a known delay, the driver talking in between).
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 *   cc -O2 -Wall -Wextra -std=gnu99 test_echo_host.c -o test_echo_host && ./test_echo_host
 */
#include <stdarg.h>
#include "cp_echo.c"

struct cp_options g_opt;
static char g_file[64];
static int g_file_n = -1;
static int g_fail;

void say(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("    ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

int state_read(const char* name, void* buf, unsigned size)
{
    (void)name;
    if (g_file_n < 0 || (unsigned)g_file_n > size)
        return -1;
    memcpy(buf, g_file, (size_t)g_file_n);
    return g_file_n;
}

int state_write(const char* name, const void* data, unsigned n)
{
    (void)name;
    memcpy(g_file, data, n);
    g_file[n] = 0;
    g_file_n = (int)n;
    return 0;
}

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

#define RATE 16000
#define SECONDS 40
static short g_far[RATE * SECONDS], g_near[RATE * SECONDS];

static unsigned g_seed = 1;
static int rnd(int range)   /* -range .. range */
{
    g_seed = g_seed * 1103515245u + 12345u;
    return (int)((g_seed >> 8) % (unsigned)(2 * range + 1)) - range;
}

/* speech-like: bursts of noise of 0.3 to 0.9 s with pauses of 0.2 to 0.8 s, loudness moving inside a burst */
static void speech(short* out, int from_s, int to_s, int level, unsigned seed)
{
    int i = from_s * RATE;
    g_seed = seed;
    memset(out, 0, sizeof(g_far));
    while (i < to_s * RATE) {
        const int burst = RATE * 3 / 10 + abs(rnd(RATE * 3 / 10)) * 2, pause = RATE / 5 + abs(rnd(RATE * 3 / 10)) * 2;
        int k;
        for (k = 0; k < burst && i < to_s * RATE; ++k, ++i) {
            const int shape = 40 + ((k / 800) * 37 % 60);   /* 40 .. 100 %, a new value every 50 ms */
            out[i] = (short)(rnd(level) * shape / 100);
        }
        i += pause;
    }
}

struct result {
    double echo_in, echo_out;     /* the echo alone: before and after the gate */
    double near_in, near_out;     /* the driver alone */
};

/* one call: echo of the far side after delay_ms at `couple` percent; times in seconds */
static struct result call(int delay_ms, int couple, int seconds, int count_from_s)
{
    static short mic[320], out[2 * 960];
    struct result r = {0, 0, 0, 0};
    const int delay = delay_ms * RATE / 1000;
    static long long now = 100000;   /* the clock runs on from call to call */
    int t, i;
    echo_call(1);
    for (t = 0; t + 320 <= seconds * RATE; t += 320, now += 20) {   /* 20 ms steps */
        for (i = 0; i < 320; ++i) {
            const short f = g_far[t + i];
            out[6 * i] = out[6 * i + 1] = out[6 * i + 2] = out[6 * i + 3] = out[6 * i + 4] = out[6 * i + 5] = f;
        }
        echo_out(out, 960, now);
        for (i = 0; i < 320; ++i) {
            const int echo = t + i >= delay ? g_far[t + i - delay] * couple / 100 : 0;
            int v = echo + g_near[t + i] + rnd(20);
            mic[i] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        {
            short before[320];
            memcpy(before, mic, sizeof(mic));
            echo_mic(mic, 320, 1, RATE, now);
            if (t >= count_from_s * RATE)
                for (i = 0; i < 320; ++i) {
                    const int far_now = t + i >= delay && g_far[t + i - delay];
                    if (far_now && !g_near[t + i]) {
                        r.echo_in += (double)before[i] * before[i];
                        r.echo_out += (double)mic[i] * mic[i];
                    } else if (g_near[t + i] && !far_now) {
                        r.near_in += (double)before[i] * before[i];
                        r.near_out += (double)mic[i] * mic[i];
                    }
                }
        }
    }
    echo_call(0);
    return r;
}

int main(void)
{
    struct result r;
    g_opt.echo = 1;

    printf("1. first call ever: echo after 430 ms at 30 %%, the driver answers from second 20\n");
    speech(g_far, 0, 20, 6000, 7);
    speech(g_near, 20, 38, 5000, 99);
    g_file_n = -1;
    echo_start();
    CHECK(g_delay == -1);
    r = call(430, 30, 40, 8);
    printf("    echo left: %.1f %% of its power, driver kept: %.1f %%, stored: %s", 100 * r.echo_out / r.echo_in,
           100 * r.near_out / r.near_in, g_file_n > 0 ? g_file : "(nothing)\n");
    CHECK(abs(g_delay * SLOT_MS - 430) <= 20);
    CHECK(r.echo_out < 0.02 * r.echo_in);       /* at least 17 dB less */
    CHECK(r.near_out > 0.9 * r.near_in);        /* the driver alone is not touched */
    CHECK(g_file_n > 0 && abs(atoi(g_file) - 430) <= 20);

    printf("2. next session: the stored delay gates from the first word\n");
    echo_start();
    CHECK(abs(g_delay * SLOT_MS - 430) <= 20);
    r = call(430, 30, 40, 0);
    printf("    echo left: %.1f %%, driver kept: %.1f %%\n", 100 * r.echo_out / r.echo_in, 100 * r.near_out / r.near_in);
    CHECK(r.echo_out < 0.03 * r.echo_in);
    CHECK(r.near_out > 0.9 * r.near_in);

    printf("3. the delay changes to 700 ms (the sound path re-buffered): found again\n");
    r = call(700, 30, 40, 10);
    printf("    echo left: %.1f %%, delay now %d ms\n", 100 * r.echo_out / r.echo_in, g_delay * SLOT_MS);
    CHECK(abs(g_delay * SLOT_MS - 700) <= 20);
    CHECK(r.echo_out < 0.03 * r.echo_in);

    printf("4. both talk at once, the driver much louder than the echo: the driver gets through\n");
    echo_start();
    speech(g_near, 10, 38, 20000, 5);
    speech(g_far, 0, 38, 6000, 7);
    {
        static short mic[320], out[2 * 960], before[320];
        const int delay = 700 * RATE / 1000;
        double in = 0, kept = 0;
        long long now = 5000000;
        int t, i;
        echo_call(1);
        for (t = 0; t + 320 <= 38 * RATE; t += 320, now += 20) {
            for (i = 0; i < 960; ++i)
                out[2 * i] = out[2 * i + 1] = g_far[t + i / 3];
            echo_out(out, 960, now);
            for (i = 0; i < 320; ++i)
                mic[i] = (short)((t + i >= delay ? g_far[t + i - delay] * 30 / 100 : 0) + g_near[t + i]);
            memcpy(before, mic, sizeof(mic));
            echo_mic(mic, 320, 1, RATE, now);
            for (i = 0; i < 320 && t >= 12 * RATE; ++i)
                if (abs(g_near[t + i]) > 4000) {
                    in += (double)before[i] * before[i];
                    kept += (double)mic[i] * mic[i];
                }
        }
        echo_call(0);
        printf("    driver kept while both talk: %.1f %%\n", 100 * kept / in);
        CHECK(kept > 0.7 * in);
    }

    printf("5. the call's sound is not heard in the car (another source plays): the gate opens\n");
    echo_start();
    speech(g_far, 0, 38, 6000, 7);
    speech(g_near, 0, 38, 5000, 99);
    r = call(700, 0, 38, 14);
    printf("    driver kept: %.1f %% (alone), misses %d\n", 100 * r.near_out / r.near_in, g_misses);
    CHECK(g_misses >= 5);
    {   /* the driver while the far side talks, after the gate opened: measure again over everything */
        static short mic[320], out[2 * 960], before[320];
        double in = 0, kept = 0;
        long long now = 9000000;
        int t, i;
        echo_call(1);
        g_misses = 5;   /* as at the end of the call above */
        for (t = 0; t + 320 <= 10 * RATE; t += 320, now += 20) {
            for (i = 0; i < 960; ++i)
                out[2 * i] = out[2 * i + 1] = g_far[t + i / 3];
            echo_out(out, 960, now);
            for (i = 0; i < 320; ++i)
                before[i] = mic[i] = g_near[t + i];
            echo_mic(mic, 320, 1, RATE, now);
            for (i = 0; i < 320; ++i) {
                in += (double)before[i] * before[i];
                kept += (double)mic[i] * mic[i];
            }
            if (g_misses < 5)
                break;
        }
        printf("    driver kept with the gate open: %.1f %%\n", in > 0 ? 100 * kept / in : 0);
        CHECK(in > 0 && kept > 0.99 * in);
    }

    printf("6. --echo off: nothing is touched\n");
    g_opt.echo = 0;
    echo_start();
    speech(g_far, 0, 20, 6000, 7);
    memset(g_near, 0, sizeof(g_near));
    r = call(430, 30, 20, 0);
    CHECK(r.echo_out == r.echo_in);

    printf("7. --echo measure: the delay is measured and stored, the microphone is left alone\n");
    g_opt.echo = 2;
    g_file_n = -1;
    echo_start();
    r = call(520, 30, 20, 0);
    printf("    stored: %s", g_file_n > 0 ? g_file : "(nothing)\n");
    CHECK(r.echo_out == r.echo_in);
    CHECK(g_file_n > 0 && abs(atoi(g_file) - 520) <= 20);
    CHECK(abs(echo_delay_ms() - 520) <= 20);

    printf("8. a loud car: the echo is only part of what the microphone hears (weak match), found by repetition\n");
    g_opt.echo = 1;
    g_file_n = -1;
    echo_start();
    speech(g_far, 0, 38, 6000, 7);
    speech(g_near, 0, 38, 1100, 4242);     /* other sound in the car all the time, as loud as the echo */
    r = call(640, 20, 38, 30);
    printf("    delay %d ms, last match %d %%, echo left %.1f %%\n", g_delay * SLOT_MS, g_last_match,
           r.echo_in > 0 ? 100 * r.echo_out / r.echo_in : 0);
    CHECK(abs(g_delay * SLOT_MS - 640) <= 30);

    printf(g_fail ? "%d FAILED\n" : "ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}

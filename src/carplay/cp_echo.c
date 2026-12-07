/* nbt_carplay: echo gate for calls (the other side heard itself back).
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * In a call the car's speakers play the other side, the car's microphone picks that up and the iPhone sends it back:
 * the other side hears itself, late. In this project the sound takes a long way to the speakers (the FIFO, the sound
 * program's jitter buffer, the head unit's Bluetooth player), a few hundred milliseconds, and the iPhone is told
 * nothing about it (/info: audioLatencies 0).
 *
 * What this does, only while the main stream is a call (audioType telephony):
 * 1. Measure. Both ends are seen here: what goes to the speakers (echo_out, from cp_audio.c) and what the microphone
 *    delivers (echo_mic, from cp_mic.c). Of both the loudness per 10 ms is kept for about 10 s. Once a second the
 *    last 6 s of the microphone are compared with the speaker side shifted by 0 to 2 s; the shift where the two
 *    loudness curves match best is the delay of the echo, their ratio its strength. A match below 0.7 does not
 *    count: two people talking match by chance up to about 0.6 at some shift (test_echo_host.c).
 * 2. Gate. While the speaker side, shifted by that delay, is talking, the microphone is turned down to 1/20; it
 *    stays open when it is clearly louder than the echo can be (the driver talks at the same time).
 * The delay is kept in the state directory (echo-delay), so the next call is gated from its first word. Without a
 * known delay, or when several measurements in a row find no echo (another source plays in the car, the call's sound
 * is not heard at all), the microphone stays open.
 * --echo off (carplay.args): nothing of this. --echo measure: measure, log and store, but leave the microphone alone
 * (for --call-latency-ms auto, which tells the iPhone the stored delay instead).
 * Car 2026-12-06: the other side still heard itself, and the log of that call was not read. So every 5 s of a call
 * one line says what was seen (how much the other side talked, the best match and its delay, how long the gate was
 * closed, both levels), and a match of 0.45 to 0.7 now counts when three windows that share no sound agree on the
 * delay (driving noise lowers the match; chance does not repeat a delay).
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cp.h"

#define SLOT_MS 10
#define SLOTS 1024       /* kept: about 10 s */
#define WINDOW 600       /* compared: the last 6 s of the microphone */
#define MAX_LAG 300      /* delays looked for: 0 to 3 s */
#define EVERY 100        /* a measurement every second */
#define REF_ON 150       /* mean level (of 32767) from which the speaker side counts as talking */
#define EARLY 10         /* the gate closes 100 ms before the echo is due ... */
#define LATE 25          /* ... and stays closed 250 ms after it (the cabin, changes of the delay) */
#define CLOSED 655       /* 1/50 in Q15 */

struct track {
    unsigned short level[SLOTS];
    long long slot[SLOTS];   /* which 10 ms each entry belongs to; anything else counts as silence */
    long long last;
    unsigned long long sum;
    unsigned n;
};

static pthread_mutex_t g_em = PTHREAD_MUTEX_INITIALIZER;
static struct track g_ref, g_mic;
static int g_call;
static int g_delay = -1;      /* slots; -1: not known */
static int g_stored = -1;     /* what echo-delay holds */
static int g_couple;          /* microphone level per speaker level, in 1/1024 */
static int g_candidate = -1;  /* a clearly different delay, waiting to be seen a second time */
static int g_misses;          /* measurements in a row with the other side talking and no echo found */
static int g_gain = 32768;    /* Q15, moves towards the target sample by sample */
static int g_target = 32768;
static long long g_measured_at;
static unsigned long long g_closed_slots, g_call_slots;
static int g_weak_lag = -1, g_weak_count;   /* a weak match's delay and how many separate windows agreed on it */
static long long g_weak_at;
static int g_last_match, g_last_lag;        /* the last measurement, for the log */
static struct {                             /* since the last log line */
    unsigned slots, far, closed;
    unsigned long long mic, ref;
} g_p;

static void put(struct track* t, unsigned level, long long now)
{
    long long slot = now / SLOT_MS;
    if (slot <= t->last)
        slot = t->last + 1;                 /* a burst: its blocks follow each other */
    if (slot > now / SLOT_MS + 50)
        slot = now / SLOT_MS;               /* too far ahead of the clock: start again from it */
    t->level[slot % SLOTS] = (unsigned short)(level > 65535 ? 65535 : level);
    t->slot[slot % SLOTS] = slot;
    t->last = slot;
}

static unsigned get(const struct track* t, long long slot)
{
    return slot >= 0 && t->slot[slot % SLOTS] == slot ? t->level[slot % SLOTS] : 0;
}

static void measure(long long end)   /* end: the microphone's newest slot */
{
    static int m[WINDOW];
    const long long first = end - WINDOW + 1;
    double mean_m = 0, var_m = 0, best = 0, best_cov = 0, best_var = 0;
    int i, lag, best_lag = -1, active = 0;
    if (first < 0 || g_mic.slot[first % SLOTS] != first)
        return;                              /* not 6 s of microphone yet */
    for (i = 0; i < WINDOW + MAX_LAG; ++i)
        active += get(&g_ref, end - i) >= REF_ON;
    if (active < 60)
        return;                              /* the other side said too little to tell */
    for (i = 0; i < WINDOW; ++i) {
        m[i] = (int)get(&g_mic, first + i);
        mean_m += m[i];
    }
    mean_m /= WINDOW;
    for (i = 0; i < WINDOW; ++i)
        var_m += (m[i] - mean_m) * (m[i] - mean_m);
    for (lag = 0; lag <= MAX_LAG && var_m > 0; ++lag) {
        double mean_r = 0, var_r = 0, cov = 0;
        for (i = 0; i < WINDOW; ++i)
            mean_r += get(&g_ref, first + i - lag);
        mean_r /= WINDOW;
        for (i = 0; i < WINDOW; ++i) {
            const double r = get(&g_ref, first + i - lag) - mean_r;
            var_r += r * r;
            cov += r * (m[i] - mean_m);
        }
        if (cov > 0 && var_r > 0 && cov * cov / var_r > best) {
            best = cov * cov / var_r;
            best_cov = cov;
            best_var = var_r;
            best_lag = lag;
        }
    }
    g_last_match = var_m > 0 ? (int)(100 * best / var_m) : 0;
    g_last_lag = best_lag;
    if (best_lag >= 0 && best < 0.5 * var_m && best >= 0.2 * var_m) {   /* 0.45 to 0.7: only when it repeats */
        if (g_delay >= 0 && abs(best_lag - g_delay) <= 3) {
            g_misses = 0;                    /* the known delay again: still there */
            return;
        }
        if (abs(best_lag - g_weak_lag) > 3) {
            g_weak_lag = best_lag;
            g_weak_count = 1;
            g_weak_at = end;
        } else if (end - g_weak_at >= WINDOW) {   /* a window that shares no sound with the last counted one */
            g_weak_at = end;
            if (++g_weak_count >= 3)
                best = 0.5 * var_m;          /* taken as a match below */
        }
    }
    if (best_lag < 0 || best < 0.5 * var_m) {   /* the curves match by less than 0.7 */
        if (++g_misses == 5 && g_delay >= 0)
            say("echo: no clear echo of the other side for 5 s (best match %d %% at %d ms): the gate stays open until "
                "there is one", g_last_match, best_lag * SLOT_MS);
        return;
    }
    g_weak_lag = -1;
    g_weak_count = 0;
    g_misses = 0;
    g_couple = (int)(best_cov / best_var * 1024);
    if (g_delay >= 0 && abs(best_lag - g_delay) > 5 && abs(best_lag - g_candidate) > 3) {
        g_candidate = best_lag;              /* far from what was known: only when seen again */
        return;
    }
    g_candidate = -1;
    if (best_lag != g_delay) {
        if (g_delay < 0 || abs(best_lag - g_delay) > 2)
            say("echo: the speakers are heard by the microphone after %d ms (match %d %%, level %d %%)",
                best_lag * SLOT_MS, (int)(100 * best / var_m), g_couple * 100 / 1024);
        g_delay = best_lag;
    }
}

/* the microphone's gain for the slot after `slot`, Q15 */
static int target(long long slot, unsigned mic_level)
{
    long long s;
    unsigned loudest = 0;
    if (!g_call || g_opt.echo != 1 || g_delay < 0 || g_misses >= 5)
        return 32768;
    for (s = slot + 1 - g_delay - LATE; s <= slot + 1 - g_delay + EARLY; ++s) {
        const unsigned v = get(&g_ref, s);
        if (v > loudest)
            loudest = v;
    }
    if (loudest < REF_ON)
        return 32768;
    if (g_couple > 0 && mic_level > 4 * ((unsigned long long)loudest * (unsigned)g_couple >> 10) + 400)
        return 32768;                        /* far louder than the echo can be: the driver talks */
    return CLOSED;
}

void echo_start(void)
{
    char text[32];
    const int n = state_read("echo-delay", text, sizeof(text) - 1);
    pthread_mutex_lock(&g_em);
    memset(&g_ref, 0, sizeof(g_ref));
    memset(&g_mic, 0, sizeof(g_mic));
    g_ref.last = g_mic.last = -1;
    memset(g_ref.slot, 0xff, sizeof(g_ref.slot));
    memset(g_mic.slot, 0xff, sizeof(g_mic.slot));
    g_call = g_misses = g_couple = 0;
    g_delay = g_stored = g_candidate = g_weak_lag = -1;
    g_weak_count = g_last_match = g_last_lag = 0;
    g_gain = g_target = 32768;
    g_measured_at = 0;
    memset(&g_p, 0, sizeof(g_p));
    if (n > 0) {
        int ms = -1, couple = 0;
        text[n] = 0;
        if (sscanf(text, "%d %d", &ms, &couple) >= 1 && ms >= 0 && ms <= MAX_LAG * SLOT_MS) {
            g_delay = g_stored = ms / SLOT_MS;
            g_couple = couple > 0 && couple < 65536 ? couple : 0;
        }
    }
    pthread_mutex_unlock(&g_em);
    if (!g_opt.echo)
        say("echo: gate off (--echo off)");
    else if (g_opt.echo == 2)
        say("echo: measuring only (--echo measure), delay from the last calls %d ms (-1: none)",
            g_delay < 0 ? -1 : g_delay * SLOT_MS);
    else if (g_delay >= 0)
        say("echo: gate for calls, delay %d ms from the last calls", g_delay * SLOT_MS);
    else
        say("echo: gate for calls, delay not known yet (measured in the first call)");
}

int echo_delay_ms(void)
{
    int ms;
    pthread_mutex_lock(&g_em);
    ms = g_delay < 0 ? -1 : g_delay * SLOT_MS;
    pthread_mutex_unlock(&g_em);
    return ms;
}

void echo_call(int on)
{
    int store = -1, couple = 0;
    pthread_mutex_lock(&g_em);
    if (g_call && !on) {
        if (g_call_slots)
            say("echo: call over, microphone turned down %llu of %llu s", g_closed_slots / 100, g_call_slots / 100);
        if (g_delay >= 0 && g_delay != g_stored) {
            store = g_stored = g_delay;
            couple = g_couple;
        }
    }
    if (on && !g_call) {
        g_misses = 0;
        g_closed_slots = g_call_slots = 0;
        memset(&g_p, 0, sizeof(g_p));
        say("echo: call starts, delay %d ms (-1: not known yet), %s", g_delay < 0 ? -1 : g_delay * SLOT_MS,
            g_opt.echo == 1 ? "gate on" : g_opt.echo == 2 ? "measuring only" : "off");
    }
    g_call = on;
    pthread_mutex_unlock(&g_em);
    if (store >= 0) {
        char text[32];
        const int n = snprintf(text, sizeof(text), "%d %d\n", store * SLOT_MS, couple);
        state_write("echo-delay", text, (unsigned)n);
    }
}

void echo_out(const short* stereo, unsigned frames, long long now)
{
    unsigned i;
    if (!g_opt.echo)
        return;
    pthread_mutex_lock(&g_em);
    for (i = 0; i < frames; ++i) {
        g_ref.sum += (unsigned)(abs(stereo[2 * i]) + abs(stereo[2 * i + 1])) / 2;
        if (++g_ref.n == 480) {              /* 10 ms at 48 kHz */
            put(&g_ref, (unsigned)(g_ref.sum / 480), now);
            g_ref.sum = 0;
            g_ref.n = 0;
        }
    }
    pthread_mutex_unlock(&g_em);
}

void echo_mic(short* pcm, unsigned frames, int channels, int rate, long long now)
{
    const unsigned per_slot = (unsigned)rate / 100;
    const int down = 32768 / (rate / 200) + 1;   /* closes in 5 ms */
    const int up = 32768 / (rate / 33) + 1;      /* opens in 30 ms */
    unsigned i;
    int k;
    if (!g_opt.echo || !per_slot)
        return;
    pthread_mutex_lock(&g_em);
    for (i = 0; i < frames; ++i) {
        short* f = pcm + i * (unsigned)channels;
        g_mic.sum += (unsigned)abs(f[0]);
        if (g_gain != 32768 || g_target != 32768) {
            if (g_gain > g_target)
                g_gain = g_gain - down < g_target ? g_target : g_gain - down;
            else if (g_gain < g_target)
                g_gain = g_gain + up > g_target ? g_target : g_gain + up;
            for (k = 0; k < channels; ++k)
                f[k] = (short)((f[k] * g_gain) >> 15);
        }
        if (++g_mic.n == per_slot) {
            const unsigned level = (unsigned)(g_mic.sum / per_slot);
            put(&g_mic, level, now);
            g_mic.sum = 0;
            g_mic.n = 0;
            if (g_call && g_mic.last - g_measured_at >= EVERY) {
                g_measured_at = g_mic.last;
                measure(g_mic.last);
            }
            g_target = target(g_mic.last, level);
            if (g_call) {
                const unsigned ref = get(&g_ref, g_mic.last);
                ++g_call_slots;
                g_closed_slots += g_target != 32768;
                g_p.far += ref >= REF_ON;
                g_p.closed += g_target != 32768;
                g_p.mic += level;
                g_p.ref += ref;
                if (++g_p.slots == 500) {    /* every 5 s: what was seen */
                    say("echo: 5 s of the call: other side talking %u %%, best match %d %% at %d ms, delay used %d ms, "
                        "gate closed %u %%, levels speaker %llu microphone %llu", g_p.far / 5, g_last_match,
                        g_last_lag * SLOT_MS, g_delay < 0 ? -1 : g_delay * SLOT_MS, g_p.closed / 5, g_p.ref / 500,
                        g_p.mic / 500);
                    memset(&g_p, 0, sizeof(g_p));
                }
            }
        }
    }
    pthread_mutex_unlock(&g_em);
}

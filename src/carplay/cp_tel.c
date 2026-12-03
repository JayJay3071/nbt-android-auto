/* nbt_carplay: the CarPlay-only call mode ("Maintain Bluetooth" unticked in iDrive's Advanced settings).
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * boot.sh decides the mode once per boot (/fs/ram3/nbt-cp-bt-mode "on" / "off", from maintain-bt-off in the package).
 * "on": everything as before. "off": the iPhone is not the car's Bluetooth telephone during CarPlay (nbt_knob,
 * selection 00), and its calls are played the car's own way (the knowledge base shared with us, car-proven there, not
 * here): the ring through the ring connection 093, the call through natp's NAD links and the call connection 090.
 *
 * Telephony rate: the car's NAD links run at 8000 Hz mono, 16 bit; in the "off" mode the iPhone is offered telephony
 * (and its microphone) at that rate only, so the voice needs no resampling. CAR-INPUT(nad-16k): whether the NAD links
 * also take 16000 Hz is not known (NOT PROVEN in the knowledge base); NBT_NAD_16K=1 or the package file nad-16k runs
 * them at 16000 and offers 16 kHz instead, to try it.
 *
 * The runtime: the call plan (cp_callplan.c) gets the iPhone's call state (cp_iap2.c) and its telephony stream's
 * opening and end (cp_audio.c), and says where the ringtone ("alert") and the voice ("telephony") go: the ring / call
 * path, nowhere while a path comes up, or the media mix as before this mode. One worker thread carries out what the
 * plan returns, downs before ups, and is the only one that waits (on nbt_knob, on the audio manager).
 * With nbt_knob (it holds the audio manager's DSI client): TEL_WANT "<ring | scenario | call> <counter>" (rewritten
 * every second while wanted: nbt_knob drops it when the counter stops), TEL_HAVE "<what> <waiting | ok | failed>" or
 * "none" back.
 *
 * Ring path (connection 093; the knowledge base's section 3): /input_stereo_4 (44100 Hz, 2 channels) opened FIRST (the
 * focus wakes the car's ring player, which opens the same input, and the router serves its first writer only), then
 * nbt_knob takes the focus (0x80, 0x01). The ringtone (the "alert" stream) resampled to 44100 goes into channel 2;
 * channel 1 is the Bluetooth chip's uplink and stays silent. Down: the stream closed, then the focus released.
 * Not car-tested.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cp.h"
#include "cp_a2i.h"
#include "cp_callplan.h"
#include "cp_tel.h"

#define MODE_FILE "/fs/ram3/nbt-cp-bt-mode"
#define NAD16_FILE "/var/opt/hmi/data/rw/NbtAndroidAutoRT/nad-16k"
#define TEL_WANT "/fs/ram3/nbt-cp-tel-want"
#define TEL_HAVE "/fs/ram3/nbt-cp-tel-have"

static int g_mode;
static unsigned g_nad_rate = 8000;

void tel_init(void)
{
    char b[8];
    const int n = file_read(MODE_FILE, b, sizeof(b) - 1);
    const char* e = getenv("NBT_NAD_16K");
    if (n > 0) {
        b[n] = 0;
        g_mode = !strncmp(b, "off", 3);
    }
    if ((e && !strcmp(e, "1")) || access(NAD16_FILE, F_OK) == 0)
        g_nad_rate = 16000;
    if (g_mode)
        say("tel: Maintain Bluetooth off: CarPlay-only calls, telephony at %u Hz (NAD links)", g_nad_rate);
}

int tel_mode(void)
{
    return g_mode;
}

unsigned tel_nad_rate(void)
{
    return g_nad_rate;
}

/* ---- the plan and the worker ---- */

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;   /* g_plan, g_pending */
static struct callplan g_plan;
static int g_pending;            /* actions not carried out yet */
static int g_on;                 /* the runtime runs (the mode, wired) */
static volatile int g_quit;
static pthread_t g_worker;
static struct a2i g_a2i;

static uint32_t now32(void)
{
    return (uint32_t)ms_now();
}

static void add(int actions, const char* why)
{
    if (actions)
        say("tel: %s -> actions 0x%02x (%s)", why, actions, callplan_phase_name(g_plan.phase));
    g_pending |= actions;
}

void tel_call_state(int status, int direction, const unsigned char* uuid, unsigned uuid_n)
{
    uint32_t h = 0;
    unsigned i;
    if (!g_on)
        return;
    if (uuid && uuid_n) {   /* FNV-1a of the CallUUID: tells a second call from the first */
        h = 2166136261u;
        for (i = 0; i < uuid_n; ++i)
            h = (h ^ uuid[i]) * 16777619u;
        if (!h)
            h = 1;
    }
    pthread_mutex_lock(&g_m);
    add(callplan_state(&g_plan, status, direction, h, now32()), "call state");
    pthread_mutex_unlock(&g_m);
}

void tel_stream(const char* audio_type, int open)
{
    if (!g_on || !audio_type || strcmp(audio_type, "telephony"))
        return;
    pthread_mutex_lock(&g_m);
    add(callplan_telephony(&g_plan, open, now32()), open ? "telephony stream open" : "telephony stream closed");
    pthread_mutex_unlock(&g_m);
}

int tel_route(const char* audio_type)
{
    int r = CP_ROUTE_MIX;
    if (!g_on || !audio_type)
        return r;
    pthread_mutex_lock(&g_m);
    if (!strcmp(audio_type, "alert"))
        r = callplan_alert_route(&g_plan);
    else if (!strcmp(audio_type, "telephony"))
        r = callplan_telephony_route(&g_plan);
    pthread_mutex_unlock(&g_m);
    return r;
}

/* ---- nbt_knob: what we want, what it has ---- */

static char g_want[16];
static unsigned long g_want_n;
static long long g_want_at;

static void want(const char* what)   /* worker thread; "" = nothing */
{
    char b[48];
    if (!strcmp(what, g_want) && ms_now() - g_want_at < 1000)
        return;
    snprintf(g_want, sizeof(g_want), "%s", what);
    g_want_at = ms_now();
    if (!what[0]) {
        flag_clear(TEL_WANT);
        return;
    }
    snprintf(b, sizeof(b), "%s %lu\n", what, ++g_want_n);
    flag_set(TEL_WANT, b);
}

/* nbt_knob's answer for `what`: 1 ok, -1 failed (or blocked), 0 not yet */
static int have(const char* what)
{
    char b[48], w[16] = "", st[16] = "";
    const int n = file_read(TEL_HAVE, b, sizeof(b) - 1);
    if (n <= 0)
        return 0;
    b[n] = 0;
    if (sscanf(b, "%15s %15s", w, st) < 1)
        return 0;
    if (!strcmp(w, "blocked"))
        return -1;
    if (strcmp(w, what))
        return 0;
    return !strcmp(st, "ok") ? 1 : !strcmp(st, "failed") ? -1 : 0;
}

/* worker thread: waits up to ms for nbt_knob's answer, refreshing the want; 1 ok, -1 failed / timed out, 0 aborted
 * (a DOWN for this path came meanwhile: carried out by the worker next) */
static int wait_have(const char* what, unsigned ms, int abort_on)
{
    const long long t0 = ms_now();
    while (!g_quit) {
        int r, ab;
        want(what);
        r = have(what);
        if (r)
            return r;
        pthread_mutex_lock(&g_m);
        ab = g_pending & abort_on;
        pthread_mutex_unlock(&g_m);
        if (ab)
            return 0;
        if (ms_now() - t0 >= ms) {
            say("tel: %s: no answer from nbt_knob in %u ms", what, ms);
            return -1;
        }
        sleep_ms(20);
    }
    return 0;
}

/* ---- ring path ---- */

#define RING_RATE 44100u
#define RING_Q (RING_RATE * 2u)   /* 2 s of the ringtone, mono */

static struct {
    pthread_mutex_t m;
    short* q;
    unsigned rd, n;
    int prev;
    unsigned pos;                /* resampling: the position between prev and the next input sample */
    void* h;
    pthread_t t;
    int t_on;
    volatile int stop, dead;
    unsigned long long frames, dry, fails;
} g_ring = {PTHREAD_MUTEX_INITIALIZER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

/* the ringtone (S16 interleaved, `channels`, `rate`) into the ring queue at 44100 mono */
void tel_ring_pcm(const short* pcm, unsigned frames, unsigned channels, unsigned rate)
{
    unsigned f;
    if (!g_on || !channels || rate < 8000 || !g_ring.q)
        return;
    pthread_mutex_lock(&g_ring.m);
    for (f = 0; f < frames; ++f) {
        const short* s = pcm + f * channels;
        const int cur = channels > 1 ? (s[0] + s[1]) / 2 : s[0];
        while (g_ring.pos < rate) {
            const int v = g_ring.prev + (int)((long long)(cur - g_ring.prev) * g_ring.pos / rate);
            if (g_ring.n == RING_Q) {   /* full: the oldest goes */
                g_ring.rd = (g_ring.rd + 1) % RING_Q;
                --g_ring.n;
            }
            g_ring.q[(g_ring.rd + g_ring.n) % RING_Q] = (short)v;
            ++g_ring.n;
            g_ring.pos += RING_RATE;
        }
        g_ring.pos -= rate;
        g_ring.prev = cur;
    }
    pthread_mutex_unlock(&g_ring.m);
}

/* the ring stream: like cp_audio.c's outputs (3 x 4096 bytes, the legacy cookie: it starts on the second write);
 * channel 1 silent, channel 2 the ringtone (silence while none is queued) */
static void* ring_thread(void* arg)
{
    const long long package_ms = 4096 / 4 * 1000 / RING_RATE;
    long long last = 0;
    unsigned primed = 0, fails = 0;
    (void)arg;
    while (!g_ring.stop) {
        void* b = 0;
        size_t size = 0;
        unsigned i, frames;
        short* o;
        int r;
        if (primed >= 2) {
            const long long due = last + package_ms - 2, now = ms_now();
            if (due - now > 1) {
                sleep_ms((unsigned)(due - now));
                continue;
            }
            if (g_a2i.notification(g_ring.h) != 0) {
                sleep_ms(1);
                continue;
            }
        }
        r = g_a2i.buffer(g_ring.h, &b, &size);
        if (r || !b || !size) {
            sleep_ms(2);
            continue;
        }
        o = (short*)b;
        frames = (unsigned)(size / 4);
        pthread_mutex_lock(&g_ring.m);
        for (i = 0; i < frames; ++i) {
            o[2 * i] = 0;
            if (g_ring.n) {
                o[2 * i + 1] = g_ring.q[g_ring.rd];
                g_ring.rd = (g_ring.rd + 1) % RING_Q;
                --g_ring.n;
            } else {
                o[2 * i + 1] = 0;
                ++g_ring.dry;
            }
        }
        g_ring.frames += frames;
        pthread_mutex_unlock(&g_ring.m);
        if (g_a2i.write(g_ring.h, b, size, 0)) {
            ++g_ring.fails;
            if (++fails >= 50) {
                say("tel: ring: 50 writes failed in a row: the ring stream is dead");
                g_ring.dead = 1;
                break;
            }
            sleep_ms(20);
            continue;
        }
        fails = 0;
        ++primed;
        last = ms_now();
    }
    return 0;
}

static void ring_close(void)
{
    if (g_ring.t_on) {
        g_ring.stop = 1;
        pthread_join(g_ring.t, 0);
        g_ring.t_on = 0;
    }
    if (g_ring.h) {
        g_a2i.close(&g_ring.h);
        g_ring.h = 0;
        say("tel: ring: /input_stereo_4 closed (%llu frames, %llu without ringtone, %llu failed writes)",
            g_ring.frames, g_ring.dry, g_ring.fails);
    }
}

/* -1 failed, 0 aborted, 1 up */
static int ring_up(void)
{
    struct a2i_config c;
    const long long t0 = ms_now();
    int r;
    memset(&c, 0, sizeof(c));
    c.magic = 0x02000000;
    c.direction = 0;
    c.one = 1;
    c.buffers = 3;
    c.buffer_bytes = 4096;
    c.channels = 2;
    c.bytes_per_sample = 2;
    c.rate = RING_RATE;
    c.endpoint = "input_stereo_4";
    c.interleaved = 1;
    c.cookie = 0x05555555;
    c.timeout_ms = 1500;
    pthread_mutex_lock(&g_ring.m);
    g_ring.rd = g_ring.n = g_ring.pos = 0;
    g_ring.prev = 0;
    g_ring.frames = g_ring.dry = g_ring.fails = 0;
    pthread_mutex_unlock(&g_ring.m);
    g_ring.h = 0;
    g_ring.stop = g_ring.dead = 0;
    r = g_a2i.open(&g_ring.h, &c);
    if (r || !g_ring.h) {
        say("tel: ring: /input_stereo_4 not opened (%d %s)", r, g_a2i.error ? g_a2i.error(r) : "");
        g_ring.h = 0;
        return -1;
    }
    g_ring.t_on = !pthread_create(&g_ring.t, 0, ring_thread, 0);
    if (!g_ring.t_on) {
        ring_close();
        return -1;
    }
    say("tel: ring: /input_stereo_4 open (first), asking nbt_knob for the focus (0x80, 0x01)");
    r = wait_have("ring", 7000, CPA_RING_DOWN);
    if (r > 0)
        say("tel: ring: up (connection 093) %lld ms after the ringing", ms_now() - t0);
    return r;
}

static void ring_down(void)
{
    ring_close();
    if (!strcmp(g_want, "ring"))
        want("");
}

/* ---- call path (the next commit; until then it fails: the voice stays in the media mix) ---- */

static int call_up(void)
{
    say("tel: call: no call path in this build: the call plays in CarPlay's sound");
    return -1;
}

static void call_down(void)
{
}

/* ---- the worker ---- */

static void* worker(void* arg)
{
    long long next_refresh = 0;
    (void)arg;
    while (!g_quit) {
        int a;
        pthread_mutex_lock(&g_m);
        add(callplan_tick(&g_plan, 1, now32()), "tick");   /* our microphone: see the microphone commit */
        a = g_pending;
        g_pending = 0;
        pthread_mutex_unlock(&g_m);
        if (g_ring.dead && g_ring.h) {   /* the ring stream died while up */
            g_ring.dead = 0;
            pthread_mutex_lock(&g_m);
            add(callplan_failed(&g_plan, CP_PATH_RING), "ring stream dead");
            a |= g_pending;
            g_pending = 0;
            pthread_mutex_unlock(&g_m);
        }
        if (a & CPA_RING_DOWN)
            ring_down();
        if (a & CPA_CALL_DOWN)
            call_down();
        if (a & CPA_RING_UP) {
            const int r = ring_up();
            if (r < 0) {
                ring_down();
                pthread_mutex_lock(&g_m);
                add(callplan_failed(&g_plan, CP_PATH_RING), "ring path failed");
                pthread_mutex_unlock(&g_m);
            }
        }
        if (a & CPA_CALL_UP) {
            const int r = call_up();
            if (r < 0) {
                call_down();
                pthread_mutex_lock(&g_m);
                add(callplan_failed(&g_plan, CP_PATH_CALL), "call path failed");
                pthread_mutex_unlock(&g_m);
            }
        }
        if (g_want[0] && ms_now() >= next_refresh) {   /* the want stays fresh for nbt_knob */
            char w[sizeof(g_want)];
            memcpy(w, g_want, sizeof(w));
            next_refresh = ms_now() + 1000;
            g_want_at = 0;
            want(w);
        }
        sleep_ms(20);
    }
    return 0;
}

void tel_start(void)
{
    if (!g_mode || g_opt.wireless || g_on)
        return;
    if (a2i_load(&g_a2i)) {
        say("tel: no liba2i_client.so: the calls play in CarPlay's sound");
        return;
    }
    g_ring.q = (short*)calloc(RING_Q, sizeof(short));
    if (!g_ring.q)
        return;
    callplan_init(&g_plan);
    flag_clear(TEL_WANT);
    g_quit = 0;
    g_on = !pthread_create(&g_worker, 0, worker, 0);
    say("tel: the call runtime %s", g_on ? "runs" : "did NOT start");
}

void tel_stop(void)
{
    if (!g_on)
        return;
    pthread_mutex_lock(&g_m);
    add(callplan_reset(&g_plan), "CarPlay over");
    pthread_mutex_unlock(&g_m);
    sleep_ms(100);   /* the worker carries the downs out */
    g_quit = 1;
    pthread_join(g_worker, 0);
    g_on = 0;
    ring_down();
    call_down();
    want("");
}

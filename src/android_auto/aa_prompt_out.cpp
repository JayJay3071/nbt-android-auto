// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Based on aa_media_out.cpp of valinet's fork (https://github.com/valinet/nbt-android-auto at f656542), Copyright (c)
// 2026 Valentin Radu, there under the PolyForm Noncommercial License 1.0.0; see NOTICE.md. Kept from it: the A2I client
// configuration, the package sizes and writer priority found on his car, and the request / ready files of the prompt
// connection. See aa_prompt_out.hpp.
#include "aa_prompt_out.hpp"

#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

namespace nbt {
namespace promptout {
namespace {

// ---- A2I client (liba2i_client.so, layout and call order as in valinet's nbt_a2i_beep, car-tested 2026-11-18) ----
#pragma pack(push, 4)
struct A2ICfg {
    uint32_t magic, direction, field_08, mode, buffer_size, channels, bytes_per_sample, sample_rate, field_20;
    const char* endpoint_name;
    uint32_t channel_type, field_2c, sample_bits, field_34, timeout_ms, reserved[4];
};
#pragma pack(pop)
typedef int (*open_t)(void**, const A2ICfg*);
typedef int (*handle_t)(void*);
typedef int (*close_t)(void**);
typedef int (*getbuf_t)(void*, void**, size_t*);
typedef int (*write_t)(void*, const void*, size_t, uint32_t);
typedef const char* (*err_t)(int);

const unsigned kRate = 48000;
const char* const kPromptReq = "/fs/ram3/nbt-aa-prompt";         // here: a prompt waits, b8 wanted
const char* const kPromptReady = "/fs/ram3/nbt-aa-prompt-ready"; // nbt_knob: b8 is built
const long long kPromptWaitMs = 2500, kPromptTailMs = 800;

void* g_lib = 0;
open_t a_open = 0;
handle_t a_notify = 0;
close_t a_close = 0;
getbuf_t a_getbuf = 0;
write_t a_write = 0;
err_t a_err = 0;

Source g_src = {0, 0, 0};
char g_endpoint[48];
void* g_h = 0;                     // the open input
unsigned g_primed = 0, g_pkgBytes = 0;
long long g_pkgMs = 0, g_lastWrite = 0;
volatile bool g_stop = false;
bool g_threadOn = false, g_ready = false;
pthread_t g_thread;

long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// 4096-byte packages (21 ms), 3 of them, the writer above the normal application priorities: valinet's car,
// 2026-11-18 (smaller packages cost a thousand wakeups a second, two packages left gaps when the CPU peaked)
bool openWith(unsigned bytes, unsigned pkgs) {
    A2ICfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = 0x02000000; cfg.direction = 0; cfg.field_08 = 1; cfg.mode = pkgs; cfg.buffer_size = bytes;
    cfg.channels = 2; cfg.bytes_per_sample = 2; cfg.sample_rate = kRate; cfg.endpoint_name = g_endpoint;
    cfg.channel_type = 1; cfg.sample_bits = 0; cfg.field_34 = 0x05555555; cfg.timeout_ms = 2000;
    g_h = 0; g_primed = 0; g_lastWrite = 0;
    const int rc = a_open(&g_h, &cfg);
    printf("AA_PROMPT_OUT A2I_Client_Open('%s', %u bytes x%u) rc=%d %s\n", g_endpoint, bytes, pkgs, rc,
           rc && a_err ? a_err(rc) : "");
    if (rc || !g_h) { g_h = 0; return false; }
    g_pkgBytes = bytes;
    g_pkgMs = (long long)bytes / 4 * 1000 / kRate;
    return true;
}

bool openOut() { return openWith(4096, 3) || openWith(1024, 2); }

void closeOut() {
    if (g_h) { a_close(&g_h); g_h = 0; printf("AA_PROMPT_OUT closed\n"); }
}

// one buffer: wait for the input to ask, fill, hand back
void pump() {
    void* buf = 0;
    size_t size = 0;
    if (g_primed >= 2) {
        // the next package is due about one package time after the last write; sleep until 2 ms before, then poll
        const long long due = g_lastWrite + g_pkgMs - 2, now = nowMs();
        if (due - now > 1) { usleep((useconds_t)(due - now) * 1000); return; }
        if (a_notify(g_h) != 0) { usleep(1000); return; }
    }
    int rc = a_getbuf(g_h, &buf, &size);
    if (rc || !buf || !size) { usleep(2000); return; }
    g_src.fill((int16_t*)buf, size / 4, g_ready);
    rc = a_write(g_h, buf, size, 0);
    if (rc) {
        printf("AA_PROMPT_OUT Out_Write rc=%d %s\n", rc, a_err ? a_err(rc) : "");
        usleep(20000);
        return;
    }
    ++g_primed;
    g_lastWrite = nowMs();
}

void request() {   // also keeps the request fresh: nbt_knob drops b8 when it is older than 3 s (a session that died)
    if (FILE* f = fopen(kPromptReq, "w")) fclose(f);
}

void* writer(void*) {
    struct sched_param sp;
    int policy = 0;
    pthread_getschedparam(pthread_self(), &policy, &sp);
    sp.sched_priority = 21;
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
    bool requested = false;
    long long requestedAt = 0, lastPending = 0, lastTouch = 0, nextCheck = 0;
    while (!g_stop) {
        const long long now = nowMs();
        if (now >= nextCheck) {
            nextCheck = now + 50;
            const bool pending = g_src.pending();
            if (pending) lastPending = now;
            bool want = pending || (requested && now - lastPending < kPromptTailMs);
            if (want && !requested) {
                request();
                requested = true;
                requestedAt = lastTouch = now;
                printf("AA_PROMPT_OUT prompt without music: b8 requested\n");
                if (!g_h && !openOut()) {
                    printf("AA_PROMPT_OUT no input: the prompt goes into the music's path\n");
                    g_src.failed();
                    want = false;
                }
            }
            if (requested && want && now - lastTouch >= 500) {
                request();
                lastTouch = now;
            }
            if (requested && want) {
                const bool ready = access(kPromptReady, F_OK) == 0;
                if (ready && !g_ready) printf("AA_PROMPT_OUT b8 built after %lld ms: prompt plays\n", now - requestedAt);
                g_ready = ready && g_h;
                if (!ready && now - requestedAt > kPromptWaitMs) {
                    printf("AA_PROMPT_OUT b8 not built within %lld ms: the prompt goes into the music's path\n",
                           kPromptWaitMs);
                    g_src.failed();
                    want = false;
                }
            }
            if (requested && !want) {
                unlink(kPromptReq);
                requested = false;
                g_ready = false;
                printf("AA_PROMPT_OUT prompt over: b8 released\n");
                closeOut();
            }
        }
        if (g_h) pump();
        else usleep(20000);
    }
    if (requested) unlink(kPromptReq);
    closeOut();
    return 0;
}

} // namespace

bool start(const char* endpoint, const Source& source) {
    if (g_threadOn) return true;
    if (!endpoint || !*endpoint || !source.pending || !source.fill || !source.failed) return false;
    g_lib = dlopen("/opt/sys/lib/liba2i_client.so", RTLD_NOW);
    if (!g_lib) g_lib = dlopen("liba2i_client.so", RTLD_NOW);
    if (!g_lib) {
        printf("AA_PROMPT_OUT liba2i_client not loaded: %s\n", dlerror());
        return false;
    }
    a_open = (open_t)dlsym(g_lib, "A2I_Client_Open");
    a_close = (close_t)dlsym(g_lib, "A2I_Client_Close");
    a_notify = (handle_t)dlsym(g_lib, "A2I_Client_GetNotification");
    a_getbuf = (getbuf_t)dlsym(g_lib, "A2I_Client_GetBuffer");
    a_write = (write_t)dlsym(g_lib, "A2I_Client_Out_Write");
    a_err = (err_t)dlsym(g_lib, "A2I_Client_GetErrorDescription");
    if (!a_open || !a_close || !a_notify || !a_getbuf || !a_write) {
        printf("AA_PROMPT_OUT liba2i_client symbols missing\n");
        return false;
    }
    snprintf(g_endpoint, sizeof(g_endpoint), "%s", endpoint);
    g_src = source;
    g_stop = false;
    g_ready = false;
    unlink(kPromptReq);
    if (pthread_create(&g_thread, 0, writer, 0)) {
        printf("AA_PROMPT_OUT thread not started\n");
        return false;
    }
    g_threadOn = true;
    printf("AA_PROMPT_OUT ready: prompts without music -> %s over b8\n", g_endpoint);
    return true;
}

void stop() {
    if (!g_threadOn) return;
    g_stop = true;
    pthread_join(g_thread, 0);
    g_threadOn = false;
}

} // namespace promptout
} // namespace nbt

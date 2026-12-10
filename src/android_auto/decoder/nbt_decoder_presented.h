/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * nbt_decoder_presented.h: nbt_decoder tells native_service, through one RAM file, that it has handed pictures of the
 * current stream to the car and the car took them (VideoRenderFrame succeeded while the window was set to shown). That is
 * the only evidence of a picture on the car's screen that exists in this system: nbt_carplay and oneplus_native only
 * receive frames, they do not know whether any of them was decoded and shown. native_service passes it on to the HMI
 * page as "picture=presented" (the text "connected" needs it).
 *
 *   /fs/ram3/nbt-aa-presented
 *     pid=<pid of the nbt_decoder>
 *     ms=<CLOCK_MONOTONIC in ms of the first picture the car took in this stream session>
 * Written once per stream session (one writer of the FIFO, one Android Auto or CarPlay session) through name.tmp and
 * rename, by the display thread, after the first successful VideoFrame / VideoRenderFrame; removed when the session's
 * writer closes the FIFO, when the next one opens it and when the program ends. The file is passive: no part of nbt_decoder
 * reads it back, and nothing about the window (shown, hidden, set again), the stream or the start of the decoder depends on
 * it. A reader takes it only for the nbt_decoder it started (pid) and only if it is newer than the session it asks about
 * (ms), so a file left by an earlier session, a crash or another decoder says nothing.
 *
 * The first picture needs the window to be shown, which needs the page in front (no /fs/ram3/nbt-aa-hidden) and a session
 * that runs (/fs/ram3/nbt-aa-state): the file is the consequence of the window, never its cause (docs/CARPLAY.md, Status).
 * Header only, C (gcc 4.4, gnu89) and the host tests.
 */
#ifndef NBT_DECODER_PRESENTED_H
#define NBT_DECODER_PRESENTED_H

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DEC_PRESENTED_FILE "/fs/ram3/nbt-aa-presented"

/* the file's text; returns its length, 0 if the buffer is too small */
static inline unsigned dec_presented_format(char* out, unsigned size, long pid, long long ms)
{
    const int n = snprintf(out, size, "pid=%ld\nms=%lld\n", pid, ms);
    return n > 0 && (unsigned)n < size ? (unsigned)n : 0;
}

/* 0 if both lines are there, else -1 */
static inline int dec_presented_parse(const char* text, long* pid, long long* ms)
{
    int have = 0;
    const char* p;
    for (p = text; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : 0) {
        if (!strncmp(p, "pid=", 4)) {
            *pid = atol(p + 4);
            have |= 1;
        } else if (!strncmp(p, "ms=", 3)) {
            *ms = atoll(p + 3);
            have |= 2;
        }
    }
    return have == 3 ? 0 : -1;
}

/* native_service: 0 if the file is from the nbt_decoder with this pid and was written at or after since_ms (its own
 * CLOCK_MONOTONIC, the time its session was started); the time of the first picture in *ms. -1: not presented (yet). */
static inline int dec_presented_read(const char* path, long pid, long long since_ms, long long* ms)
{
    char text[96];
    long file_pid = 0;
    size_t n;
    FILE* f = fopen(path, "r");
    if (!f)
        return -1;
    n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = 0;
    if (dec_presented_parse(text, &file_pid, ms) || file_pid != pid || *ms < since_ms)
        return -1;
    return 0;
}

/* nbt_decoder: the once-per-session mark. note() is called after every picture the car took (cheap when marked), reset()
 * at the start and at the end of a stream session and at exit. One mutex covers the flag and the file, so a reset cannot
 * be followed by the file of the session it ended. */
struct dec_presented {
    pthread_mutex_t m;
    int marked;
};
#define DEC_PRESENTED_INIT {PTHREAD_MUTEX_INITIALIZER, 0}

/* returns 1 when this call wrote the file (the first picture of the session), 0 when it was marked already or the file
 * could not be written (then the next call tries again) */
static inline int dec_presented_note(struct dec_presented* d, const char* path, long pid, long long now_ms)
{
    char text[96], tmp[300];
    FILE* f;
    int ok = 0;
    unsigned n;
    pthread_mutex_lock(&d->m);
    if (!d->marked && (n = dec_presented_format(text, sizeof(text), pid, now_ms)) != 0 &&
        (unsigned)snprintf(tmp, sizeof(tmp), "%s.tmp", path) < sizeof(tmp) && (f = fopen(tmp, "w")) != 0) {
        const int wrote = fwrite(text, 1, n, f) == n;
        if (fclose(f) == 0 && wrote && rename(tmp, path) == 0) {
            d->marked = ok = 1;
        } else
            unlink(tmp);
    }
    pthread_mutex_unlock(&d->m);
    return ok;
}

static inline void dec_presented_reset(struct dec_presented* d, const char* path)
{
    pthread_mutex_lock(&d->m);
    d->marked = 0;
    unlink(path);
    pthread_mutex_unlock(&d->m);
}

#endif

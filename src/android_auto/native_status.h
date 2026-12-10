/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Copyright (c) 2026 the NBT Android Auto contributors
 *
 * native_status.h: the extra lines native_service adds to /fs/ram3/nbt-aa-state while a session runs, so that the HMI page
 * does not say "connected" for as long as the session's process lives. Pure code on two small files; the service and the
 * host test (test_native_status.c) include it, nothing is copied.
 *
 * What the service knows: "state=running" means the process of the session (nbt_carplay, or oneplus_native for Android
 * Auto) was started and has not ended. That is all it means, and it stays so: nbt_decoder reads state=running for its
 * window, and the plugin takes it for "a session may be brought to the front". The lines below only describe how far the
 * session has really come, for the status TEXT:
 *   carplay=<stage>      CarPlay only: the stage nbt_carplay wrote (cp_stage.h), or "starting" while there is no valid
 *                        file of the nbt_carplay this service started (no file, an earlier run's, another pid)
 *   carplay_age=<s>      with carplay=closed: whole seconds since it closed (the page asks for a reconnect after a while)
 *   picture=presented    nbt_decoder took the first picture of this session for the car (nbt_decoder_presented.h)
 *   picture=waiting      decoder mode, and it has not (yet)
 * No picture line without decoder mode (the old modes have no such evidence: the page then behaves as before). Neither line
 * is read back by the service; none of them changes what it starts, ends or reports as state.
 */
#ifndef NBT_NATIVE_STATUS_H
#define NBT_NATIVE_STATUS_H

#include <stdio.h>
#include <string.h>
#include "../carplay/cp_stage.h"
#include "decoder/nbt_decoder_presented.h"

struct ns_session {
    int on;             /* a session's process runs: its lines are added */
    int carplay;        /* the process is nbt_carplay (else oneplus_native) */
    int decoder_mode;   /* nbt_decoder shows the picture */
    long cp_pid;        /* nbt_carplay's pid */
    long dec_pid;       /* the nbt_decoder this service started or took over */
    long long began_ms; /* ms() just before the session's process was started */
};

/* the lines (each ending in a newline, none when the session is not on); returns their length */
static inline unsigned ns_lines(char* out, unsigned size, const struct ns_session* s, long long now_ms, const char* stage_path,
                                const char* presented_path)
{
    unsigned n = 0;
    int w;
    out[0] = 0;
    if (!s->on)
        return 0;
    if (s->carplay) {
        int stage = CP_STAGE_STARTING;
        long long entered = 0;
        if (cp_stage_read(stage_path, s->cp_pid, s->began_ms, &stage, &entered))
            stage = CP_STAGE_STARTING;
        w = snprintf(out + n, size - n, "carplay=%s\n", cp_stage_name(stage));
        if (w < 0 || (unsigned)w >= size - n)
            return out[0] = 0, 0;
        n += (unsigned)w;
        if (stage == CP_STAGE_CLOSED) {
            const long long age = (now_ms - entered) / 1000;
            w = snprintf(out + n, size - n, "carplay_age=%lld\n", age > 0 ? age : 0);
            if (w < 0 || (unsigned)w >= size - n)
                return out[0] = 0, 0;
            n += (unsigned)w;
        }
    }
    if (s->decoder_mode) {
        long long at;
        const int shown = dec_presented_read(presented_path, s->dec_pid, s->began_ms, &at) == 0;
        w = snprintf(out + n, size - n, "picture=%s\n", shown ? "presented" : "waiting");
        if (w < 0 || (unsigned)w >= size - n)
            return out[0] = 0, 0;
        n += (unsigned)w;
    }
    return n;
}

#endif

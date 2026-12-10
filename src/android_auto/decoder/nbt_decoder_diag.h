/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * nbt_decoder_diag.h: which video calls nbt_decoder writes a passive diagnostic line for, and the text of that line.
 * Pure (no I/O, no car calls): nothing in here can change what nbt_decoder asks of the car. Used only when the file
 * /var/opt/hmi/data/rw/NbtAndroidAutoRT/decoder.diag existed when the program started (off by default).
 *
 * What the lines are for: the picture can stop while the session, the decoding and the sound go on (every
 * VideoFrame / VideoRenderFrame / VideoDecode then waits the library's full timeout and returns 0x800f0053 or
 * 0x80110053). The normal log has the first failures but no wall clock, no duration of VideoRenderFrame, no sign of
 * how often the window is set again, and nothing about the good calls around a failure. These lines give both clocks
 * side by side (never converted into one another: "mono" is CLOCK_MONOTONIC in ms, the same clock as the first column
 * of the log; "wall" is CLOCK_REALTIME in ms, comparable to the head unit's `date` and to the system log), the call, its
 * result, its duration, and opaque pointers for identity. No private data is written.
 *
 * Sampling (diag_sample): failures, the first 10 of a run of them and then every 50th; successes, the first after a
 * start or after a failure, and then every 100th. The transitions (first failure after successes, first success after
 * failures) are always written, with the length of the run that ended.
 *
 * Compatible with GCC 4.4.2 (gnu99).
 */
#ifndef NBT_DECODER_DIAG_H
#define NBT_DECODER_DIAG_H

#include <stdio.h>

enum diag_call { DIAG_VIDEOFRAME = 0, DIAG_RENDERFRAME = 1, DIAG_VIDEODECODE = 2, DIAG_CALLS = 3 };

static inline const char* diag_call_name(int call)
{
    switch (call) {
    case DIAG_VIDEOFRAME:
        return "VideoFrame";
    case DIAG_RENDERFRAME:
        return "VideoRenderFrame";
    case DIAG_VIDEODECODE:
        return "VideoDecode";
    default:
        return "?";
    }
}

/* per call kind: how many results of the same kind in a row so far (sign tells which kind: >0 successes, <0 failures) */
struct diag_run {
    long run;
};

enum diag_log { DIAG_QUIET = 0, DIAG_LOG = 1, DIAG_LOG_TRANSITION = 2 };

/* Decide about one result. failed: the call returned an error. *ended = the length of the run of the other kind that
 * this result ends (only set with DIAG_LOG_TRANSITION), 0 otherwise. */
static inline int diag_sample(struct diag_run* r, int failed, long* ended)
{
    *ended = 0;
    if (failed) {
        if (r->run >= 0) { /* first failure after successes (or at the start) */
            *ended = r->run;
            r->run = -1;
            return DIAG_LOG_TRANSITION;
        }
        --r->run;
        return (-r->run <= 10 || (-r->run) % 50 == 0) ? DIAG_LOG : DIAG_QUIET;
    }
    if (r->run <= 0) { /* first success after failures, or the first ever */
        *ended = -r->run;
        r->run = 1;
        return DIAG_LOG_TRANSITION;
    }
    ++r->run;
    return r->run % 100 == 0 ? DIAG_LOG : DIAG_QUIET;
}

/* "diag: mono=<ms> wall=<ms> <call> ok|failed 0x<code> <duration> us[ run-ended=<n>][ <details>]" into buf; 0 = fits */
static inline int diag_format(char* buf, size_t size, long long mono_ms, long long wall_ms, int call, int failed, int code,
                              long long dur_us, int transition, long ended, const char* details)
{
    char run[40];
    int n;
    if (transition)
        snprintf(run, sizeof(run), " run-ended=%ld", ended);
    else
        run[0] = 0;
    n = snprintf(buf, size, "diag: mono=%lld wall=%lld %s %s 0x%08x %lld us%s%s%s", mono_ms, wall_ms, diag_call_name(call),
                 failed ? "failed" : "ok", (unsigned)code, dur_us, run, details && details[0] ? " " : "",
                 details ? details : "");
    return n > 0 && (size_t)n < size ? 0 : -1;
}

#endif

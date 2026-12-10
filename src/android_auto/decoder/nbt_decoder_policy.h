/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * nbt_decoder_policy.h: may native_service start (another) nbt_decoder in this boot? The decision is pure; the small
 * marker-file protocol both programs share (dec_mark_*, dec_decide_from_files) is the only I/O in this header.
 *
 * Why: the car's window server keeps the first video stream's window for the whole boot. A second nbt_decoder that
 * creates a stream again got no picture ("window 1024 ... already allocated", the car's decoder out of surfaces) and,
 * in one trace, took the whole head unit down (docs/DECODER.md, car 2026-11-24). Creating a stream again in the same
 * boot has not been shown to be safe. So once a car video stream may exist in this boot, no further nbt_decoder is
 * started: native_service writes reboot.required and the page asks for a restart of the head unit, as it already did
 * for a second decoder, but without making the second stream.
 *
 * The markers are files in native_service's runtime folder /fs/ram3/nbt-aa-native (RAM: gone at the next boot, which
 * is the lifetime of the car's stream). nbt_decoder runs with that folder as its working directory. Every marker is an
 * empty file: its existence is the information, and creating a file is one directory entry, so a reader sees all of
 * it or none.
 *   decoder.creating  written by nbt_decoder BEFORE it asks the car for its stream (before VideoConfigure, which is
 *                     where the library takes the stream id and its surfaces from the configuration, and so before
 *                     VideoStreamCreate). If the process dies inside or right after those calls the stream may exist
 *                     anyway, so this marker blocks. It is removed only when VideoConfigure itself returned an error;
 *                     once it succeeded the stream id has been taken, and later errors (buffers, VideoStreamCreate) keep
 *                     the marker. Writing it again in the same process (a retry) is harmless.
 *   decoder.streamed  written right after VideoStreamCreate returned success (before anything else is done with the
 *                     stream): a car stream exists in this boot.
 *   decoder.hwfail    written by hw_give_up() just before nbt_decoder ends with exit code 3: the car's hardware
 *                     decoder gave up. That is always after the stream; without any stream marker (it does not occur
 *                     in practice) the next decoder would start without --hw.
 * One of creating / streamed is enough to block. A marker is not a perfect record of what the proprietary library did:
 * a call that returned an error may still have left a half-created stream, and nothing here knows about streams made
 * by other programs. If the creating marker cannot be written, nbt_decoder does not make the calls at all. Removing
 * the markers by hand while the head unit runs defeats the protection.
 *
 * Compatible with GCC 4.4.2 (gnu89 for native_service, gnu99 for nbt_decoder and the host tests).
 */
#ifndef NBT_DECODER_POLICY_H
#define NBT_DECODER_POLICY_H

#include <fcntl.h>
#include <unistd.h>

#define DEC_MARK_CREATING "decoder.creating"
#define DEC_MARK_STREAMED "decoder.streamed"
#define DEC_MARK_HWFAIL "decoder.hwfail"

enum dec_decision {
    DEC_RUNNING = 0,   /* a decoder runs (own child or adopted): nothing to start, nothing to end */
    DEC_SPAWN = 1,     /* none runs and no car stream may exist: start it as configured */
    DEC_SPAWN_CPU = 2, /* same, but without --hw (it gave up on the car's decoder before any stream existed) */
    DEC_BLOCKED = 3    /* none runs and a car stream may exist in this boot: do not start, ask for a restart */
};

/* running: the decoder process is alive; streamed / creating / hwfail: the marker files exist */
static inline int dec_decision_for(int running, int streamed, int creating, int hwfail)
{
    if (running)
        return DEC_RUNNING;
    if (streamed || creating)
        return DEC_BLOCKED;
    return hwfail ? DEC_SPAWN_CPU : DEC_SPAWN;
}

enum dec_adopt { DEC_ADOPT = 1, DEC_END = 0 };

/* A decoder from the previous service run is alive and its command line differs from the wanted one, or the service is
 * not in decoder mode. A healthy decoder whose car stream may exist is never ended for that, in decoder mode or not: it
 * could not be replaced in this boot anyway, so the new arguments (or the mode) apply after the next start of the head
 * unit. A decoder that has not got as far as any stream may be replaced / ended as before. */
static inline int dec_adopt_mismatched(int decoder_mode, int stream)
{
    (void)decoder_mode;
    return stream ? DEC_ADOPT : DEC_END;
}

/* ---- the marker files, in the current folder ---- */

static inline int dec_mark_exists(const char* name)
{
    return access(name, F_OK) == 0;
}

/* an empty file; 0 = ok, -1 = could not be created */
static inline int dec_mark_write(const char* name)
{
    const int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;
    return close(fd) == 0 ? 0 : -1;
}

/* BEFORE the car is asked for its stream: 0 = the marker exists, the calls may be made; -1 = it could not be written:
 * do not call */
static inline int dec_mark_before_create(void)
{
    return dec_mark_write(DEC_MARK_CREATING);
}

/* VideoConfigure returned an error (nothing after it ran): no stream is assumed, a later attempt is allowed */
static inline void dec_mark_create_failed(void)
{
    unlink(DEC_MARK_CREATING);
}

/* VideoStreamCreate returned success. The creating marker stays (it already blocks). 0 = written; -1 = not written,
 * which does not change the decision because the creating marker is there. */
static inline int dec_mark_after_create(void)
{
    return dec_mark_write(DEC_MARK_STREAMED);
}

/* 1 = a car stream may exist in this boot (either stream marker) */
static inline int dec_stream_may_exist(void)
{
    return dec_mark_exists(DEC_MARK_STREAMED) || dec_mark_exists(DEC_MARK_CREATING);
}

/* native_service: the decision for the files in the current folder */
static inline int dec_decide_from_files(int running)
{
    return dec_decision_for(running, dec_mark_exists(DEC_MARK_STREAMED), dec_mark_exists(DEC_MARK_CREATING),
                            dec_mark_exists(DEC_MARK_HWFAIL));
}

#endif

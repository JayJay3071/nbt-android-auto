/* nbt_carplay: the stages of a CarPlay connection, as nbt_carplay knows them (docs/CARPLAY.md, "Status").
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 *
 * nbt_carplay writes the name of its current stage to a RAM file on every change (stage_set, cp_util.c; the receiver
 * in cp_airplay.c decides which session may do it). native_service reads it, checks that it is from the nbt_carplay it
 * started and adds it to its public status as "carplay=<name>". The file only informs the status text; nothing in
 * nbt_carplay, native_service, nbt_decoder or the plugin waits for it or is started or shown because of it.
 *
 * File: three lines, written as a whole through name.tmp and rename:
 *   stage=<name>
 *   pid=<pid of the nbt_carplay that wrote it>
 *   ms=<CLOCK_MONOTONIC in ms when this stage was entered>
 * pid and ms keep a file of an earlier run (or of a program that is gone) from being taken for the current one.
 * C only (gcc 4.4, gnu89), no dependencies beyond libc: nbt_carplay, native_service and the host tests share it.
 */
#ifndef NBT_CARPLAY_CP_STAGE_H
#define NBT_CARPLAY_CP_STAGE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CP_STAGE_FILE "/fs/ram3/nbt-aa-native/carplay.stage"

/* In the order of a normal connection; CLOSED ends it. The first six happen before any AirPlay session is the current
 * one and may be written from the iAP2 and start-up threads; the others belong to the current AirPlay session.
 * STARTING is never written: native_service shows it while there is no (valid) file. */
enum cp_stage {
    CP_STAGE_STARTING,
    CP_STAGE_ATTACHED,             /* the transport is up: the USB device (wired) or the bridge board (wireless) is open */
    CP_STAGE_IAP2_AUTHENTICATED,   /* the iPhone's iAP2 authentication succeeded */
    CP_STAGE_SESSION_REQUESTED,    /* CarPlayStartSession sent */
    CP_STAGE_AIRPLAY_CONNECTED,    /* an AirPlay control connection arrived (not yet verified) */
    CP_STAGE_PAIR_VERIFY_DONE,     /* that connection is verified: the current session */
    CP_STAGE_SETUP_DONE,           /* the SETUP that offers the screen stream is handled; the iPhone has not connected to it */
    CP_STAGE_SCREEN_CONNECTED,     /* the iPhone connected to the screen stream's data port; no frame yet */
    CP_STAGE_STREAMING,            /* the first frame of the current session arrived and went to the decoder's FIFO (to
                                    * nobody if no decoder reads it). nbt_carplay only receives frames: whether any is
                                    * shown is told by nbt_decoder (nbt_decoder_presented.h), not by this stage */
    CP_STAGE_CLOSED,               /* the current AirPlay session ended and none took over; the program is still there */
    CP_STAGE_COUNT
};

/* the name of a stage ("" if out of range); only a-z, 0-9 and '-' */
static inline const char* cp_stage_name(int stage)
{
    static const char* const names[CP_STAGE_COUNT] = {
        "starting",        "attached",   "iap2-authenticated", "session-requested", "airplay-connected",
        "pair-verify-done", "setup-done", "screen-connected",   "streaming",         "closed"};
    return stage >= 0 && stage < CP_STAGE_COUNT ? names[stage] : "";
}

/* the stage with this name (n bytes, not terminated), -1 if there is none */
static inline int cp_stage_from_name(const char* name, unsigned n)
{
    int i;
    for (i = 0; i < CP_STAGE_COUNT; ++i)
        if (strlen(cp_stage_name(i)) == n && !memcmp(cp_stage_name(i), name, n))
            return i;
    return -1;
}

/* the file's text for a stage; returns its length, 0 if the buffer is too small */
static inline unsigned cp_stage_format(char* out, unsigned size, int stage, long pid, long long ms)
{
    const int n = snprintf(out, size, "stage=%s\npid=%ld\nms=%lld\n", cp_stage_name(stage), pid, ms);
    return n > 0 && (unsigned)n < size ? (unsigned)n : 0;
}

/* The stage, pid and time of a file's text; 0 if all three lines are there and the stage is known, else -1. */
static inline int cp_stage_parse(const char* text, int* stage, long* pid, long long* ms)
{
    const char* p;
    const char* e;
    int have = 0;
    for (p = text; *p; p = *e ? e + 1 : e) {
        e = strchr(p, '\n');
        if (!e)
            e = p + strlen(p);
        if (!strncmp(p, "stage=", 6)) {
            const int s = cp_stage_from_name(p + 6, (unsigned)(e - (p + 6)));
            if (s < 0)
                return -1;
            *stage = s;
            have |= 1;
        } else if (!strncmp(p, "pid=", 4)) {
            *pid = atol(p + 4);
            have |= 2;
        } else if (!strncmp(p, "ms=", 3)) {
            *ms = atoll(p + 3);
            have |= 4;
        }
    }
    return have == 7 ? 0 : -1;
}

/* native_service: the stage of the nbt_carplay with this pid, started at since_ms (its own CLOCK_MONOTONIC). 0 and the
 * stage and its time when the file is there, parses, is from that pid and is not older than the start; -1 otherwise
 * (no file, someone else's, an earlier run's). */
static inline int cp_stage_read(const char* path, long pid, long long since_ms, int* stage, long long* entered_ms)
{
    char text[128];
    FILE* f = fopen(path, "r");
    size_t n;
    long file_pid = 0;
    if (!f)
        return -1;
    n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = 0;
    if (cp_stage_parse(text, stage, &file_pid, entered_ms) || file_pid != pid || *entered_ms < since_ms)
        return -1;
    return 0;
}

#endif

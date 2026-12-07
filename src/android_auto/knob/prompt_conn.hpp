// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Taken from nbt_knob.cpp of valinet's fork (https://github.com/valinet/nbt-android-auto at f656542), Copyright (c)
// 2026 Valentin Radu, there under the PolyForm Noncommercial License 1.0.0; see NOTICE.md: the ConnectionMaster command
// and the prompt connection. Changes for this project (2026-12-07): the request must be fresh, and the Google
// Assistant's muting of another source is left out.
//
// Android Auto prompts without music (aa_prompt_out.hpp): the session writes them into io-amp input_stereo_3 and
// creates kPromptReq; nbt_knob then builds connection b8 (the browser's: interrupting, the car mutes its main source and
// plays input_stereo_3; car-tested by valinet 2026-11-18), writes kPromptReady when the source master 100E has built
// it, and removes it (054) once the request is gone or older than 3 s (a session that died must not leave the car's
// source muted). This is the one thing nbt_knob sends to the car.
#ifndef PROMPT_CONN_HPP
#define PROMPT_CONN_HPP

#include "most/client.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace promptconn {

const char* const kPromptReq = "/fs/ram3/nbt-aa-prompt";
const char* const kPromptReady = "/fs/ram3/nbt-aa-prompt-ready";
unsigned g_promptConn = 0xB8;      // NBT_PROMPT_CONN (hex, 0 = off)
bool g_promptBuilt = false;        // our b8 is up or requested
unsigned g_promptHandle = 0;       // handle of our b8 build

// one ConnectionMaster command to 100E (valinet's car 2026-11-18): fkt 053 BuildHighSyncConnection / 054 Remove..., op 6
// StartResultAck, data {handle hi, lo, connection hi, lo}. Returns the handle (0 = not sent).
inline unsigned connectionCmd(nbt::most::Client& most, unsigned fkt, unsigned conn) {
    static unsigned handle = 0x0100;
    handle = (handle + 1) & 0xFFFF;
    if (handle < 0x0100) handle = 0x0100;                         // keep clear of the HMI's small handles
    nbt::most::Msg m;
    m.txType = 0; m.varTag = 1; m.varVal = 0;
    m.dst = 0x100E; m.src = (uint16_t)most.deviceId(); m.fblock = 0x03; m.inst = 0x00; m.fkt = (uint16_t)fkt; m.opType = 0x6;
    m.hdrTag = 0xFFFFu;
    const uint8_t d[4] = { (uint8_t)(handle >> 8), (uint8_t)handle, (uint8_t)(conn >> 8), (uint8_t)conn };
    m.data.assign(d, d + 4);
    return most.send(m) ? handle : 0;
}

// call about every 50 ms
inline void poll(nbt::most::Client& most) {
    if (!g_promptConn) return;
    struct stat st;
    const bool want = stat(kPromptReq, &st) == 0 && time(0) - st.st_mtime <= 3;
    if (want && !g_promptBuilt) {
        unlink(kPromptReady);
        g_promptHandle = connectionCmd(most, 0x053, g_promptConn);
        g_promptBuilt = true;
        printf("[Prompt] Android Auto prompt: build %02X (handle %04X)\n", g_promptConn, g_promptHandle);
    } else if (!want && g_promptBuilt) {
        const unsigned h = connectionCmd(most, 0x054, g_promptConn);
        g_promptBuilt = false;
        g_promptHandle = 0;
        unlink(kPromptReady);
        printf("[Prompt] prompt over: remove %02X (handle %04X)\n", g_promptConn, h);
    }
}

// 100E's answer to our build / remove: ResultAck (D) or ErrorAck (9, "06 nn" = parameter nn wrong, 42 not available)
inline void onResult(const nbt::most::View& m, void*) {
    if ((m.fkt != 0x053 && m.fkt != 0x054) || m.len < 2 || m.data[0] == 0x00) return;  // handles below 0x0100: the HMI's
    const unsigned handle = (unsigned)m.data[0] << 8 | m.data[1];
    printf("[Prompt] %s handle %04X: %s", m.fkt == 0x053 ? "build" : "remove", handle,
           m.op == 0xD ? "done" : m.op == 0x9 ? "ERROR" : "?");
    for (size_t i = 2; i < m.len && i < 8; ++i) printf(" %02x", m.data[i]);
    printf("\n");
    if (m.fkt == 0x053 && handle == g_promptHandle && g_promptBuilt && m.op == 0xD) {
        if (FILE* f = fopen(kPromptReady, "w")) fclose(f);
    }
}

inline void start(nbt::most::Client& most) {
    if (const char* v = getenv("NBT_PROMPT_CONN")) g_promptConn = (unsigned)strtoul(v, 0, 16);
    unlink(kPromptReady);
    if (!g_promptConn) return;
    if (!most.addRoute(0x03, 0x00, 0x053, nbt::most::kAny, &onResult, NULL) ||
        !most.addRoute(0x03, 0x00, 0x054, nbt::most::kAny, &onResult, NULL)) {
        printf("[Prompt] no room for the result routes: no prompts over the car's prompt connection\n");
        g_promptConn = 0;
    }
}

// before the program ends: never leave the car's source muted
inline void stop(nbt::most::Client& most) {
    if (g_promptBuilt) { connectionCmd(most, 0x054, g_promptConn); unlink(kPromptReady); usleep(200000); }
    g_promptBuilt = false;
}

} // namespace promptconn

#endif // PROMPT_CONN_HPP

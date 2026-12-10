/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * fake_diag.c - emulator only (fake_diag in the image): plays the head unit's own diagnostic server (NbtDiagHuHighApp,
 * HSFZ on port 6801, all interfaces) for nbt_reset, which the emulator does not run. scripts/emulator.py builds it with
 * the QNX toolchain and starts it before HmiMain3D.
 *
 * It answers what nbt_reset sends, with the reply layout it reads: 10 xx; 11 01 (no reset here). Each request
 * acknowledged first (control word 0x0002), alive check as the head unit's.
 *
 * To test the failures: /fs/ram3/fake-diag-fail holds one key, used once (the file is removed then):
 *   <request>        answered 7F <service> 22: 10, 11
 *   silent<request>  not answered (the client's wait runs out)
 * e.g. echo 11 > /fs/ram3/fake-diag-fail. Every request and reply: stdout (the emulator's serial log, FAKE_DIAG lines).
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define FAIL "/fs/ram3/fake-diag-fail"

static int read_exact(int s, unsigned char* b, unsigned n)
{
    unsigned got = 0;
    while (got < n) {
        int r = read(s, b + got, n - got);
        if (r <= 0) return -1;
        got += (unsigned)r;
    }
    return 0;
}

static void frame(int s, unsigned ctrl, const unsigned char* uds, unsigned n)
{
    static unsigned char b[8 + 64];
    const unsigned len = n + 2;
    b[0] = (unsigned char)(len >> 24); b[1] = (unsigned char)(len >> 16); b[2] = (unsigned char)(len >> 8);
    b[3] = (unsigned char)len; b[4] = (unsigned char)(ctrl >> 8); b[5] = (unsigned char)ctrl;
    b[6] = 0x63; b[7] = 0xF4;
    memcpy(b + 8, uds, n);
    if (write(s, b, n + 8) < 0) perror("FAKE_DIAG write");
}

static void reply(int s, const unsigned char* uds, unsigned n)
{
    unsigned i;
    printf("FAKE_DIAG <-");
    for (i = 0; i < n && i < 16; ++i) printf(" %02X", uds[i]);
    printf(n > 16 ? " ... (%u)\n" : "\n", n);
    fflush(stdout);
    frame(s, 0x0001, uds, n);
}

/* the failure key for this request, if the test file names it: 1 refuse, 2 stay silent */
static int planned_failure(const char* key)
{
    char buf[32];
    FILE* f = fopen(FAIL, "r");
    int r = 0;
    if (!f) return 0;
    if (fgets(buf, sizeof(buf), f)) {
        buf[strcspn(buf, "\r\n ")] = 0;
        if (!strcmp(buf, key)) r = 1;
        else if (!strncmp(buf, "silent", 6) && !strcmp(buf + 6, key)) r = 2;
    }
    fclose(f);
    if (r) { unlink(FAIL); printf("FAKE_DIAG planned failure for %s: %s\n", key, r == 1 ? "refused" : "silent"); }
    return r;
}

static void handle(int s, const unsigned char* q, unsigned n)
{
    unsigned char r[16];
    char key[16];
    unsigned i;
    int fail;
    printf("FAKE_DIAG ->");
    for (i = 0; i < n && i < 16; ++i) printf(" %02X", q[i]);
    printf(n > 16 ? " ... (%u)\n" : "\n", n);
    snprintf(key, sizeof(key), "%02X", q[0]);
    if ((fail = planned_failure(key)) == 2) return;
    if (fail) { r[0] = 0x7F; r[1] = q[0]; r[2] = 0x22; reply(s, r, 3); return; }
    switch (q[0]) {
    case 0x10:
        r[0] = 0x50; r[1] = n > 1 ? q[1] : 0; r[2] = 0x00; r[3] = 0x32; r[4] = 0x01; r[5] = 0xF4;
        reply(s, r, 6);
        return;
    case 0x11:
        r[0] = 0x51; r[1] = n > 1 ? q[1] : 0;
        printf("FAKE_DIAG reset requested (not done in the emulator)\n");
        reply(s, r, 2);
        return;
    }
    r[0] = 0x7F; r[1] = q[0]; r[2] = 0x11;
    reply(s, r, 3);
}

int main(void)
{
    struct sockaddr_in a;
    int l, on = 1;
    l = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(6801);
    a.sin_addr.s_addr = htonl(INADDR_ANY);   /* as the head unit's server */
    if (l < 0 || bind(l, (struct sockaddr*)&a, sizeof(a)) < 0 || listen(l, 4) < 0) { perror("FAKE_DIAG listen"); return 1; }
    printf("FAKE_DIAG listening on 6801\n");
    fflush(stdout);
    for (;;) {
        static unsigned char q[8 + 70000];
        int s = accept(l, 0, 0);
        if (s < 0) { if (errno == EINTR) continue; perror("FAKE_DIAG accept"); return 1; }
        printf("FAKE_DIAG connection\n");
        for (;;) {
            unsigned len, ctrl;
            unsigned char ack[13];
            if (read_exact(s, q, 6) < 0) break;
            len = ((unsigned)q[0] << 24) | ((unsigned)q[1] << 16) | ((unsigned)q[2] << 8) | q[3];
            ctrl = ((unsigned)q[4] << 8) | q[5];
            if (len < 2 || len > sizeof(q) - 6 || read_exact(s, q + 6, len) < 0) break;
            if (ctrl == 0x0013) continue;                       /* alive check answer */
            if (ctrl != 0x0001 || len < 3) continue;
            memcpy(ack, q, 6 + (len < 7 ? len : 7));            /* the acknowledgement: header and the start */
            ack[0] = ack[1] = ack[2] = 0; ack[3] = (unsigned char)(len < 7 ? len : 7); ack[4] = 0x00; ack[5] = 0x02;
            if (write(s, ack, 6 + ack[3]) < 0) break;
            handle(s, q + 8, len - 2);
        }
        close(s);
        printf("FAKE_DIAG connection closed\n");
        fflush(stdout);
    }
}

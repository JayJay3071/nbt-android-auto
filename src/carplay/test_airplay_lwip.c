/* nbt_carplay host test: the AirPlay receiver (cp_airplay.c) on the real transport, lwIP over the NCM link (cp_net_lwip.c,
 * cp_ncm.c), as in the car. Two processes, each with its own lwIP, joined by two pipes that carry NTB16 blocks in
 * random pieces (see test_ncm_host.c): the "car" runs the receiver, the "phone" finds it by its link-local address
 * and opens several control connections (some overlapping), asks each for /info, and ends them in different ways.
 * Pairing is not attempted (scripts/test_airplay_session.py does that, on the host's own sockets).
 * The test prints "AIRPLAY LWIP TEST OK" when the receiver answered every connection and every session ended.
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
 */
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "lwip/sockets.h"
#include "cp.h"

#define CONNECTIONS 6

struct cp_options g_opt;
volatile int g_stop;
void cp_reached(int step) { (void)step; }

/* the fake chip, as in test_airplay_host.c */
int acp_open(void) { return 0; }
int acp_cert(const unsigned char** cert, unsigned* n)
{
    static const unsigned char CERT[] = "test certificate";
    *cert = CERT;
    *n = sizeof(CERT) - 1;
    return 0;
}
int acp_major(void) { return 2; }
int usb_gone(void) { return 0; }
int acp_sign(const unsigned char* challenge, unsigned clen, unsigned char* sig, unsigned* slen)
{
    memset(sig, 0xa5, 128);
    memcpy(sig, challenge, clen);
    *slen = 128;
    return 0;
}

static int g_fd, g_rd;

static int send_block(void* ctx, const unsigned char* b, unsigned n)
{
    (void)ctx;
    while (n) {   /* in random pieces */
        unsigned k = 1 + (unsigned)rand() % n;
        if (write(g_fd, b, k) != (ssize_t)k)
            return -1;
        b += k;
        n -= k;
    }
    return 0;
}

static void* rx(void* a)
{
    unsigned char b[3000];
    (void)a;
    for (;;) {
        const ssize_t n = read(g_rd, b, 1 + (unsigned)rand() % sizeof(b));
        if (n <= 0)
            return 0;
        ncm_input(b, (unsigned)n);
    }
}

static void up(const unsigned char mac[6])
{
    pthread_t t;
    net_init();
    ncm_start(mac, send_block, 0);
    pthread_create(&t, 0, rx, 0);
}

static const unsigned char CAR[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55}, PHONE[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};

static int connect_car(void)
{
    struct sockaddr_in6 a;
    unsigned char ip[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0x02 ^ 0x02, 0x11, 0x22, 0xff, 0xfe, 0x33, 0x44, 0x55};
    const int s = lwip_socket(AF_INET6, SOCK_STREAM, 0);
    memset(&a, 0, sizeof(a));
    a.sin6_len = sizeof(a);
    a.sin6_family = AF_INET6;
    a.sin6_port = lwip_htons(AIRPLAY_PORT);
    memcpy(&a.sin6_addr, ip, 16);
    if (lwip_connect(s, (struct sockaddr*)&a, sizeof(a)) < 0) {
        lwip_close(s);
        return -1;
    }
    return s;
}

/* GET /info on an open connection; 0 if the answer is a complete "200" with a body */
static int ask_info(int s)
{
    static const char REQ[] = "GET /info RTSP/1.0\r\nCSeq: 1\r\nContent-Length: 0\r\n\r\n";
    static char b[1 << 17];   /* /info carries the car's icon (PNG data): tens of KB */
    int n = 0;
    struct timeval tv = {10, 0};
    lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (lwip_send(s, REQ, sizeof(REQ) - 1, 0) != (ssize_t)sizeof(REQ) - 1)
        return say("phone: send failed"), -1;
    for (;;) {
        const int r = lwip_recv(s, b + n, sizeof(b) - 1 - (size_t)n, 0);
        char* body;
        unsigned long len;
        if (r <= 0)
            return say("phone: no complete answer (%d bytes)", n), -1;
        n += r;
        b[n] = 0;
        body = strstr(b, "\r\n\r\n");
        if (!body)
            continue;
        body += 4;
        if (strncmp(b, "RTSP/1.0 200", 12))
            return say("phone: answer is not 200: %.20s", b), -1;
        len = strtoul(strstr(b, "Content-Length: ") + 16, 0, 10);
        if (len > 0 && (unsigned long)(n - (body - b)) >= len)
            return 0;
    }
}

static int phone(void)
{
    int s[CONNECTIONS], i, bad = 0;
    struct linger lg = {1, 0};
    up(PHONE);
    sleep(1);
    for (i = 0; i < CONNECTIONS; ++i) {
        s[i] = connect_car();
        if (s[i] < 0)
            return say("phone: connection %d failed", i), 1;
    }
    for (i = 0; i < CONNECTIONS; ++i)
        bad += ask_info(s[i]) != 0;
    say("phone: %d connections open, %d answers bad", CONNECTIONS, bad);
    /* end them in different ways, in a different order from the opening */
    lwip_close(s[3]);                                                        /* orderly */
    lwip_setsockopt(s[1], SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
    lwip_close(s[1]);                                                        /* reset */
    lwip_shutdown(s[5], SHUT_WR);                                            /* half close */
    usleep(200000);
    lwip_close(s[5]);
    lwip_close(s[0]);
    lwip_close(s[4]);
    {   /* one more while others are going away */
        const int t = connect_car();
        if (t < 0 || ask_info(t))
            bad++;
        lwip_close(t);
    }
    lwip_close(s[2]);
    return bad ? 1 : 0;
}

int main(void)
{
    int ab[2], ba[2], st = 1;
    pid_t pid;
    setvbuf(stdout, 0, _IOLBF, 0);
    cp_random_init();
    if (pipe(ab) || pipe(ba))
        return 1;
    pid = fork();
    if (!pid) {
        g_fd = ba[1];
        g_rd = ab[0];
        _exit(phone());
    }
    g_fd = ab[1];
    g_rd = ba[0];
    alarm(90);
    g_opt.width = 1280;
    g_opt.height = 480;
    g_opt.fps = 60;
    g_opt.width_mm = 243;
    g_opt.height_mm = 91;
    g_opt.state_dir = "airplay-lwip-state";
    g_opt.aux_source = 0xf6;
    mkdir(g_opt.state_dir, 0700);
    up(CAR);
    if (airplay_identity() || airplay_start(AIRPLAY_PORT))
        return say("car: the receiver did not start"), 1;
    waitpid(pid, &st, 0);
    sleep(3);   /* the sessions' last reads time out and they end */
    {
        const int ok = WIFEXITED(st) && !WEXITSTATUS(st);
        printf("%s\n", ok ? "AIRPLAY LWIP TEST OK" : "AIRPLAY LWIP TEST FAILED");
        return !ok;
    }
}

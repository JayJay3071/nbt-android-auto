/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors */
/* Behavioural host test of the CarPlay USB layer: configuration selection, device identity, transfer submission against
 * usb_close, and the teardown of nbt_carplay (usb_open failures, failed starts, SIGTERM at various points, late aborts)
 * against the test-only usbdi stand-in (test/fake_usbdi.c).
 *
 * Only interfaces that exist in the base (upstream) code as well are used: usb_open / usb_xfer / usb_gone /
 * usb_close and struct usb of cp_usb.h, and nbt_carplay.c's own main (compiled as nbt_carplay_main, everything it calls
 * is stubbed below). cp_usb.c and nbt_carplay.c are separate objects. So the same test builds and runs against the
 * base files; the scenarios that describe a defect of the base fail there (by behaviour, not by compile error).
 *
 * Every scenario runs in a child process (own statics, own SIGTERM); children run in parallel. USB_LIFECYCLE_SERIAL=1:
 * one after the other. USB_LIFECYCLE_ONLY=text runs the scenarios whose name contains it. USB_LIFECYCLE_VERBOSE=1 prints
 * the log lines of the code under test.
 *
 * The fake is not the QNX stack. What the tests assume about it (not verified against the QNX headers or the car):
 * callbacks run on any thread, one per instance; usbd_io returns at once and calls the completion later;
 * usbd_abort_pipe ends the pipe's transfer through its completion (promptly in the default mode); sync (callback-less)
 * requests return when done; no callbacks after usbd_disconnect. Timing numbers are host numbers.
 *
 * Build (WSL, from the repository root; for the base files copy test/, this file and the base cp_usb.c, nbt_carplay.c
 * and headers into one directory):
 *   gcc -std=gnu99 -Wall -Wextra -I src/carplay/test/usbdi_shim -I src/carplay -I <mbedtls>/include \
 *       src/carplay/test_usb_lifecycle.c src/carplay/cp_usb.c src/carplay/test/fake_usbdi.c \
 *       -c ...; nbt_carplay.c with -Dmain=nbt_carplay_main; link with -lpthread
 */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "psa/crypto.h"
#include "cp.h"
#include "cp_lockdown.h"
#include "cp_usb.h"
#include <sys/usbdi.h>

#define APPLE_VENDOR 0x05ac
#define BUDGET_MS 4500   /* the service waits 5 s after SIGTERM */
#ifndef CP_STOPPING   /* the unpatched base */
#define CP_STOPPING() g_stop
#endif
#define FK_ABORTED 0x0a000000u   /* the status the fake ends an aborted transfer with (test/fake_usbdi.c) */

/* ---- stubs for everything cp_usb.c and nbt_carplay.c call ---- */

static int g_verbose;
static int g_airplay_rc, g_airplay_delay_ms, g_mux_pending;
static volatile int g_iap2_running;

void say(const char* fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (g_verbose)
        fprintf(stderr, "    | %s\n", line);
}

long long ms_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void sleep_ms(unsigned ms)
{
    usleep(ms * 1000);
}

void hexdump(const char* what, const void* b, unsigned n)
{
    (void)what;
    (void)b;
    (void)n;
}

void cp_random(void* out, size_t n)
{
    memset(out, 0x5a, n);
}

unsigned get16le(const unsigned char* p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

unsigned get32le(const unsigned char* p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

void put32le(unsigned char* p, unsigned v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

int cp_random_init(void) { return 0; }
psa_status_t psa_crypto_init(void) { return PSA_SUCCESS; }
int acp_open(void) { return 0; }
int airplay_identity(void) { return 0; }
void ncm_pcap(const char* path) { (void)path; }
int net_init(void) { return 0; }
int ncm_start(const unsigned char mac[6], ncm_send_fn send, void* ctx) { (void)mac; (void)send; (void)ctx; return 0; }
void ncm_input(const unsigned char* data, unsigned n) { (void)data; (void)n; }
void ncm_counts(unsigned long long* in, unsigned long long* out) { *in = *out = 0; }
const char* ncm_address(void) { return "fe80::1"; }
const char* airplay_public_hex(void) { return "00"; }
int audio_start(void) { return 0; }
static long long now_ms(void);
static volatile int g_audio_stop_ms, g_audio_stop_in;   /* the vendor audio library does not return for that long */
void audio_stop(void)
{
    long long until = now_ms() + g_audio_stop_ms;
    g_audio_stop_in = 1;
    while (now_ms() < until)
        usleep(5000);
}
void input_start(void) {}
void carkit_close(void) {}

/* the wireless / call / screen parts nbt_carplay.c links to; never reached in these runs (no --wireless) */
int airplay_active(void) { return 0; }
int airplay_sessions(void) { return 0; }
unsigned long long airplay_features(void) { return 0; }
const char* airplay_pairing_id(void) { return "x"; }
void airplay_wireless(const struct iap2_carplay* cp) { (void)cp; }
long long screen_last_message(void) { return 0; }
int net_tcp_listen(unsigned short port, unsigned short* bound) { (void)port; (void)bound; return -1; }
int net_accept(int s, struct net_addr* peer, int t) { (void)s; (void)peer; (void)t; return -1; }
int net_recv(int s, void* b, int n, int t) { (void)s; (void)b; (void)n; (void)t; return -1; }
int net_send(int s, const void* b, int n) { (void)s; (void)b; (void)n; return -1; }
void net_close(int s) { (void)s; }
const char* net_text(const struct net_addr* a, char* b, unsigned n) { (void)a; (void)n; return b; }
int stream_write(struct stream* s, const unsigned char* b, unsigned n) { (void)s; (void)b; (void)n; return -1; }
int stream_read_some(struct stream* s, unsigned char* b, unsigned n, unsigned ms) { (void)s; (void)b; (void)n; (void)ms; return -1; }
void tel_init(void) {}
void tel_start(void) {}
static volatile int g_tel_stop_in;
void tel_stop(void) { g_tel_stop_in = 1; }

int airplay_start(unsigned short port)
{
    (void)port;
    if (g_airplay_delay_ms)
        usleep((unsigned)g_airplay_delay_ms * 1000);   /* the readers are under way by then */
    return g_airplay_rc;
}

int carkit_connect(struct usb* u, struct stream** out)
{
    unsigned char b[64];
    unsigned actual = 0;
    *out = 0;
    if (g_mux_pending)   /* a read on the multiplexor that is with the stack when the program ends */
        usb_xfer(&u->mux_in, b, sizeof(b), 20, &actual);
    return 0;
}

int iap2_run(const struct iap2_io* io, const struct iap2_carplay* cp, int mode)
{
    (void)io;
    (void)cp;
    (void)mode;
    g_iap2_running = 1;
    while (!CP_STOPPING() && !usb_gone())
        usleep(10000);
    return -1;
}

/* ---- fake_usbdi.c API ---- */

enum { FK_OK, FK_NEVER, FK_ERR };
enum { FKA_NOW, FKA_LATE, FKA_NEVER };

void fk_reset(void);
void fk_set_round(unsigned round, const usbd_device_instance_t* insts, unsigned n);
void fk_set_select(unsigned index, const usbd_device_instance_t* insts, unsigned n);
void fk_set_post_carplay(const usbd_device_instance_t* insts, unsigned n);
void fk_set_mode(int in, int mode);
void fk_set_carplay_on(int on);
void fk_set_abort(int mode, int rc, unsigned delay_ms);
void fk_set_sync_delay(unsigned ms);
void fk_set_round_delay(unsigned ms);
void fk_set_stale_before_round(unsigned round, const usbd_device_instance_t* inst);
void fk_remove_instance(const usbd_device_instance_t* inst);
void fk_set_io_hook(unsigned char addr, void (*fn)(void*), void* arg);
void fk_complete_all(unsigned status, unsigned actual);
void fk_complete_pipe(unsigned char addr, unsigned status, unsigned actual);
void fk_set_pipe_abort(unsigned char addr, int mode, int rc, unsigned delay_ms);
void fk_insert_instance(const usbd_device_instance_t* inst);
unsigned fk_connects(void);
unsigned fk_disconnects(void);
unsigned fk_aborts(void);
unsigned fk_pending_now(void);
unsigned fk_pending_at_disconnect(void);
unsigned fk_io_after_disconnect(void);
unsigned fk_attach_count(void);
usbd_device_instance_t fk_attach_get(unsigned i);
unsigned fk_pipe_io(struct usbd_pipe* p);

int nbt_carplay_main(int argc, char** argv);

/* ---- harness ---- */

static const char* g_scenario = "";
static int g_pass, g_fail;

#define CHECK(c)                                                                          \
    do {                                                                                  \
        if (c)                                                                            \
            ++g_pass;                                                                     \
        else {                                                                            \
            ++g_fail;                                                                     \
            fprintf(stderr, "  FAIL [%s] line %d: %s\n", g_scenario, __LINE__, #c);        \
        }                                                                                 \
    } while (0)

static long long now_ms(void)
{
    return ms_now();
}

static usbd_device_instance_t mk(unsigned cfg, unsigned ifc, unsigned devno, unsigned path)
{
    usbd_device_instance_t i;
    memset(&i, 0, sizeof(i));
    i.ident.vendor = APPLE_VENDOR;
    i.ident.device = 0x12a8;
    i.devno = devno;
    i.path = path;
    i.config = cfg;
    i.iface = ifc;
    return i;
}

/* configuration 6: multiplexor 1, NCM control 3, NCM data 4; without_mux: the stack did not report interface 1 */
static unsigned cfg6(usbd_device_instance_t* o, unsigned devno, unsigned path, int without_mux)
{
    unsigned n = 0, k;
    for (k = 0; k < 5; ++k)
        if (!(without_mux && k == 1))
            o[n++] = mk(6, k, devno, path);
    return n;
}

/* the iPhone is plugged in with its CarPlay configuration already selected: usb_open takes about 1 s */
static void fake_configured(int without_mux)
{
    usbd_device_instance_t l[6];
    fk_reset();
    fk_set_carplay_on(1);
    fk_set_round(0, l, cfg6(l, 2, 1, without_mux));
    fk_set_mode(1, FK_NEVER);   /* nothing comes in from the iPhone: every read stays with the stack */
}

/* the iPhone as on the car: configuration 2; the CarPlay request makes it come again (device 3); the select of
 * configuration 6 reports configuration 6 (reconnect_only: configuration 1 only, then a reconnect reports 6) */
static void fake_full(int reconnect_only)
{
    usbd_device_instance_t r0 = mk(2, 0, 2, 1), post = mk(2, 0, 3, 1), one = mk(1, 0, 3, 1), l[6];
    fk_reset();
    fk_set_round(0, &r0, 1);
    fk_set_post_carplay(&post, 1);
    fk_set_mode(1, FK_NEVER);
    if (reconnect_only) {
        fk_set_select(0, &one, 1);
        fk_set_round(1, l, cfg6(l, 3, 1, 0));
    } else
        fk_set_select(0, l, cfg6(l, 3, 1, 0));
}


struct sig_arg {
    unsigned ms;
    unsigned count;   /* SIGTERMs, 20 ms apart */
    long long at;
};

static void* sig_thread(void* a)
{
    struct sig_arg* s = (struct sig_arg*)a;
    unsigned i;
    usleep(s->ms * 1000);
    __atomic_store_n(&s->at, now_ms(), __ATOMIC_SEQ_CST);
    for (i = 0; i < s->count; ++i) {
        if (i)
            usleep(20000);
        kill(getpid(), SIGTERM);
    }
    return 0;
}

/* nbt_carplay's main; sig_ms > 0: `count` SIGTERMs from that many ms on. Returns the ms from the signal (or the start) to the
 * return of main. */
static long long run_main_n(unsigned sig_ms, unsigned count, int* rc)
{
    char* argv_plain[] = {(char*)"nbt_carplay", (char*)"--state", (char*)".", 0};
    struct sig_arg s;
    pthread_t t;
    long long t0 = now_ms(), t1;
    s.ms = sig_ms;
    s.count = count;
    s.at = 0;
    if (sig_ms && pthread_create(&t, 0, sig_thread, &s) == 0)
        pthread_detach(t);
    *rc = nbt_carplay_main(3, argv_plain);
    t1 = now_ms();
    {
        const long long at = __atomic_load_n(&s.at, __ATOMIC_SEQ_CST);
        return t1 - (at ? at : t0);
    }
}

static long long run_main(unsigned sig_ms, int* rc)
{
    return run_main_n(sig_ms, 1, rc);
}

/* ---- scenarios: configuration selection and identity (usb_open) ---- */

/* the stack reports configuration 1 only after "select configuration 6", then a reconnect reports 6 */
static void sc_cfg_reconnect(void)
{
    struct usb u;
    const int rc = (fake_full(1), usb_open(&u, 60));
    CHECK(rc == 0);
    CHECK(fk_connects() == 2);
    CHECK(rc != 0 || (u.mux_in.pipe && u.ncm_out.pipe));
    usb_close(&u);
}

/* removals of the old configuration after the session is armed are not an unplug; one of the session's is */
static void sc_unplug(void)
{
    struct usb u;
    const int rc = (fake_full(0), usb_open(&u, 60));
    usbd_device_instance_t old = mk(2, 0, 3, 1), other = mk(6, 3, 8, 8), mine = mk(6, 3, 3, 1);
    CHECK(rc == 0);
    fk_remove_instance(&old);
    CHECK(usb_gone() == 0);
    fk_remove_instance(&other);   /* another device */
    CHECK(usb_gone() == 0);
    fk_remove_instance(&mine);
    CHECK(usb_gone() == 1);
    usb_close(&u);
}

/* ---- scenarios: usb_close and usb_xfer ---- */

static int open_configured(struct usb* u)
{
    fake_configured(0);
    return usb_open(u, 60);
}

static void read_pending(struct usb* u)
{
    unsigned char b[64];
    unsigned a = 0;
    CHECK(usb_xfer(&u->mux_in, b, 64, 20, &a) == ETIMEDOUT);
    CHECK(usb_xfer(&u->ncm_in, b, 64, 20, &a) == ETIMEDOUT);
    CHECK(u->have_int && usb_xfer(&u->ncm_int, b, 64, 20, &a) == ETIMEDOUT);
}

static void sc_close_pending(void)
{
    struct usb u;
    CHECK(open_configured(&u) == 0);
    read_pending(&u);
    CHECK(fk_pending_now() == 3);
    usb_close(&u);
    CHECK(fk_disconnects() == 1);
    CHECK(fk_aborts() == 3);
    CHECK(fk_pending_now() == 0);
    CHECK(fk_pending_at_disconnect() == 0);
    CHECK(u.conn == 0);
}

/* aborts that complete 300 ms late: all done before the disconnect, in a bounded time */
static void sc_close_slow(void)
{
    struct usb u;
    long long t;
    CHECK(open_configured(&u) == 0);
    read_pending(&u);
    fk_set_abort(FKA_LATE, EOK, 300);
    t = now_ms();
    usb_close(&u);
    t = now_ms() - t;
    printf("    usb_close with 3 aborts completing 300 ms late: %lld ms\n", t);
    CHECK(t < 2500);
    CHECK(fk_pending_at_disconnect() == 0);
    CHECK(fk_disconnects() == 1);
}

struct race {
    struct usb* u;
    int in_hook;
};

static void race_hook(void* a)
{
    struct race* r = (struct race*)a;
    int i;
    __atomic_store_n(&r->in_hook, 1, __ATOMIC_SEQ_CST);
    for (i = 0; i < 80 && fk_disconnects() == 0; ++i)   /* up to 400 ms inside usb_xfer: usb_close waits for us, it cannot disconnect before */
        usleep(5000);
}

static void* race_reader(void* a)
{
    struct race* r = (struct race*)a;
    unsigned char b[64];
    unsigned act = 0;
    usb_xfer(&r->u->ncm_in, b, 64, 20, &act);
    return 0;
}

/* a reader that has passed its checks submits while usb_close runs: nothing is left with the stack at the disconnect */
static void sc_close_vs_submit(void)
{
    struct usb u;
    struct race r;
    pthread_t t;
    CHECK(open_configured(&u) == 0);
    r.u = &u;
    r.in_hook = 0;
    fk_set_io_hook(0x81, race_hook, &r);
    pthread_create(&t, 0, race_reader, &r);
    while (!__atomic_load_n(&r.in_hook, __ATOMIC_SEQ_CST))
        usleep(1000);
    usb_close(&u);
    pthread_join(t, 0);
    CHECK(fk_disconnects() == 1);
    CHECK(fk_io_after_disconnect() == 0);
    CHECK(fk_pending_now() == 0);
}

struct loop {
    struct usb_pipe* p;
    unsigned n;
    int stop;
};

static void* loop_reader(void* a)
{
    struct loop* l = (struct loop*)a;
    unsigned char b[1024];
    unsigned act;
    while (!__atomic_load_n(&l->stop, __ATOMIC_SEQ_CST))
        usb_xfer(l->p, b, l->n, 10, &act);
    return 0;
}

/* three readers keep reading while usb_close runs */
static void sc_close_readers(void)
{
    struct usb u;
    struct loop l[3];
    pthread_t t[3];
    int i;
    CHECK(open_configured(&u) == 0);
    l[0].p = &u.mux_in;
    l[1].p = &u.ncm_in;
    l[2].p = &u.ncm_int;
    for (i = 0; i < 3; ++i) {
        l[i].n = 64;
        l[i].stop = 0;
        pthread_create(&t[i], 0, loop_reader, &l[i]);
    }
    usleep(150000);
    usb_close(&u);
    for (i = 0; i < 3; ++i)
        __atomic_store_n(&l[i].stop, 1, __ATOMIC_SEQ_CST);
    for (i = 0; i < 3; ++i)
        pthread_join(t[i], 0);
    CHECK(fk_disconnects() == 1);
    CHECK(fk_io_after_disconnect() == 0);
    CHECK(fk_pending_now() == 0);
    CHECK(fk_pending_at_disconnect() == 0);
}

/* The NCM sender (cp_ncm.c) is a thread of its own that writes blocks with usb_xfer(&ncm_out, ..., 1000 ms) in a loop and
 * is never joined. It keeps writing while usb_close runs and after it: every write that has started is accounted for
 * by usb_close, every later one is refused before it touches the pipe. */
struct sender {
    struct usb* u;
    int stop;
    unsigned ok, refused, other;
};

static void* sender_thread(void* a)
{
    struct sender* s = (struct sender*)a;
    unsigned char blk[512];
    unsigned act;
    memset(blk, 0x42, sizeof(blk));
    while (!__atomic_load_n(&s->stop, __ATOMIC_SEQ_CST)) {
        const int rc = usb_xfer(&s->u->ncm_out, blk, sizeof(blk), 1000, &act);
        if (rc == 0)
            __atomic_add_fetch(&s->ok, 1, __ATOMIC_SEQ_CST);
        else if (rc == EINVAL)
            __atomic_add_fetch(&s->refused, 1, __ATOMIC_SEQ_CST);
        else
            __atomic_add_fetch(&s->other, 1, __ATOMIC_SEQ_CST);
        if (rc)
            usleep(1000);
    }
    return 0;
}

static void sc_close_vs_ncm_sender(void)
{
    struct usb u;
    struct sender s;
    pthread_t t;
    unsigned before;
    CHECK(open_configured(&u) == 0);
    s.u = &u;
    s.stop = 0;
    s.ok = s.refused = s.other = 0;
    pthread_create(&t, 0, sender_thread, &s);
    usleep(150000);
    usb_close(&u);
    before = __atomic_load_n(&s.refused, __ATOMIC_SEQ_CST);
    usleep(100000);   /* the sender is still running: all of this is refused */
    __atomic_store_n(&s.stop, 1, __ATOMIC_SEQ_CST);
    pthread_join(t, 0);
    CHECK(s.ok > 0);
    CHECK(s.refused > before);
    CHECK(fk_disconnects() == 1);
    CHECK(fk_io_after_disconnect() == 0);
    CHECK(fk_pending_now() == 0);
    CHECK(fk_pending_at_disconnect() == 0);
}

/* the same with a write that the stack never completes: the sender is in the 1 s wait when usb_close comes */
static void sc_close_vs_ncm_sender_stalled(void)
{
    struct usb u;
    struct sender s;
    pthread_t t;
    CHECK(open_configured(&u) == 0);
    fk_set_mode(0, FK_NEVER);
    s.u = &u;
    s.stop = 0;
    s.ok = s.refused = s.other = 0;
    pthread_create(&t, 0, sender_thread, &s);
    usleep(150000);
    usb_close(&u);
    __atomic_store_n(&s.stop, 1, __ATOMIC_SEQ_CST);
    pthread_join(t, 0);
    CHECK(fk_disconnects() == 1);
    CHECK(fk_io_after_disconnect() == 0);
    CHECK(fk_pending_now() == 0);
    CHECK(fk_pending_at_disconnect() == 0);
}

/* a write that is aborted without the abort ending it: nothing new is submitted, no later result is taken for the
 * new data; once the old transfer has ended, the next write is a new transfer */
static void sc_out_abort_failed(void)
{
    struct usb u;
    unsigned char d[16];
    unsigned act = 99;
    long long t;
    int rc;
    CHECK(open_configured(&u) == 0);
    memset(d, 0x33, sizeof(d));
    fk_set_mode(0, FK_NEVER);
    fk_set_abort(FKA_NEVER, EIO, 0);
    rc = usb_xfer(&u.ncm_out, d, 16, 50, &act);
    CHECK(rc == EIO && act == 0);
    t = now_ms();
    rc = usb_xfer(&u.ncm_out, d, 16, 50, &act);   /* the second write */
    t = now_ms() - t;
    printf("    second write on a pipe whose abort failed: rc %d, %lld ms\n", rc, t);
    CHECK(rc == EIO && act == 0);
    CHECK(t < 500);
    CHECK(fk_pipe_io(u.ncm_out.pipe) == 1);
    fk_set_mode(0, FK_OK);
    fk_complete_all(0, 16);   /* the stack ends the old transfer, late */
    memset(d, 0x77, sizeof(d));
    rc = usb_xfer(&u.ncm_out, d, 16, 50, &act);
    CHECK(rc == 0 && act == 16);
    CHECK(fk_pipe_io(u.ncm_out.pipe) == 2);   /* the new data was submitted, not the old result taken for it */
    CHECK(u.ncm_out.buf[0] == 0x77);
    usb_close(&u);
}

/* ---- scenarios: nbt_carplay's own start and end ---- */

static void check_closed(void)
{
    CHECK(fk_disconnects() == 1);
    CHECK(fk_pending_now() == 0);
    CHECK(fk_pending_at_disconnect() == 0);
    CHECK(fk_io_after_disconnect() == 0);
}

/* AirPlay does not start with the NCM readers under way: the USB side is closed before the process ends */
static void sc_main_airplay_fails(void)
{
    int rc;
    fake_configured(0);
    g_airplay_rc = -1;
    g_airplay_delay_ms = 300;
    run_main(0, &rc);
    CHECK(rc == 1);
    CHECK(fk_aborts() >= 1);
    check_closed();
}

/* usb_open fails (no iPhone, then SIGTERM): the connection is closed */
static void sc_main_no_iphone(void)
{
    int rc;
    long long t;
    fk_reset();
    t = run_main(300, &rc);
    printf("    SIGTERM while waiting for an iPhone: %lld ms to exit\n", t);
    CHECK(rc == 1);
    CHECK(t < 1500);
    CHECK(fk_disconnects() == 1);
}

/* SIGTERM in a running session (a control: base and branch both close the USB side) */
static void sc_main_sigterm_session(void)
{
    int rc;
    long long t;
    fake_configured(0);
    g_mux_pending = 1;
    t = run_main(2500, &rc);
    printf("    SIGTERM in a session (3 reads pending): %lld ms to exit\n", t);
    CHECK(g_iap2_running);
    CHECK(t < 1500);
    check_closed();
}

/* SIGTERM while the stack does not report the multiplexor interface (usb_open waits for it for 6 s) */
static void sc_main_sigterm_mux_wait(void)
{
    int rc;
    long long t;
    fake_configured(1);
    t = run_main(2000, &rc);
    printf("    SIGTERM while waiting for the multiplexor interface: %lld ms to exit\n", t);
    CHECK(rc == 1);
    CHECK(t < 1500);
    CHECK(fk_disconnects() == 1);
}

/* SIGTERM during the NCM class requests (the iPhone does not answer them for 1 s each) */
static void sc_main_sigterm_params(void)
{
    int rc;
    long long t;
    fake_configured(0);
    fk_set_sync_delay(1000);
    t = run_main(1500, &rc);
    printf("    SIGTERM during the NCM class requests: %lld ms to exit\n", t);
    CHECK(t < 1800);
    CHECK(rc == 1);
    CHECK(fk_disconnects() == 1);
}

/* SIGTERM, the aborts complete 300 ms late (3 pipes) */
static void sc_main_sigterm_slow(void)
{
    int rc;
    long long t;
    fake_configured(0);
    g_mux_pending = 1;
    fk_set_abort(FKA_LATE, EOK, 300);
    t = run_main(2500, &rc);
    printf("    SIGTERM, 3 aborts completing 300 ms late: %lld ms to exit\n", t);
    CHECK(t < BUDGET_MS);
    check_closed();
}

/* ---- scenarios: usb_close with transfers that the stack ends late ---- */

/* five transfers with the stack: reads on the three input pipes, and a write that timed out on each output pipe (its
 * abort did not end it: the pipe keeps the old transfer) */
static void make_five_pending(struct usb* u)
{
    unsigned char d[16];
    unsigned act = 0;
    memset(d, 0x11, sizeof(d));
    read_pending(u);
    fk_set_mode(0, FK_NEVER);
    fk_set_abort(FKA_NEVER, EOK, 0);
    CHECK(usb_xfer(&u->mux_out, d, 16, 20, &act) == EIO);
    CHECK(usb_xfer(&u->ncm_out, d, 16, 20, &act) == EIO);
    CHECK(fk_pending_now() == 5);
}

/* all five pipes complete late, each its own time: all ended before the disconnect, no time beyond the sum */
static void sc_close_five_late(void)
{
    struct usb u;
    long long t;
    CHECK(open_configured(&u) == 0);
    make_five_pending(&u);
    fk_set_pipe_abort(0x82, FKA_LATE, EOK, 100);   /* mux in */
    fk_set_pipe_abort(0x02, FKA_LATE, EOK, 300);   /* mux out */
    fk_set_pipe_abort(0x81, FKA_LATE, EOK, 200);   /* ncm in */
    fk_set_pipe_abort(0x01, FKA_LATE, EOK, 400);   /* ncm out */
    fk_set_pipe_abort(0x83, FKA_LATE, EOK, 150);   /* ncm interrupt */
    t = now_ms();
    usb_close(&u);
    t = now_ms() - t;
    printf("    usb_close with 5 pending pipes completing 100..400 ms after their abort: %lld ms\n", t);
    CHECK(t < 3000);
    CHECK(fk_aborts() >= 5);
    check_closed();
}

/* usb_close twice (a second stop request): one disconnect, no wait */
static void sc_close_twice(void)
{
    struct usb u;
    long long t;
    CHECK(open_configured(&u) == 0);
    read_pending(&u);
    usb_close(&u);
    t = now_ms();
    usb_close(&u);
    CHECK(now_ms() - t < 500);
    CHECK(fk_disconnects() == 1);
    CHECK(fk_pending_at_disconnect() == 0);
}

struct plug {
    long long start;
};

static void* plug_thread(void* a)
{
    usbd_device_instance_t mine = mk(6, 3, 2, 1), again = mk(6, 3, 5, 1);
    (void)a;
    usleep(100000);
    fk_remove_instance(&mine);   /* the iPhone is unplugged while usb_close waits ... */
    usleep(50000);
    fk_insert_instance(&again);  /* ... and plugged in again */
    return 0;
}

/* removal and insertion callbacks while usb_close waits for late completions */
static void sc_close_replug(void)
{
    struct usb u;
    pthread_t t;
    CHECK(open_configured(&u) == 0);
    read_pending(&u);
    fk_set_abort(FKA_LATE, EOK, 300);
    pthread_create(&t, 0, plug_thread, 0);
    usb_close(&u);
    pthread_join(t, 0);
    CHECK(usb_gone() == 1);
    check_closed();
}

/* SIGTERM, several stop requests in a row */
static void sc_main_sigterm_repeated(void)
{
    int rc;
    long long t;
    fake_configured(0);
    g_mux_pending = 1;
    t = run_main_n(2500, 4, &rc);
    printf("    4 x SIGTERM in 60 ms in a session: %lld ms to exit\n", t);
    CHECK(t < 1500);
    check_closed();
}

/* SIGTERM while usb_open waits for the iPhone to come again after the CarPlay request (it never does) */
static void sc_main_sigterm_carplay_wait(void)
{
    usbd_device_instance_t r0 = mk(2, 0, 2, 1);
    int rc;
    long long t;
    fk_reset();
    fk_set_round(0, &r0, 1);
    fk_set_carplay_on(0);
    t = run_main(1500, &rc);
    printf("    SIGTERM while waiting for the CarPlay configuration: %lld ms to exit\n", t);
    CHECK(rc == 1);
    CHECK(t < 1500);
    CHECK(fk_disconnects() == 1);
}

struct scen {
    const char* name;
    void (*fn)(void);
    int only_long;
};

static const struct scen g_scen[] = {
    {"cfg: select reports configuration 1 only, reconnect finds 6", sc_cfg_reconnect, 0},
    {"cfg: removal of the old configuration is not an unplug", sc_unplug, 0},
    {"close: three pending reads aborted before the disconnect", sc_close_pending, 0},
    {"close: aborts completing late", sc_close_slow, 0},
    {"close: reader submits while usb_close runs", sc_close_vs_submit, 0},
    {"close: three readers running while usb_close runs", sc_close_readers, 0},
    {"close: the NCM sender writing while usb_close runs and after it", sc_close_vs_ncm_sender, 0},
    {"close: the NCM sender in a write the stack never completes", sc_close_vs_ncm_sender_stalled, 0},
    {"xfer: failed abort of a write, later completion", sc_out_abort_failed, 0},
    {"main: AirPlay start fails after the readers started", sc_main_airplay_fails, 0},
    {"main: SIGTERM while waiting for an iPhone", sc_main_no_iphone, 0},
    {"main: SIGTERM in a session", sc_main_sigterm_session, 0},
    {"main: SIGTERM while waiting for the multiplexor interface", sc_main_sigterm_mux_wait, 0},
    {"main: SIGTERM during the NCM class requests", sc_main_sigterm_params, 0},
    {"main: SIGTERM with aborts completing late", sc_main_sigterm_slow, 0},
    {"close: five pending pipes completing late", sc_close_five_late, 0},
    {"close: called twice", sc_close_twice, 0},
    {"close: removal and insertion while waiting", sc_close_replug, 0},
    {"main: repeated SIGTERM", sc_main_sigterm_repeated, 0},
    {"main: SIGTERM while waiting for the CarPlay configuration", sc_main_sigterm_carplay_wait, 0},
};

#define NSCEN (sizeof(g_scen) / sizeof(g_scen[0]))

static int child(const struct scen* s, int fd)
{
    int res[2];
    g_scenario = s->name;
    alarm(90);
    s->fn();
    res[0] = g_pass;
    res[1] = g_fail;
    if (write(fd, res, sizeof(res)) != (ssize_t)sizeof(res))
        _exit(99);
    _exit(0);
}

int main(void)
{
    pid_t pid[NSCEN];
    int fds[NSCEN][2];
    unsigned i, skipped = 0, passed = 0, failed = 0;
    const int serial = getenv("USB_LIFECYCLE_SERIAL") != 0;
    const int lng = getenv("USB_LIFECYCLE_LONG") != 0;
    const char* only = getenv("USB_LIFECYCLE_ONLY");   /* run the scenarios whose name contains this */
    g_verbose = getenv("USB_LIFECYCLE_VERBOSE") != 0;
    setvbuf(stdout, 0, _IOLBF, 0);
    for (i = 0; i < NSCEN; ++i)
        pid[i] = 0;
    for (i = 0; i < NSCEN; ++i) {
        if (only && !strstr(g_scen[i].name, only))
            continue;
        if (g_scen[i].only_long && !lng) {
            ++skipped;
            printf("SKIP  %s\n", g_scen[i].name);
            continue;
        }
        if (pipe(fds[i]))
            return 2;
        fflush(stdout);
        pid[i] = fork();
        if (pid[i] == 0) {
            close(fds[i][0]);
            return child(&g_scen[i], fds[i][1]);
        }
        close(fds[i][1]);
        if (serial) {
            int st;
            waitpid(pid[i], &st, 0);
            pid[i] = -pid[i];
            fds[i][1] = st;
        }
    }
    for (i = 0; i < NSCEN; ++i) {
        int res[2] = {0, 0}, st = 0, ok;
        if (!pid[i])
            continue;
        if (pid[i] > 0)
            waitpid(pid[i], &st, 0);
        else
            st = fds[i][1];
        ok = read(fds[i][0], res, sizeof(res)) == (ssize_t)sizeof(res) && WIFEXITED(st) && WEXITSTATUS(st) == 0;
        passed += (unsigned)res[0];
        failed += (unsigned)res[1];
        if (!ok) {
            ++failed;
            printf("FAIL  %s: ended abnormally (status 0x%x)\n", g_scen[i].name, (unsigned)st);
        } else
            printf("%s %s (%d checks)\n", res[1] ? "FAIL " : "ok   ", g_scen[i].name, res[0] + res[1]);
    }
    printf("%u passed, %u failed, %u skipped\n", passed, failed, skipped);
    return failed ? 1 : 0;
}

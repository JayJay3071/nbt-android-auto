/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors */
/* test-only; never part of a build for the car. Scriptable host stand-in for the QNX usbdi calls of cp_usb.c; used by
 * test_usb_host.c (the test declares the fk_* API and the FK_* modes itself; keep the FK_* values in sync).
 *
 * Models: the instances the stack reports (insertion/removal callbacks, called synchronously on the calling thread:
 * from usbd_connect, usbd_select_config and the CarPlay vendor request); the descriptors of configuration 2, and of
 * configuration 6 once the vendor request 0x52 was answered; the NCM class requests; transfers that complete at once
 * or stay pending until usbd_abort_pipe (or until the test redelivers their completion); call counters.
 * Not modelled: io-usb, timers, the EHCI controller, the cable, real timing. Status values are host placeholders.
 */
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/usbdi.h>
#include <unistd.h>

enum { FK_OK, FK_NEVER, FK_ERR };   /* same values as in test_usb_host.c */
enum { FKA_NOW, FKA_LATE, FKA_NEVER };   /* abort: the transfer ends at once / after a delay / not at all */

#define FK_ROUNDS 4
#define FK_SELS 4
#define FK_LIST 8
#define FK_ABORTED 0x0a000000u    /* placeholder: status of an aborted transfer */
#define FK_ERR_DEFAULT 0x02000005u /* placeholder: a failed read */

#define NODE_IF 1
#define KIND_VENDOR 1
#define KIND_BULK 2
#define KIND_INTR 3

struct usbd_connection {
    int round;
    int dead;
    usbd_funcs_t* funcs;
};

struct usbd_device {
    usbd_device_instance_t inst;
};

struct usbd_pipe {
    unsigned char addr;
    int control;
    unsigned io, aborts;
    struct usbd_urb* pend;
};

struct usbd_urb {
    unsigned flags, req;
    int kind;
    void* buf;
    _Uint32t len, status, actual;
    int pending;
    void (*cb)(struct usbd_urb*, struct usbd_pipe*, void*);
    void* arg;
    struct usbd_pipe* pipe;
};

struct usbd_desc_node {
    int kind;
    unsigned cfg, ifc, alt;
};

/* ---- descriptor fixture: iPhone-like; configuration 6 = the CarPlay configuration ---- */

struct fk_if {
    unsigned cfg, ifc, alt;
    unsigned char cls, sub, proto, neps;
    unsigned char attr[2], addr[2];
    usbd_descriptors_t desc;
    usbd_descriptors_t ep[2];
};

static struct fk_if fk_ifs[] = {
    {2, 0, 0, 0xff, 0x00, 0x00, 0, {0, 0}, {0, 0}, {0}, {{0}}},
    {2, 1, 0, 0xff, 0x00, 0x00, 0, {0, 0}, {0, 0}, {0}, {{0}}},
    {2, 2, 0, 0xff, 0x00, 0x00, 0, {0, 0}, {0, 0}, {0}, {{0}}},
    {6, 0, 0, 0x06, 0x01, 0x01, 0, {0, 0}, {0, 0}, {0}, {{0}}}, /* PTP */
    {6, 1, 0, 0xff, 0xfe, 0x02, 2, {2, 2}, {0x82, 0x02}, {0}, {{0}}}, /* multiplexor: bulk IN, OUT */
    {6, 2, 0, 0xff, 0xff, 0x00, 0, {0, 0}, {0, 0}, {0}, {{0}}},       /* Apple Mobile Device */
    {6, 3, 0, 0x02, 0x0d, 0x00, 1, {3, 0}, {0x83, 0}, {0}, {{0}}},    /* NCM control: interrupt IN */
    {6, 4, 0, 0x0a, 0x00, 0x00, 0, {0, 0}, {0, 0}, {0}, {{0}}},       /* NCM data, alternate 0 */
    {6, 4, 1, 0x0a, 0x00, 0x00, 2, {2, 2}, {0x81, 0x01}, {0}, {{0}}}, /* NCM data, alternate 1: bulk IN, OUT */
    {1, 0, 0, 0x08, 0x06, 0x50, 0, {0, 0}, {0, 0}, {0}, {{0}}},
};

static usbd_descriptors_t fk_devdesc;
static usbd_descriptors_t fk_cfgdesc;
/* CDC Ethernet functional descriptor: iMACAddress = string 4 */
static unsigned char fk_cdc[13] = {13, 0x24, 0x0f, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static int fk_inited;

/* per endpoint address: its own abort behaviour (overrides fk_set_abort for that pipe) */
static struct {
    int set, mode, rc;
    unsigned ms;
} fk_pa[256];

static void fk_init(void)
{
    unsigned i, j;
    if (fk_inited)
        return;
    fk_inited = 1;
    fk_devdesc.bLength = 18;
    fk_devdesc.bDescriptorType = USB_DESC_DEVICE;
    fk_cfgdesc.bLength = 9;
    fk_cfgdesc.bDescriptorType = 2;
    for (i = 0; i < sizeof(fk_ifs) / sizeof(fk_ifs[0]); ++i) {
        struct fk_if* f = &fk_ifs[i];
        f->desc.bLength = 9;
        f->desc.bDescriptorType = 4;
        f->desc.bInterfaceClass = f->cls;
        f->desc.bInterfaceSubClass = f->sub;
        f->desc.bInterfaceProtocol = f->proto;
        for (j = 0; j < 2; ++j) {
            f->ep[j].bLength = 7;
            f->ep[j].bDescriptorType = USB_DESC_ENDPOINT;
            f->ep[j].endpoint.bmAttributes = f->attr[j];
            f->ep[j].endpoint.bEndpointAddress = f->addr[j];
        }
    }
}

static int fk_find(unsigned cfg, unsigned ifc, unsigned alt)
{
    unsigned i;
    for (i = 0; i < sizeof(fk_ifs) / sizeof(fk_ifs[0]); ++i)
        if (fk_ifs[i].cfg == cfg && fk_ifs[i].ifc == ifc && fk_ifs[i].alt == alt)
            return (int)i;
    return -1;
}

/* ---- scripted state ---- */

static usbd_device_instance_t fk_round[FK_ROUNDS][FK_LIST];
static unsigned fk_round_n[FK_ROUNDS];
static usbd_device_instance_t fk_sel[FK_SELS][FK_LIST];
static unsigned fk_sel_n[FK_SELS];
static usbd_device_instance_t fk_post[FK_LIST];
static unsigned fk_post_n;
static int fk_carplay_on;
static int fk_mode[2];             /* [0] OUT, [1] IN */
static _Uint32t fk_err_status;
static unsigned char fk_payload[512];
static unsigned fk_payload_n;
static int fk_remove_on_select;
static int fk_stale_round = -1;    /* before this connection's own instances: one from the previous connection */
static usbd_device_instance_t fk_stale_inst;
static int fk_abort_mode, fk_abort_rc;
static unsigned fk_abort_delay_ms, fk_sync_delay_ms, fk_round_delay_ms;
static unsigned fk_pend_now, fk_pend_at_disc, fk_io_after_disc, fk_abort_after_disc;
static struct usbd_pipe* fk_pipes[64];
static unsigned fk_npipes;
static usbd_device_instance_t fk_att[32];
static unsigned fk_natt;
static unsigned char fk_hook_addr;
static void (*fk_hook)(void*);
static void* fk_hook_arg;
static struct usbd_connection* fk_prev_conn;
static pthread_mutex_t fk_m = PTHREAD_MUTEX_INITIALIZER;   /* all of the above and below; never held in a callback */

static unsigned n_connect, n_disconnect, n_abort, n_sync, n_async, n_selects;
static int fk_opened_addr[256];
static struct usbd_connection* fk_conn;   /* the current connection */
static struct usbd_device* fk_dev;        /* the last attached device */
static struct usbd_desc_node fk_nodes[64];
static unsigned fk_node_i;

static struct usbd_desc_node* fk_node(int kind, unsigned cfg, unsigned ifc, unsigned alt)
{
    struct usbd_desc_node* n = &fk_nodes[fk_node_i++ % 64];
    n->kind = kind;
    n->cfg = cfg;
    n->ifc = ifc;
    n->alt = alt;
    return n;
}

static int fk_cfg_exists(unsigned cfg)
{
    return cfg == 1 || cfg == 2 || (cfg == 6 && fk_carplay_on);
}

/* the instances of a list are reported through the insertion callback, on the calling thread. force: also through a
 * connection that is over (a stack that reports late) */
static void deliver_via(struct usbd_connection* c, const usbd_device_instance_t* list, unsigned n, int force)
{
    unsigned i;
    usbd_funcs_t* f;
    int dead;
    if (!c)
        return;
    pthread_mutex_lock(&fk_m);
    f = c->funcs;
    dead = c->dead;
    pthread_mutex_unlock(&fk_m);
    if ((dead && !force) || !f || !f->insertion)
        return;
    for (i = 0; i < n; ++i) {
        usbd_device_instance_t inst = list[i];
        f->insertion(c, &inst);
    }
}

static void deliver(struct usbd_connection* c, const usbd_device_instance_t* list, unsigned n)
{
    deliver_via(c, list, n, 0);
}

static void deliver_removal(const usbd_device_instance_t* inst)
{
    usbd_device_instance_t copy;
    struct usbd_connection* c;
    usbd_funcs_t* f;
    int dead;
    pthread_mutex_lock(&fk_m);
    c = fk_conn;
    f = c ? c->funcs : 0;
    dead = c ? c->dead : 1;
    pthread_mutex_unlock(&fk_m);
    if (dead || !f || !f->removal)
        return;
    copy = *inst;
    f->removal(c, &copy);
}

struct lateround {
    struct usbd_connection *c, *prev;
    int r;
};

static void* late_round(void* arg)
{
    struct lateround* l = (struct lateround*)arg;
    usleep(fk_round_delay_ms * 1000);
    if (fk_stale_round == l->r && l->prev) {
        usbd_device_instance_t st = fk_stale_inst;
        deliver_via(l->prev, &st, 1, 1);
    }
    if (l->r < FK_ROUNDS)
        deliver(l->c, fk_round[l->r], fk_round_n[l->r]);
    free(l);
    return 0;
}

/* ---- usbdi entry points ---- */

int usbd_connect(usbd_connect_parm_t* parm, struct usbd_connection** out)
{
    struct usbd_connection* c = calloc(1, sizeof(*c));
    const int r = (int)n_connect;
    if (!c)
        return ENOMEM;
    fk_init();
    pthread_mutex_lock(&fk_m);
    ++n_connect;
    c->round = r;
    c->funcs = parm ? parm->funcs : 0;
    fk_prev_conn = fk_conn;
    fk_conn = c;
    pthread_mutex_unlock(&fk_m);
    *out = c;
    if (fk_round_delay_ms && r > 0) {   /* the stack reports after usbd_connect has returned */
        struct lateround* l = (struct lateround*)malloc(sizeof(*l));
        pthread_t t;
        if (l) {
            l->c = c;
            l->prev = fk_prev_conn;
            l->r = r;
            if (pthread_create(&t, 0, late_round, l))
                free(l);
            else
                pthread_detach(t);
        }
        return EOK;
    }
    if (fk_stale_round == r && fk_prev_conn) {
        usbd_device_instance_t st = fk_stale_inst;
        deliver_via(fk_prev_conn, &st, 1, 1);
    }
    if (r < FK_ROUNDS)
        deliver(c, fk_round[r], fk_round_n[r]);
    return EOK;
}

int usbd_disconnect(struct usbd_connection* conn)
{
    pthread_mutex_lock(&fk_m);
    ++n_disconnect;
    if (conn)
        conn->dead = 1;
    fk_pend_at_disc += fk_pend_now;
    pthread_mutex_unlock(&fk_m);
    return EOK;
}

int usbd_attach(struct usbd_connection* conn, usbd_device_instance_t* inst, size_t flags, struct usbd_device** out)
{
    struct usbd_device* d;
    (void)conn;
    (void)flags;
    d = calloc(1, sizeof(*d));
    if (!d)
        return ENOMEM;
    d->inst = *inst;
    pthread_mutex_lock(&fk_m);
    fk_dev = d;
    if (fk_natt < sizeof(fk_att) / sizeof(fk_att[0]))
        fk_att[fk_natt++] = *inst;
    pthread_mutex_unlock(&fk_m);
    *out = d;
    return EOK;
}

int usbd_detach(struct usbd_device* dev)
{
    (void)dev;
    return EOK;
}

usbd_descriptors_t* usbd_parse_descriptors(struct usbd_device* dev, struct usbd_desc_node* node, uint8_t type,
                                           uint8_t index, struct usbd_desc_node** out)
{
    int i;
    (void)dev;
    fk_init();
    if (type == USB_DESC_DEVICE) {
        if (index)
            return 0;
        *out = fk_node(0, 0, 0, 0);
        return &fk_devdesc;
    }
    if (!node || node->kind != NODE_IF)
        return 0;
    if (type == USB_DESC_ENDPOINT) {
        i = fk_find(node->cfg, node->ifc, node->alt);
        if (i < 0 || index >= fk_ifs[i].neps)
            return 0;
        *out = node;
        return &fk_ifs[i].ep[index];
    }
    if (type == 0x24) {   /* CDC functional descriptor: only NCM control of configuration 6 has one */
        if (index || node->cfg != 6 || node->ifc != 3)
            return 0;
        *out = node;
        return (usbd_descriptors_t*)(void*)fk_cdc;
    }
    return 0;
}

usbd_descriptors_t* usbd_configuration_descriptor(struct usbd_device* dev, uint8_t cfg, struct usbd_desc_node** out)
{
    (void)dev;
    fk_init();
    if (!fk_cfg_exists(cfg))
        return 0;
    *out = fk_node(0, cfg, 0, 0);
    return &fk_cfgdesc;
}

usbd_interface_descriptor_t* usbd_interface_descriptor(struct usbd_device* dev, uint8_t cfg, uint8_t ifc, uint8_t alt,
                                                       struct usbd_desc_node** out)
{
    int i;
    (void)dev;
    fk_init();
    if (!fk_cfg_exists(cfg))
        return 0;
    i = fk_find(cfg, ifc, alt);
    if (i < 0)
        return 0;
    *out = fk_node(NODE_IF, cfg, ifc, alt);
    return &fk_ifs[i].desc;
}

const char* usbd_string(struct usbd_device* dev, uint8_t index, uint16_t lang)
{
    (void)dev;
    (void)lang;
    if (index == 4)
        return "02aabbccddee";   /* the NCM function's MAC address */
    return 0;
}

int usbd_open_pipe(struct usbd_device* dev, usbd_descriptors_t* d, struct usbd_pipe** out)
{
    struct usbd_pipe* p;
    (void)dev;
    p = calloc(1, sizeof(*p));
    if (!p)
        return ENOMEM;
    p->addr = d->endpoint.bEndpointAddress;
    p->control = d->bDescriptorType == USB_DESC_DEVICE;
    pthread_mutex_lock(&fk_m);
    if (!p->control) {
        fk_opened_addr[p->addr] = 1;
        if (fk_npipes < sizeof(fk_pipes) / sizeof(fk_pipes[0]))
            fk_pipes[fk_npipes++] = p;
    }
    pthread_mutex_unlock(&fk_m);
    *out = p;
    return EOK;
}

int usbd_close_pipe(struct usbd_pipe* pipe)
{
    (void)pipe;   /* not freed: the test may still hold it */
    return EOK;
}

/* the transfer ends; the callback runs without fk_m, as the stack's own thread would call it */
static void complete(struct usbd_urb* u, _Uint32t status, _Uint32t actual)
{
    struct usbd_pipe* p = u->pipe;
    pthread_mutex_lock(&fk_m);
    u->status = status;
    u->actual = actual;
    if (u->pending && fk_pend_now)
        --fk_pend_now;
    u->pending = 0;
    if (p && p->pend == u)
        p->pend = 0;
    pthread_mutex_unlock(&fk_m);
    if (u->cb)
        u->cb(u, p, u->arg);
}

struct late {
    struct usbd_urb* u;
    struct usbd_pipe* p;
    unsigned ms;
};

static void* late_abort(void* arg)
{
    struct late* l = (struct late*)arg;
    int still;
    usleep(l->ms * 1000);
    pthread_mutex_lock(&fk_m);
    still = l->p->pend == l->u;
    pthread_mutex_unlock(&fk_m);
    if (still)
        complete(l->u, FK_ABORTED, 0);
    free(l);
    return 0;
}

int usbd_abort_pipe(struct usbd_pipe* pipe)
{
    struct usbd_urb* pend;
    int mode, rc;
    unsigned ms;
    pthread_mutex_lock(&fk_m);
    ++n_abort;
    ++pipe->aborts;
    if (fk_conn && fk_conn->dead)
        ++fk_abort_after_disc;
    pend = pipe->pend;
    mode = fk_abort_mode;
    rc = fk_abort_rc;
    ms = fk_abort_delay_ms;
    if (fk_pa[pipe->addr].set) {
        mode = fk_pa[pipe->addr].mode;
        rc = fk_pa[pipe->addr].rc;
        ms = fk_pa[pipe->addr].ms;
    }
    pthread_mutex_unlock(&fk_m);
    if (pend && mode == FKA_NOW)
        complete(pend, FK_ABORTED, 0);
    else if (pend && mode == FKA_LATE) {
        struct late* l = (struct late*)malloc(sizeof(*l));
        pthread_t t;
        if (l) {
            l->u = pend;
            l->p = pipe;
            l->ms = ms;
            if (pthread_create(&t, 0, late_abort, l))
                free(l);
            else
                pthread_detach(t);
        }
    }
    return rc;
}

struct usbd_urb* usbd_alloc_urb(void* arg)
{
    (void)arg;
    return calloc(1, sizeof(struct usbd_urb));
}

int usbd_free_urb(struct usbd_urb* urb)
{
    if (urb && !urb->pending)
        free(urb);
    return EOK;
}

void* usbd_alloc(size_t size)
{
    return calloc(1, size ? size : 1);
}

int usbd_free(void* p)
{
    free(p);
    return EOK;
}

void usbd_setup_vendor(struct usbd_urb* urb, uint32_t flags, uint16_t request, uint8_t type, uint16_t value,
                       uint16_t index, void* buf, uint32_t len)
{
    (void)type;
    (void)value;
    (void)index;
    urb->kind = KIND_VENDOR;
    urb->flags = flags;
    urb->req = request;
    urb->buf = buf;
    urb->len = len;
}

void usbd_setup_bulk(struct usbd_urb* urb, uint32_t flags, void* buf, uint32_t len)
{
    urb->kind = KIND_BULK;
    urb->flags = flags;
    urb->buf = buf;
    urb->len = len;
}

void usbd_setup_interrupt(struct usbd_urb* urb, uint32_t flags, void* buf, uint32_t len)
{
    urb->kind = KIND_INTR;
    urb->flags = flags;
    urb->buf = buf;
    urb->len = len;
}

/* the synchronous vendor requests cp_usb.c makes (no callback) */
static int fk_sync(struct usbd_urb* u, int* post)
{
    unsigned char* b = (unsigned char*)u->buf;
    static const unsigned char ntb[28] = {
        28, 0,                  /* wLength */
        0x03, 0x00,             /* NTB16 and NTB32 */
        0x00, 0x40, 0x00, 0x00, /* dwNtbInMaxSize 16384 */
        0x04, 0x00,             /* in divisor */
        0x00, 0x00,             /* in remainder */
        0x04, 0x00,             /* in alignment */
        0x00, 0x00,             /* reserved */
        0x00, 0x40, 0x00, 0x00, /* dwNtbOutMaxSize 16384 */
        0x04, 0x00,             /* out divisor */
        0x00, 0x00,             /* out remainder */
        0x04, 0x00,             /* out alignment */
        0x01, 0x00              /* datagrams */
    };
    u->status = 0;
    if (u->kind != KIND_VENDOR)
        return EIO;
    switch (u->req) {
    case 0x52:   /* CarPlay request: the iPhone re-connects with configuration 6 */
        if (!fk_carplay_on) {
            fk_carplay_on = 1;
            *post = 1;
        }
        if (u->len && b)
            b[0] = 0;
        u->actual = u->len;
        break;
    case 0x80: {   /* GET_NTB_PARAMETERS */
        const unsigned k = u->len < 28 ? u->len : 28;
        memcpy(b, ntb, k);
        u->actual = k;
        break;
    }
    default:     /* SET_NTB_FORMAT, SET_NTB_INPUT_SIZE: accepted */
        u->actual = u->len;
        break;
    }
    return EOK;
}

int usbd_io(struct usbd_urb* urb, struct usbd_pipe* pipe, void (*cb)(struct usbd_urb*, struct usbd_pipe*, void*),
            void* arg, uint32_t timeout)
{
    int in, mode, rc, post = 0;
    unsigned delay;
    void (*hook)(void*) = 0;
    void* harg = 0;
    (void)timeout;
    pthread_mutex_lock(&fk_m);
    urb->pipe = pipe;
    ++pipe->io;
    if (!cb) {
        ++n_sync;
        delay = fk_sync_delay_ms;
        pthread_mutex_unlock(&fk_m);
        if (delay)
            usleep(delay * 1000);
        pthread_mutex_lock(&fk_m);
        rc = fk_sync(urb, &post);
        pthread_mutex_unlock(&fk_m);
        if (post)
            deliver(fk_conn, fk_post, fk_post_n);
        return rc;
    }
    ++n_async;
    urb->cb = cb;
    urb->arg = arg;
    in = (urb->flags & URB_DIR_IN) != 0;
    mode = fk_mode[in];
    if (fk_hook && fk_hook_addr == pipe->addr) {
        hook = fk_hook;
        harg = fk_hook_arg;
        fk_hook = 0;
    }
    pthread_mutex_unlock(&fk_m);
    if (hook)
        hook(harg);   /* a test's interleaving: runs between the caller's checks and the transfer being with the stack */
    if (mode == FK_NEVER) {   /* stays with the stack until aborted or redelivered */
        pthread_mutex_lock(&fk_m);
        urb->pending = 1;
        pipe->pend = urb;
        ++fk_pend_now;
        if (fk_conn && fk_conn->dead)   /* a transfer handed to the stack after the connection ended */
            ++fk_io_after_disc;
        pthread_mutex_unlock(&fk_m);
        return EOK;
    }
    if (mode == FK_ERR) {
        complete(urb, fk_err_status, 0);
        return EOK;
    }
    if (in) {
        const unsigned k = urb->len < fk_payload_n ? urb->len : fk_payload_n;
        if (k)
            memcpy(urb->buf, fk_payload, k);
        complete(urb, 0, k);
    } else
        complete(urb, 0, urb->len);
    return EOK;
}

int usbd_urb_status(struct usbd_urb* urb, _Uint32t* status, _Uint32t* actual)
{
    if (status)
        *status = urb->status;
    if (actual)
        *actual = urb->actual;
    return EOK;
}

int usbd_select_config(struct usbd_device* dev, uint8_t cfg)
{
    unsigned idx;
    (void)dev;
    (void)cfg;
    pthread_mutex_lock(&fk_m);
    idx = n_selects++;
    pthread_mutex_unlock(&fk_m);
    if (fk_remove_on_select && fk_dev)
        deliver_removal(&fk_dev->inst);
    if (idx < FK_SELS)
        deliver(fk_conn, fk_sel[idx], fk_sel_n[idx]);
    return EOK;
}

int usbd_select_interface(struct usbd_device* dev, uint8_t ifc, uint8_t alt)
{
    (void)dev;
    (void)ifc;
    (void)alt;
    return EOK;
}

/* ---- test API (declared in test_usb_host.c) ---- */

void fk_reset(void)
{
    fk_init();
    memset(fk_round, 0, sizeof(fk_round));
    memset(fk_round_n, 0, sizeof(fk_round_n));
    memset(fk_sel, 0, sizeof(fk_sel));
    memset(fk_sel_n, 0, sizeof(fk_sel_n));
    memset(fk_post, 0, sizeof(fk_post));
    fk_post_n = 0;
    fk_carplay_on = 0;
    fk_mode[0] = fk_mode[1] = FK_OK;
    fk_err_status = FK_ERR_DEFAULT;
    fk_payload_n = 0;
    fk_remove_on_select = 0;
    n_connect = n_disconnect = n_abort = n_sync = n_async = n_selects = 0;
    memset(fk_opened_addr, 0, sizeof(fk_opened_addr));
    fk_conn = 0;
    fk_dev = 0;
    fk_node_i = 0;
    fk_stale_round = -1;
    memset(fk_pa, 0, sizeof(fk_pa));
    fk_abort_mode = FKA_NOW;
    fk_abort_rc = EOK;
    fk_abort_delay_ms = fk_sync_delay_ms = fk_round_delay_ms = 0;
    fk_pend_now = fk_pend_at_disc = fk_io_after_disc = fk_abort_after_disc = 0;
    fk_npipes = fk_natt = 0;
    fk_hook = 0;
    fk_prev_conn = 0;
}

void fk_set_round(unsigned round, const usbd_device_instance_t* insts, unsigned n)
{
    if (round < FK_ROUNDS && n <= FK_LIST) {
        memcpy(fk_round[round], insts, n * sizeof(*insts));
        fk_round_n[round] = n;
    }
}

void fk_set_select(unsigned index, const usbd_device_instance_t* insts, unsigned n)
{
    if (index < FK_SELS && n <= FK_LIST) {
        memcpy(fk_sel[index], insts, n * sizeof(*insts));
        fk_sel_n[index] = n;
    }
}

void fk_set_post_carplay(const usbd_device_instance_t* insts, unsigned n)
{
    if (n <= FK_LIST) {
        memcpy(fk_post, insts, n * sizeof(*insts));
        fk_post_n = n;
    }
}

void fk_set_mode(int in, int mode)
{
    fk_mode[in ? 1 : 0] = mode;
}

void fk_set_error_status(unsigned status)
{
    fk_err_status = status;
}

void fk_set_payload(const unsigned char* p, unsigned n)
{
    if (n > sizeof(fk_payload))
        n = sizeof(fk_payload);
    memcpy(fk_payload, p, n);
    fk_payload_n = n;
}

void fk_set_remove_on_select(int on)
{
    fk_remove_on_select = on;
}

unsigned fk_connects(void)
{
    unsigned v;
    pthread_mutex_lock(&fk_m);
    v = n_connect;
    pthread_mutex_unlock(&fk_m);
    return v;
}

unsigned fk_disconnects(void)
{
    unsigned v;
    pthread_mutex_lock(&fk_m);
    v = n_disconnect;
    pthread_mutex_unlock(&fk_m);
    return v;
}

unsigned fk_aborts(void)
{
    unsigned v;
    pthread_mutex_lock(&fk_m);
    v = n_abort;
    pthread_mutex_unlock(&fk_m);
    return v;
}

int fk_opened(unsigned char addr)
{
    return fk_opened_addr[addr];
}

unsigned fk_pipe_io(struct usbd_pipe* p)
{
    return p->io;
}

unsigned fk_pipe_aborts(struct usbd_pipe* p)
{
    return p->aborts;
}

struct usbd_pipe* fk_make_pipe(unsigned char addr)
{
    struct usbd_pipe* p = calloc(1, sizeof(*p));
    if (p) {
        p->addr = addr;
        fk_opened_addr[addr] = 1;
        if (fk_npipes < sizeof(fk_pipes) / sizeof(fk_pipes[0]))
            fk_pipes[fk_npipes++] = p;
    }
    return p;
}

/* a completion the stack delivers after the transfer was ended (late): the same callback again */
void fk_redeliver(struct usbd_urb* u)
{
    if (u && u->cb)
        u->cb(u, u->pipe, u->arg);
}

/* ---- more test API (declared in test_usb_lifecycle.c) ---- */

void fk_set_carplay_on(int on)
{
    fk_carplay_on = on;
}

void fk_set_abort(int mode, int rc, unsigned delay_ms)
{
    pthread_mutex_lock(&fk_m);
    fk_abort_mode = mode;
    fk_abort_rc = rc;
    fk_abort_delay_ms = delay_ms;
    pthread_mutex_unlock(&fk_m);
}

void fk_set_sync_delay(unsigned ms)
{
    fk_sync_delay_ms = ms;
}

/* before round r's own instances, `inst` is reported once more through the connection that was disconnected */
void fk_set_stale_before_round(unsigned round, const usbd_device_instance_t* inst)
{
    fk_stale_round = (int)round;
    fk_stale_inst = *inst;
}

/* the stack reports a removal / a late insertion now (current connection) */
void fk_remove_instance(const usbd_device_instance_t* inst)
{
    deliver_removal(inst);
}

void fk_insert_instance(const usbd_device_instance_t* inst)
{
    deliver(fk_conn, inst, 1);
}

/* one-shot: when the next transfer is submitted on the pipe with this endpoint address, fn runs first */
void fk_set_io_hook(unsigned char addr, void (*fn)(void*), void* arg)
{
    pthread_mutex_lock(&fk_m);
    fk_hook_addr = addr;
    fk_hook = fn;
    fk_hook_arg = arg;
    pthread_mutex_unlock(&fk_m);
}

unsigned fk_pending_now(void)
{
    unsigned n;
    pthread_mutex_lock(&fk_m);
    n = fk_pend_now;
    pthread_mutex_unlock(&fk_m);
    return n;
}

unsigned fk_pending_at_disconnect(void)
{
    return fk_pend_at_disc;
}

unsigned fk_io_after_disconnect(void)
{
    return fk_io_after_disc;
}

unsigned fk_abort_after_disconnect(void)
{
    return fk_abort_after_disc;
}

unsigned fk_attach_count(void)
{
    return fk_natt;
}

usbd_device_instance_t fk_attach_get(unsigned i)
{
    return fk_att[i % 32];
}

/* abort behaviour of one pipe (endpoint address): FKA_NOW / FKA_LATE (delay_ms) / FKA_NEVER, and what usbd_abort_pipe returns */
void fk_set_pipe_abort(unsigned char addr, int mode, int rc, unsigned delay_ms)
{
    pthread_mutex_lock(&fk_m);
    fk_pa[addr].set = 1;
    fk_pa[addr].mode = mode;
    fk_pa[addr].rc = rc;
    fk_pa[addr].ms = delay_ms;
    pthread_mutex_unlock(&fk_m);
}

/* the stack ends the transfer of one pipe (late) */
void fk_complete_pipe(unsigned char addr, unsigned status, unsigned actual)
{
    unsigned i;
    for (i = 0; i < fk_npipes; ++i) {
        struct usbd_urb* u;
        pthread_mutex_lock(&fk_m);
        u = fk_pipes[i]->addr == addr ? fk_pipes[i]->pend : 0;
        pthread_mutex_unlock(&fk_m);
        if (u)
            complete(u, status, actual);
    }
}

/* the stack ends every transfer it still holds (late, after an abort that did not do it) */
void fk_complete_all(unsigned status, unsigned actual)
{
    unsigned i;
    for (i = 0; i < fk_npipes; ++i) {
        struct usbd_urb* u;
        pthread_mutex_lock(&fk_m);
        u = fk_pipes[i]->pend;
        pthread_mutex_unlock(&fk_m);
        if (u)
            complete(u, status, actual);
    }
}

/* connections after the first report their instances this many ms after usbd_connect returned */
void fk_set_round_delay(unsigned ms)
{
    fk_round_delay_ms = ms;
}

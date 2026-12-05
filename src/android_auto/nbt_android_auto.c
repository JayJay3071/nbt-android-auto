/* nbt_android_auto: USB/AOA entry point for the Android Auto session.
 * Bounded: one given bus/device, never a device-wide scan.
 * native_service calls it as --switch-aa <bus> <device> and --capture-video <bus> <device> (the live session, built
 * with -DNBT_AA_CAPTURE, see aa_video_capture.cpp).
 * Control-transfer implementation adapted from NBT-AAD usb_direct.cpp.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)
 * --query sends GET_PROTOCOL only. --switch-aa also sends identity + START once.
 * --version sends one AA version request and reads its response, without TLS.
 * --tls-inspect adds one fresh ClientHello, records the public server flight,
 * then closes. It never completes TLS or sends AUTH_COMPLETE/application data.
 * No SET_AUDIO_MODE, reset, configuration change, driver stop or retry.
 * --reset (2026-11-12) is the one exception: usbd_reset_device() on the given device, the software version of pulling
 * the cable (native_service after a failed attempt). The phone's identity: NBT_PHONE_ID, or the accessory ids when
 * NBT_RESET_AOA=1. usbd_reset_device is looked up at run time, so an io-usb without it only fails the reset.
 * --switch-update sends the NBT Updater identity instead; --update then takes the package from that app (aa_update.c).
 */
#include <sys/usbdi.h>
#include <pthread.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <dlfcn.h>
#include "usb_wait.h"
#include "usb_zlp_policy.h"
#include "usb_transfer_lifecycle.h"
#include "usb_transport_diag.h"
#include "aa_update.h"
#ifdef NBT_AA_CAPTURE
#include "aa_video_capture.h"
#endif
#ifdef NBT_AA_TLS_HANDSHAKE
#include "tls_usb_probe.h"
struct tls_usb_context {
    struct usbd_urb* urb;
    struct usbd_pipe *input, *output;
    unsigned char* dma;
};
#endif

static int window_active(void) {
    static const char* const paths[] = {
        "/opt/mm/bin/aoap-switch", "/fs/sda0/opt/mm/bin/aoap-switch",
        "/opt/mm/bin/devc-serusb-aoap", "/fs/sda0/opt/mm/bin/devc-serusb-aoap"
    };   /* the paths accessory_window always covers (io-fs-media no longer: car 2026-11-12, Bluetooth audio) */
    unsigned i, covered = 0;
    if (geteuid() != 0) return 0;
    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        int fd = open(paths[i], O_RDONLY);
        if (fd >= 0) { close(fd); return 0; }
        if (errno == ENOENT) continue;   /* accessory_window skips paths that do not exist on this NBT */
        if (errno != EACCES) return 0;
        ++covered;
    }
    return covered > 0;
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static usbd_device_instance_t selected;
static unsigned target_bus, target_device, found, gone;
static long long removed_at_ms = -1;
static unsigned target_vendor = 0x22d9, target_product = 0x2764;
static long long monotonic_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != EOK) return -1;
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static const char* capture_session_id(void) {
    const char* id = getenv("NBT_AA_VIDEO_SESSION");
    return id && *id ? id : "none";
}
static void inserted(struct usbd_connection* c, usbd_device_instance_t* d) {
    (void)c;
    if (d->path != target_bus || d->devno != target_device ||
        d->ident.vendor != target_vendor || d->ident.device != target_product || d->iface != 0) return;
    pthread_mutex_lock(&lock);
    if (!found) selected = *d;
    ++found;
    pthread_mutex_unlock(&lock);
}
static void removed(struct usbd_connection* c, usbd_device_instance_t* d) {
    (void)c;
    pthread_mutex_lock(&lock);
    if (found && !gone && d->path == selected.path && d->devno == selected.devno &&
        d->generation == selected.generation) {
        gone = 1;
        removed_at_ms = monotonic_ms();
    }
    pthread_mutex_unlock(&lock);
}
static int removal_selftest(void) {
    usbd_device_instance_t first, replacement;
    memset(&first, 0, sizeof(first));
    first.path = target_bus = 1;
    first.devno = target_device = 3;
    first.ident.vendor = target_vendor;
    first.ident.device = target_product;
    first.generation = 1;
    replacement = first;
    replacement.generation = 2;
    inserted(NULL, &first);
    inserted(NULL, &replacement);
    removed(NULL, &replacement);
    if (found != 2 || gone || removed_at_ms != -1) return 0;
    removed(NULL, &first);
    return gone && removed_at_ms >= 0;
}
static int number(const char* text) {
    char* end; long n;
    if (!*text) return -1;
    for (end = (char*)text; *end; ++end) if (*end < '0' || *end > '9') return -1;
    errno = 0; n = strtol(text, &end, 10);
    return errno || *end || n < 0 || n > 127 ? -1 : (int)n;
}
static int request(struct usbd_urb* urb, struct usbd_pipe* pipe, void* buffer,
                   unsigned request_id, unsigned index, unsigned size, int input,
                   _Uint32t* actual) {
    _Uint32t status = 0;
    int rc;
    usbd_setup_vendor(urb, input ? URB_DIR_IN | URB_SHORT_XFER_OK : size ? URB_DIR_OUT : URB_DIR_NONE,
        request_id, USB_TYPE_VENDOR | USB_RECIPIENT_DEVICE |
        (input ? USB_DIRECTION_HOST : USB_DIRECTION_DEVICE), 0, index, size ? buffer : NULL, size);
    rc = usbd_io(urb, pipe, NULL, NULL, 1000);
    *actual = 0; usbd_urb_status(urb, &status, actual);
    printf("AOA_REQUEST id=%u index=%u result=%d status=%08x bytes=%u\n",
           request_id, index, rc, (unsigned)status, (unsigned)*actual);
    return rc == EOK && (status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP;
}
static int version_response(const unsigned char* b, unsigned n, int verbose) {
    unsigned size, major, minor, status;
    if (n < 12 || b[0] != 0 || b[1] != 3 || b[4] != 0 || b[5] != 2) return 0;
    size = (b[2] << 8) | b[3];
    if (size < 8 || size > n - 4) return 0;
    major = (b[6] << 8) | b[7]; minor = (b[8] << 8) | b[9]; status = (b[10] << 8) | b[11];
    if (verbose) printf("AA_VERSION_RESPONSE major=%u minor=%u status=%u\n", major, minor, status);
    return major == 1 && status == 0;
}
struct completion {
    struct usb_wait wait;
    int rc;
    _Uint32t status, actual;
    void (*observe_callback)(void*, int);
    void* observe_context;
    int input;
};
static void completed(struct usbd_urb* urb, struct usbd_pipe* pipe, void* context) {
    struct completion* c = (struct completion*)context;
    (void)pipe;
    pthread_mutex_lock(&c->wait.mutex);
    c->rc = usbd_urb_status(urb, &c->status, &c->actual);
    if (c->observe_callback)
        c->observe_callback(c->observe_context, c->input);
    usb_wait_done_locked(&c->wait);
    pthread_mutex_unlock(&c->wait.mutex);
}
static int await_completion(struct completion* c, unsigned milliseconds) {
    return usb_wait_await(&c->wait, milliseconds);
}
static int bulk_stopping(void* context) {
    return usb_transfer_is_stopping((struct usb_transfer_lifecycle*)context);
}
static int await_bulk_completion(struct completion* c, unsigned milliseconds,
                                 struct usb_transfer_lifecycle* lifecycle) {
    if (!lifecycle)
        return await_completion(c, milliseconds);
    return usb_wait_await_cancellable(&c->wait, milliseconds, bulk_stopping, lifecycle);
}
struct bulk_submit {
    struct usbd_urb* urb;
    struct usbd_pipe* pipe;
    unsigned char* buffer;
    unsigned size;
    int input;
    unsigned timeout_ms;
    struct completion* completion;
    unsigned* phase;
};
static int submit_bulk(void* context) {
    struct bulk_submit* s = (struct bulk_submit*)context;
    int rc = usbd_setup_bulk(s->urb, s->input ? URB_DIR_IN | URB_SHORT_XFER_OK : URB_DIR_OUT,
                             s->buffer, s->size);
    if (s->phase)
        *s->phase = rc == EOK ? USB_TRANSFER_PHASE_SUBMIT : USB_TRANSFER_PHASE_SETUP;
    if (rc == EOK) {
        rc = usbd_io(s->urb, s->pipe, completed, s->completion, s->timeout_ms);
        if (s->phase && rc == EOK)
            *s->phase = USB_TRANSFER_PHASE_CALLBACK;
    }
    return rc;
}
/* timeout_ms: usbd_io timeout of the transfer; the completion is awaited 1 s longer (2000 everywhere, except the session's
 * bulk IN reads, see capture_transfer) */
static int bulk_transfer_t(struct usbd_urb* urb, struct usbd_pipe* pipe, unsigned char* buffer,
                         unsigned size, int input, _Uint32t* status, _Uint32t* actual,
                         int* completion_rc, unsigned timeout_ms,
                         struct usb_transfer_lifecycle* lifecycle, unsigned* phase,
                         void (*observe_callback)(void*, int), void* observe_context) {
    struct completion c;
    struct bulk_submit submit;
    int rc, waited;
    memset(&c, 0, sizeof(c));
    c.observe_callback = observe_callback;
    c.observe_context = observe_context;
    c.input = input;
    if (phase)
        *phase = USB_TRANSFER_PHASE_INIT;
    rc = usb_wait_init(&c.wait);
    if (rc) {
        *status = 0; *actual = 0; *completion_rc = -1;
        printf("AA_BULK_COMPLETION_INIT_FAILED rc=%d\n", rc);
        return rc;
    }
    submit.urb = urb; submit.pipe = pipe; submit.buffer = buffer; submit.size = size;
    submit.input = input; submit.timeout_ms = timeout_ms; submit.completion = &c; submit.phase = phase;
    rc = lifecycle ? usb_transfer_submit_guarded(lifecycle, input, submit_bulk, &submit) : submit_bulk(&submit);
    if (rc == EOK) waited = await_bulk_completion(&c, timeout_ms + 1000, lifecycle);
    else waited = 0;
    if (rc == EOK && waited != 1) {
        int abort_owned = !lifecycle || usb_transfer_claim_abort(lifecycle, input);
        printf("AA_BULK_WAIT_END session=%s direction=%s cause=%s abort_owned=%d retry=0 uptime_ms=%lld\n",
               capture_session_id(), input ? "IN" : "OUT", waited == -ECANCELED ? "cancelled" :
               waited == 0 ? "callback_timeout" : "wait_error", abort_owned, monotonic_ms());
        if (abort_owned)
            printf("AA_BULK_ABORT direction=%s initiator=wait rc=%d uptime_ms=%lld\n",
                   input ? "IN" : "OUT", usbd_abort_pipe(pipe), monotonic_ms());
        if (await_completion(&c, 1000) != 1) {
            /* Do not free buffers/URBs still referenced by the USB callback. */
            puts("AA_BULK_ABORT_UNCONFIRMED_EXITING_NO_RETRY");
            _exit(6);
        }
        if (waited == -ECANCELED && c.rc != EINTR
#ifdef USBD_STATUS_ABORTED
            && !(c.rc == EOK && (c.status & USBD_URB_STATUS_MASK) == USBD_STATUS_ABORTED)
#endif
           )
            rc = EOK; /* Preserve the callback result for attribution and diagnostics. */
        else
            rc = waited < 0 ? -waited : ETIMEDOUT;
    }
    if (lifecycle && rc != USB_TRANSFER_STOPPED)
        usb_transfer_finished(lifecycle, input);
    if (phase && waited == 1 && c.wait.done)
        *phase = USB_TRANSFER_PHASE_COMPLETE;
    *status = c.status; *actual = c.actual;
    *completion_rc = c.wait.done ? c.rc : -1;
    usb_wait_destroy(&c.wait);
    return rc;
}
static int bulk_transfer(struct usbd_urb* urb, struct usbd_pipe* pipe, unsigned char* buffer,
                         unsigned size, int input, _Uint32t* status, _Uint32t* actual) {
    int completion_rc;
    int rc = bulk_transfer_t(urb, pipe, buffer, size, input, status, actual, &completion_rc, 2000, 0, 0, 0, 0);
    return rc == EOK ? completion_rc : rc;
}
static void* signal_test_completion(void* context) {
    struct completion* c = (struct completion*)context;
    usleep(10000);
    usb_wait_signal(&c->wait);
    return NULL;
}
#ifdef NBT_AA_CAPTURE
struct capture_usb {
    struct usbd_urb* urb[2];
    struct usbd_pipe* pipe[2];
    unsigned char* dma[2];
    unsigned capacity[2];
    unsigned out_max_packet;
    struct usb_transfer_lifecycle lifecycle;
    pthread_mutex_t diagnostics_mutex;
    int clean_shutdown;
    struct usb_transfer_diag diagnostics[2];
    struct usb_transfer_observation observation[2];
};
static void capture_callback_observed(void* context, int input) {
    struct capture_usb* c = (struct capture_usb*)context;
    pthread_mutex_lock(&c->diagnostics_mutex);
    usb_observation_callback(&c->observation[input]);
    pthread_mutex_unlock(&c->diagnostics_mutex);
}
static unsigned removal_snapshot(long long* at_ms) {
    unsigned seen;
    pthread_mutex_lock(&lock);
    seen = gone;
    *at_ms = removed_at_ms;
    pthread_mutex_unlock(&lock);
    return seen;
}
static int capture_transfer(void* context,int input,unsigned char* data,unsigned* size) {
    struct capture_usb* c=(struct capture_usb*)context;
    _Uint32t status=0,actual=0;int rc,completion_rc,interrupted,ok;
    unsigned phase = USB_TRANSFER_PHASE_NONE;
    unsigned requested = *size;
    long long began_ms = monotonic_ms();
    if (input < 0 || input > 1 || !*size || *size > c->capacity[input]) {
        printf("AA_USB_CAPTURE_BAD_REQUEST direction=%d requested=%u\n", input, *size);
        return 0;
    }
    if(!input)memcpy(c->dma[0],data,*size);
    pthread_mutex_lock(&c->diagnostics_mutex);
    usb_observation_begin(&c->observation[input], began_ms);
    pthread_mutex_unlock(&c->diagnostics_mutex);
    /* AASession's wired watchdog exceeds this timeout, the callback/abort grace and the socket handoff bound. */
    rc=bulk_transfer_t(c->urb[input],c->pipe[input],c->dma[input],*size,input,&status,&actual,
                       &completion_rc,input?8000:2000,&c->lifecycle,&phase,capture_callback_observed,c);
    {
        const long long ended_ms = monotonic_ms();
        const unsigned elapsed_ms = began_ms >= 0 && ended_ms >= began_ms ? (unsigned)(ended_ms - began_ms) : 0;
        ok = rc == EOK && completion_rc == EOK &&
             (status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP &&
             actual <= requested && (input || actual == requested);
        pthread_mutex_lock(&c->diagnostics_mutex);
        interrupted = !ok && usb_observation_interrupted(&c->observation[input], c->clean_shutdown,
                                                        rc, USB_TRANSFER_STOPPED, ECANCELED);
        usb_transfer_diag_record(&c->diagnostics[input], ok || interrupted, phase, requested, actual,
                                 elapsed_ms, rc, completion_rc, status);
        if (interrupted)
            c->diagnostics[input].interruptions = usb_diag_saturate_add(c->diagnostics[input].interruptions);
        c->observation[input].in_flight = 0;
        pthread_mutex_unlock(&c->diagnostics_mutex);
    }
    if(!ok){
        const long long failed_at_ms = monotonic_ms();
        long long removal_ms;
        unsigned removal_seen = removal_snapshot(&removal_ms);
        printf("AA_USB_%s_%s session=%s rc=%d status=%08x bytes=%u completion_rc=%d requested=%u "
               "phase=%u submitted=%d callback=%d class=%s actual_valid=%d retry=0 "
               "elapsed_ms=%lld uptime_ms=%lld removal_seen=%u removal_ms=%lld\n",
               input?"IN":"OUT",interrupted?"INTERRUPTED_OUTCOME_UNKNOWN":"FAILED",
               capture_session_id(),rc,(unsigned)status,(unsigned)actual,completion_rc,*size,phase,
               phase >= USB_TRANSFER_PHASE_CALLBACK,completion_rc != -1,
               usb_diag_status_class(completion_rc, status), completion_rc == EOK,
               began_ms >= 0 && failed_at_ms >= began_ms ? failed_at_ms - began_ms : -1,
               failed_at_ms,removal_seen,removal_ms);
        return 0;
    }
    if(input)memcpy(data,c->dma[1],actual);
    else if (usb_out_needs_zlp(actual, c->out_max_packet)) {
        /* A packet-aligned bulk OUT transfer needs a ZLP so the phone's gadget read terminates. */
        _Uint32t zlp_status = 0, zlp_actual = 0;
        int zlp_completion_rc;
        unsigned zlp_phase = USB_TRANSFER_PHASE_NONE;
        pthread_mutex_lock(&c->diagnostics_mutex);
        usb_observation_begin(&c->observation[0], monotonic_ms());
        pthread_mutex_unlock(&c->diagnostics_mutex);
        int zlp_rc = bulk_transfer_t(c->urb[0], c->pipe[0], c->dma[0], 0, 0,
                                     &zlp_status, &zlp_actual, &zlp_completion_rc, 2000, &c->lifecycle, &zlp_phase,
                                     capture_callback_observed, c);
        const int zlp_ok = usb_zlp_succeeded(zlp_rc, zlp_completion_rc, zlp_status,
                                             USBD_URB_STATUS_MASK, USBD_STATUS_CMP, zlp_actual);
        pthread_mutex_lock(&c->diagnostics_mutex);
        interrupted = !zlp_ok && usb_observation_interrupted(&c->observation[0], c->clean_shutdown,
                                                            zlp_rc, USB_TRANSFER_STOPPED, ECANCELED);
        usb_transfer_diag_zlp(&c->diagnostics[0], zlp_ok || interrupted);
        if (interrupted)
            c->diagnostics[0].interruptions = usb_diag_saturate_add(c->diagnostics[0].interruptions);
        c->observation[0].in_flight = 0;
        pthread_mutex_unlock(&c->diagnostics_mutex);
        if (!zlp_ok) {
            const long long failed_at_ms = monotonic_ms();
            long long removal_ms;
            unsigned removal_seen = removal_snapshot(&removal_ms);
            printf("AA_USB_OUT_%s session=%s rc=%d status=%08x bytes=%u completion_rc=%d requested=0 "
                   "phase=%u submitted=%d callback=%d class=%s actual_valid=%d retry=0 "
                   "uptime_ms=%lld removal_seen=%u removal_ms=%lld\n",
                   interrupted ? "INTERRUPTED_OUTCOME_UNKNOWN" : "FAILED",
                   capture_session_id(),zlp_rc, (unsigned)zlp_status, (unsigned)zlp_actual, zlp_completion_rc,
                   zlp_phase,zlp_phase >= USB_TRANSFER_PHASE_CALLBACK,zlp_completion_rc != -1,
                   usb_diag_status_class(zlp_completion_rc, zlp_status), zlp_completion_rc == EOK,
                   failed_at_ms, removal_seen, removal_ms);
            return 0;
        }
    }
    *size=actual;return 1;
}
static void capture_cancel(void* context, int clean_shutdown) {
    struct capture_usb* c = (struct capture_usb*)context;
    unsigned active;
    int rc;
    pthread_mutex_lock(&c->diagnostics_mutex);
    c->clean_shutdown = clean_shutdown;
    if (clean_shutdown) {
        usb_observation_cancel(&c->observation[0]);
        usb_observation_cancel(&c->observation[1]);
    }
    pthread_mutex_unlock(&c->diagnostics_mutex);
    active = usb_transfer_cancel(&c->lifecycle);
    pthread_mutex_lock(&c->diagnostics_mutex);
    if (clean_shutdown && (active & 1))
        usb_observation_cancel(&c->observation[0]);
    if (clean_shutdown && (active & 2))
        usb_observation_cancel(&c->observation[1]);
    pthread_mutex_unlock(&c->diagnostics_mutex);
    if (active & 1) {
        rc = usbd_abort_pipe(c->pipe[0]);
        printf("AA_USB_CANCEL direction=OUT initiator=shutdown rc=%d uptime_ms=%lld\n", rc, monotonic_ms());
        if (rc != EOK) {
            pthread_mutex_lock(&c->diagnostics_mutex);
            c->diagnostics[0].abort_failures = usb_diag_saturate_add(c->diagnostics[0].abort_failures);
            pthread_mutex_unlock(&c->diagnostics_mutex);
        }
    }
    if (active & 2) {
        rc = usbd_abort_pipe(c->pipe[1]);
        printf("AA_USB_CANCEL direction=IN initiator=shutdown rc=%d uptime_ms=%lld\n", rc, monotonic_ms());
        if (rc != EOK) {
            pthread_mutex_lock(&c->diagnostics_mutex);
            c->diagnostics[1].abort_failures = usb_diag_saturate_add(c->diagnostics[1].abort_failures);
            pthread_mutex_unlock(&c->diagnostics_mutex);
        }
    }
}
static void capture_diagnostics(struct capture_usb* c, const char* kind) {
    struct usb_transfer_diag diagnostics[2];
    struct usb_transfer_observation observations[2];
    const long long now = monotonic_ms();
    int i;
    pthread_mutex_lock(&c->diagnostics_mutex);
    memcpy(diagnostics, c->diagnostics, sizeof(diagnostics));
    memcpy(observations, c->observation, sizeof(observations));
    pthread_mutex_unlock(&c->diagnostics_mutex);
    for (i = 0; i < 2; ++i) {
        const struct usb_transfer_diag* d = &diagnostics[i];
        const long long in_flight_ms = observations[i].in_flight && observations[i].started_ms >= 0 &&
                                      now >= observations[i].started_ms ? now - observations[i].started_ms : -1;
        printf("AA_USB_TRANSPORT_%s session=%s direction=%s attempts=%llu bytes_requested=%llu bytes_actual=%llu "
               "failures=%u interruptions=%u abort_failures=%u zlp_attempts=%u zlp_failures=%u max_request=%u max_actual=%u "
               "max_elapsed_ms=%u in_flight_ms=%lld first_phase=%u first_rc=%d first_completion_rc=%d "
               "first_status=%08x first_request=%u first_actual=%u first_elapsed_ms=%u\n",
               kind, capture_session_id(), i ? "IN" : "OUT", d->attempts, d->bytes_requested, d->bytes_actual,
               d->failures, d->interruptions, d->abort_failures, d->zlp_attempts, d->zlp_failures, d->max_request, d->max_actual,
               d->max_elapsed_ms, in_flight_ms, d->first_failure, d->first_io_rc, d->first_completion_rc,
               d->first_status, d->first_request, d->first_actual, d->first_elapsed_ms);
    }
}
static void capture_snapshot(void* context) {
    capture_diagnostics((struct capture_usb*)context, "SNAPSHOT");
}
static int capture_stop_requested(void* context) {
    struct capture_usb* c = (struct capture_usb*)context;
    long long removed_ms;
    (void)c;
    return removal_snapshot(&removed_ms) != 0;
}
#endif
static int completion_selftest(void) {
    struct completion c;
    pthread_t thread;
    int ok;
    memset(&c, 0, sizeof(c));
    if (usb_wait_init(&c.wait)) return 0;
    ok = !await_completion(&c, 5);
    if (pthread_create(&thread, NULL, signal_test_completion, &c) != 0) {
        usb_wait_destroy(&c.wait);
        return 0;
    }
    ok = await_completion(&c, 1000) == 1 && ok;
    pthread_join(thread, NULL);
    ok = await_completion(&c, 5) == 1 && ok; /* Completion arrived before waiting. */
    usb_wait_destroy(&c.wait);
    return ok;
}
#ifdef NBT_AA_TLS_HANDSHAKE
static int tls_transfer(void* context, int input, unsigned char* data, unsigned* size) {
    struct tls_usb_context* c = (struct tls_usb_context*)context;
    _Uint32t status, actual;
    int rc;
    if (*size > 65536) return 0;
    if (!input) memcpy(c->dma,data,*size);
    rc=bulk_transfer(c->urb,input ? c->input : c->output,c->dma,*size,input,&status,&actual);
    printf("AA_TLS_USB direction=%s result=%d status=%08x bytes=%u\n",input ? "in" : "out",rc,(unsigned)status,(unsigned)actual);
    if (rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP || actual>*size) return 0;
    if (input) memcpy(data,c->dma,actual);
    *size=actual; return 1;
}
#endif
struct update_usb {
    struct usbd_urb* urb;
    struct usbd_pipe *input, *output;
    unsigned char* dma;
    unsigned in_timeout_ms, failures;
};
static int update_transfer(void* context, int input, unsigned char* data, unsigned* size) {
    struct update_usb* c = (struct update_usb*)context;
    _Uint32t status = 0, actual = 0;
    int rc, completion_rc, removed_now;
    if (*size > 16384) return 0;
    if (!input) memcpy(c->dma, data, *size);
    rc = bulk_transfer_t(c->urb, input ? c->input : c->output, c->dma, *size, input, &status, &actual,
                         &completion_rc, input ? c->in_timeout_ms : 5000, 0, 0, 0, 0);
    pthread_mutex_lock(&lock);
    removed_now = gone;
    pthread_mutex_unlock(&lock);
    if (removed_now) return -1;
    if (rc != EOK || completion_rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP || actual > *size ||
        (!input && actual != *size)) {
        if (++c->failures <= 5 || c->failures % 50 == 0)
            printf("UPDATE_USB_%s_FAILED n=%u rc=%d completion_rc=%d status=%08x bytes=%u uptime_ms=%lld\n",
                   input ? "IN" : "OUT", c->failures, rc, completion_rc, (unsigned)status, (unsigned)actual,
                   monotonic_ms());
        if (input && c->failures > 1000) return -1;   /* a broken pipe fails at once: do not spin */
        return 0;
    }
    if (input) memcpy(data, c->dma, actual);
    /* the first read waits for the app (Android may ask the user first); later ones only for the next chunk */
    if (input && actual) c->in_timeout_ms = 30000;
    *size = actual;
    return 1;
}
static unsigned char hello[4096];
static unsigned hello_size;
static int valid_hello(const unsigned char* b, unsigned n) {
    unsigned record, handshake;
    if (n < 44 || n > sizeof(hello) || b[0] != 22 || b[1] != 3 || b[2] > 3 || b[5] != 1) return 0;
    record = (b[3] << 8) | b[4];
    handshake = (b[6] << 16) | (b[7] << 8) | b[8];
    return record == n - 5 && handshake == n - 9 && b[9] == 3 && b[10] == 3;
}
static int load_hello(void) {
    const char* path = getenv("NBT_AA_CLIENT_HELLO");
    FILE* f;
    int extra;
    if (!path || !(f = fopen(path, "rb"))) return 0;
    hello_size = fread(hello, 1, sizeof(hello), f);
    extra = fgetc(f);
    if (ferror(f)) { fclose(f); return 0; }
    fclose(f);
    return extra == EOF && valid_hello(hello, hello_size);
}
static int tls_inspect(struct usbd_urb* urb, struct usbd_pipe* input,
                       struct usbd_pipe* output, unsigned char* buffer) {
    _Uint32t status, actual;
    unsigned n, i, total = 0;
    int rc;
    buffer[0] = 0; buffer[1] = 3;
    buffer[2] = (hello_size + 2) >> 8; buffer[3] = (hello_size + 2) & 255;
    buffer[4] = 0; buffer[5] = 3;
    memcpy(buffer + 6, hello, hello_size);
    rc = bulk_transfer(urb, output, buffer, hello_size + 6, 0, &status, &actual);
    printf("AA_TLS_HELLO_WRITE result=%d status=%08x bytes=%u\n", rc, (unsigned)status, (unsigned)actual);
    if (rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP || actual != hello_size + 6) return 3;
    /* Collect at most 64 KiB / eight transfers, with the existing two-second
       USB timeout and process alarm. A timeout after data ends capture only;
       it is not a successful handshake. Never resend the ClientHello. */
    for (n = 0; n < 8 && total < 65536; ++n) {
        rc = bulk_transfer(urb, input, buffer, 65536 - total, 1, &status, &actual);
        printf("AA_TLS_FLIGHT_READ result=%d status=%08x bytes=%u\n", rc, (unsigned)status, (unsigned)actual);
        if (rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP) break;
        if (!actual || actual > 65536 - total) break;
        printf("AA_TLS_PUBLIC_FLIGHT_HEX=");
        for (i = 0; i < actual; ++i) printf("%02x", buffer[i]);
        putchar('\n'); total += actual;
    }
    printf("AA_TLS_CAPTURE_END bytes=%u authenticated=0 no_auth_complete=1 no_projection=1\n", total);
    return total ? 0 : 3;
}
static int version_probe(struct usbd_device* device, const usbd_device_instance_t* instance, int inspect_tls) {
    struct usbd_desc_node *iface = NULL, *ep = NULL;
    usbd_descriptors_t *ed, *bin = NULL, *bout = NULL;
    struct usbd_pipe *input = NULL, *output = NULL;
    struct usbd_urb* urb = NULL;
    unsigned char* buffer = NULL;
    const unsigned char version[] = {0, 3, 0, 8, 0, 1, 0, 1, 0, 7, 0, 0};
    _Uint32t status, actual;
    int i, rc, result = 3;
    if (!usbd_interface_descriptor(device, instance->config, instance->iface, instance->alternate, &iface)) goto done;
    for (i = 0; (ed = usbd_parse_descriptors(device, iface, USB_DESC_ENDPOINT, i, &ep)); ++i) {
        if ((ed->endpoint.bmAttributes & 3) != USB_ATTRIB_BULK) continue;
        if (ed->endpoint.bEndpointAddress & USB_ENDPOINT_IN) bin = ed; else bout = ed;
    }
    if (!bin || !bout) goto done;
    if (usbd_open_pipe(device, bin, &input) != EOK) { input = NULL; goto done; }
    if (usbd_open_pipe(device, bout, &output) != EOK) { output = NULL; goto done; }
#ifdef NBT_AA_CAPTURE
    if(inspect_tls==4) {
        struct capture_usb c;
        const char* small_rx = getenv("NBT_AA_USB_RX_16K");
        memset(&c, 0, sizeof(c));
        if (usb_transfer_lifecycle_init(&c.lifecycle)) {
            puts("AA_USB_CAPTURE_START_FAILED cannot initialize transfer lifecycle");
            goto done;
        }
        rc = pthread_mutex_init(&c.diagnostics_mutex, NULL);
        if (rc) {
            printf("AA_USB_CAPTURE_START_FAILED diagnostics_mutex_rc=%d\n", rc);
            usb_transfer_lifecycle_destroy(&c.lifecycle);
            goto done;
        }
        c.pipe[0] = output;
        c.pipe[1] = input;
        c.capacity[0] = NBT_CAPTURE_MAX_TRANSFER;
        c.capacity[1] = small_rx && !strcmp(small_rx, "1") ? 16384U : NBT_CAPTURE_MAX_TRANSFER;
        c.out_max_packet = usb_packet_size((unsigned)bout->endpoint.wMaxPacketSize);
        for (i = 0; i < 2; ++i) {
            c.urb[i] = usbd_alloc_urb(NULL);
            c.dma[i] = (unsigned char*)usbd_alloc(c.capacity[i]);
        }
        if(c.out_max_packet && c.urb[0] && c.urb[1] && c.dma[0] && c.dma[1]) {
            long long removal_ms;
            unsigned removal_seen;
            printf("AA_USB_CAPTURE_TARGET session=%s bus=%u device=%u generation=%u in=0x%02x out=0x%02x "
                   "read_size=%u in_max_packet=%u out_max_packet=%u uptime_ms=%lld\n",
                   capture_session_id(),(unsigned)instance->path,(unsigned)instance->devno,(unsigned)instance->generation,
                   (unsigned)bin->endpoint.bEndpointAddress,(unsigned)bout->endpoint.bEndpointAddress,c.capacity[1],
                   usb_packet_size((unsigned)bin->endpoint.wMaxPacketSize),c.out_max_packet,monotonic_ms());
            result=nbt_video_capture_run(capture_transfer,capture_cancel,capture_stop_requested,capture_snapshot,
                                         &c,getenv("NBT_AA_CAPTURE_PREFIX"),c.capacity[1]);
            capture_diagnostics(&c, "SUMMARY");
            removal_seen = removal_snapshot(&removal_ms);
            printf("AA_USB_CAPTURE_STOP uptime_ms=%lld removal_seen=%u removal_ms=%lld result=%d\n",
                   monotonic_ms(),removal_seen,removal_ms,result);
        } else {
            puts("AA_USB_CAPTURE_START_FAILED cannot allocate transfer buffers or invalid OUT max packet size");
        }
        for(i=0;i<2;++i) {if(c.urb[i])usbd_free_urb(c.urb[i]);if(c.dma[i])usbd_free(c.dma[i]);}
        pthread_mutex_destroy(&c.diagnostics_mutex);
        usb_transfer_lifecycle_destroy(&c.lifecycle);
        goto done;
    }
#endif
    urb = usbd_alloc_urb(NULL); buffer = (unsigned char*)usbd_alloc(65536);
    if (!urb || !buffer) goto done;
    if (inspect_tls == 5) {
        struct update_usb c;
        c.urb = urb; c.input = input; c.output = output; c.dma = buffer;
        c.in_timeout_ms = 170000; c.failures = 0;
        result = nbt_update_run(update_transfer, &c);
        goto done;
    }
    memcpy(buffer, version, sizeof(version));
    rc = bulk_transfer(urb, output, buffer, sizeof(version), 0, &status, &actual);
    printf("AA_VERSION_WRITE result=%d status=%08x bytes=%u\n", rc, (unsigned)status, (unsigned)actual);
    if (rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP || actual != sizeof(version)) goto done;
    rc = bulk_transfer(urb, input, buffer, 65536, 1, &status, &actual);
    printf("AA_VERSION_READ result=%d status=%08x bytes=%u\n", rc, (unsigned)status, (unsigned)actual);
    if (rc == EOK && (status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP && actual <= 65536 &&
        version_response(buffer, actual, 1)) {
        puts("AA_USB_VERSION_OK no_tls_no_projection=1"); result = 0;
        if (inspect_tls == 1) result = tls_inspect(urb, input, output, buffer);
#ifdef NBT_AA_TLS_HANDSHAKE
        if (inspect_tls >= 2) {
            struct tls_usb_context c;
            c.urb=urb; c.input=input; c.output=output; c.dma=buffer;
            result=nbt_tls_probe_run(tls_transfer,&c,inspect_tls == 3);
        }
#endif
    }
done:
    if (urb) usbd_free_urb(urb);
    if (buffer) usbd_free(buffer);
    if (input) usbd_close_pipe(input);
    if (output) usbd_close_pipe(output);
    return result;
}
int main(int argc, char** argv) {
    usbd_connect_parm_t params;
    usbd_funcs_t callbacks;
    usbd_device_ident_t ident;
    struct usbd_connection* connection = NULL;
    struct usbd_device* device = NULL;
    struct usbd_pipe* pipe = NULL;
    struct usbd_urb* urb = NULL;
    struct usbd_desc_node* node = NULL;
    usbd_descriptors_t* descriptor;
    unsigned char* buffer = NULL;
    usbd_device_instance_t instance;
    _Uint32t actual;
    int bus, dev, switching, versioning = 0, inspecting = 0, resetting = 0, rc, result = 3;
    unsigned matches, removed_already, protocol, i;
    static const char* const identity[] = {
        "Android", "Android Auto", "Android Auto", "2.0.1", "", "NBT-AA-TEST"
    };
    /* NBT Updater (android/): its accessory_filter.xml matches manufacturer + model */
    static const char* const update_identity[] = {
        "biofotis", "NbtUpdater", "NBT Android Auto updater", "1",
        "https://github.com/biofotis/nbt-android-auto/releases", "NBT-UPD"
    };
#ifdef NBT_AA_TLS_HANDSHAKE
    if (argc == 2 && !strcmp(argv[1], "--tls-preflight")) {
        alarm(20);
        rc=nbt_tls_probe_init(); nbt_tls_probe_free();
        puts(rc ? "AA_TLS_PREFLIGHT_OK no_usb=1" : "AA_TLS_PREFLIGHT_FAILED no_usb=1");
        return rc ? 0 : 2;
    }
#endif
    if (argc == 2 && !strcmp(argv[1], "--selftest")) {
        unsigned char b[] = {0, 3, 0, 8, 0, 2, 0, 1, 0, 7, 0, 0}; unsigned n;
        for (n = 0; n < sizeof(b); ++n) if (version_response(b, n, 0)) return 1;
        if (!version_response(b, sizeof(b), 0)) return 1;
        b[11] = 1; if (version_response(b, sizeof(b), 0)) return 1; b[11] = 0;
        b[7] = 2; if (version_response(b, sizeof(b), 0)) return 1; b[7] = 1;
        b[3] = 9; if (version_response(b, sizeof(b), 0)) return 1;
        if (!completion_selftest() || !removal_selftest()) return 1;
        memset(hello, 0, 44); hello[0] = 22; hello[1] = 3; hello[2] = 1;
        hello[4] = 39; hello[5] = 1; hello[8] = 35; hello[9] = 3; hello[10] = 3;
        if (!valid_hello(hello, 44) || valid_hello(hello, 43)) return 1;
        hello[5] = 2; if (valid_hello(hello, 44)) return 1;
        puts("AA_VERSION_PARSER_OK truncated refused incompatible oversized completion-wait timeout removal-generation");
        return 0;
    }
    if (argc != 4 || ((switching = !strcmp(argv[1], "--switch-aa") ? 1 : !strcmp(argv[1], "--switch-update") ? 2 : 0) == 0 &&
        (inspecting = !strcmp(argv[1], "--update") ? 5 : 0) == 0 &&
#ifdef NBT_AA_CAPTURE
        (inspecting = !strcmp(argv[1], "--capture-video") ? 4 : 0) == 0 &&
#endif
#ifdef NBT_AA_TLS_HANDSHAKE
        (inspecting = !strcmp(argv[1], "--discover") ? 3 : 0) == 0 &&
        (inspecting = !strcmp(argv[1], "--tls-handshake") ? 2 : 0) == 0 &&
#endif
        (inspecting = !strcmp(argv[1], "--tls-inspect")) == 0 &&
        (versioning = !strcmp(argv[1], "--version")) == 0 && (resetting = !strcmp(argv[1], "--reset")) == 0 &&
        strcmp(argv[1], "--query")) ||
        (bus = number(argv[2])) < 0 || (dev = number(argv[3])) < 1) {
        fputs("Usage: nbt_android_auto --query|--switch-aa|--switch-update|--update|--version|--tls-inspect|--reset bus device\n",
              stderr); return 2;
    }
    alarm(inspecting==4 ? (getenv("NBT_AA_LIVE_FIFO") ? 0 : 75) : inspecting==5 ? 900 : 20); setvbuf(stdout, NULL, _IOLBF, 0);
    if ((switching || versioning || inspecting) && !window_active()) {
        puts("AOA_SWITCH_REFUSED_NO_ACCESSORY_WINDOW"); return 3;
    }
    if (inspecting == 1 && !load_hello()) { puts("AA_TLS_INVALID_CLIENT_HELLO"); return 2; }
#ifdef NBT_AA_TLS_HANDSHAKE
    if ((inspecting == 2 || inspecting == 3) && !nbt_tls_probe_init()) return 2;
#endif
    target_bus = bus; target_device = dev;
    /* other phones: NBT_PHONE_ID=vvvv:pppp (the phone's normal USB identity, set by native_service from phones.txt),
     * NBT_AOA_PRODUCT=2d01 when the phone enumerates as accessory+ADB (USB debugging on) */
    {
        const char *id = getenv("NBT_PHONE_ID"), *aoa = getenv("NBT_AOA_PRODUCT");
        unsigned v, p;
        if (id && sscanf(id, "%4x:%4x", &v, &p) == 2 && v && p) { target_vendor = v; target_product = p; }
        if (versioning || inspecting || (resetting && getenv("NBT_RESET_AOA"))) {
            target_vendor = 0x18d1;
            target_product = aoa && !strcmp(aoa, "2d01") ? 0x2d01 : 0x2d00;
        }
    }
    memset(&params, 0, sizeof(params)); memset(&callbacks, 0, sizeof(callbacks));
    ident.vendor = target_vendor; ident.device = target_product;
    ident.dclass = ident.subclass = ident.protocol = USBD_CONNECT_WILDCARD;
    callbacks.nentries = _USBDI_NFUNCS; callbacks.insertion = inserted; callbacks.removal = removed;
    params.vusb = USB_VERSION; params.vusbd = USBD_VERSION; params.ident = &ident;
    params.funcs = &callbacks; params.connect_wait = 1;
    rc = usbd_connect(&params, &connection);
    if (rc != EOK) { printf("AOA_CONNECT_FAILED code=%d\n", rc); goto done; }
    sleep(1);
    pthread_mutex_lock(&lock);
    matches = found; removed_already = gone; instance = selected;
    pthread_mutex_unlock(&lock);
    if (matches != 1 || removed_already) {
        printf("AOA_TARGET_REFUSED matches=%u removed=%u expected=%04x:%04x bus=%u device=%u\n",
               matches, removed_already, target_vendor, target_product, target_bus, target_device); goto done;
    }
    rc = usbd_attach(connection, &instance, 0, &device);
    if (rc != EOK) { device = NULL; printf("AOA_ATTACH_FAILED code=%d\n", rc); goto done; }
    if (versioning || inspecting) { result = version_probe(device, &instance, inspecting); goto done; }
    if (resetting) {
        void* self = dlopen(NULL, RTLD_NOW);
        int (*reset_device)(struct usbd_device*) =
            self ? (int (*)(struct usbd_device*))dlsym(self, "usbd_reset_device") : NULL;
        if (!reset_device) { puts("USB_RESET_UNAVAILABLE"); result = 5; goto done; }
        rc = reset_device(device);
        printf("USB_RESET rc=%d %04x:%04x bus=%u device=%u\n", rc, target_vendor, target_product, target_bus, target_device);
        result = rc == EOK ? 0 : 5;
        goto done;
    }
    descriptor = usbd_parse_descriptors(device, NULL, USB_DESC_DEVICE, 0, &node);
    if (!descriptor || usbd_open_pipe(device, descriptor, &pipe) != EOK) { pipe = NULL; goto done; }
    urb = usbd_alloc_urb(NULL); buffer = (unsigned char*)usbd_alloc(256);
    if (!urb || !buffer) goto done;
    if (!request(urb, pipe, buffer, 51, 0, 2, 1, &actual) || actual != 2) goto done;
    protocol = buffer[0] | (buffer[1] << 8);
    if (protocol != 1 && protocol != 2) { puts("AOA_PROTOCOL_UNSUPPORTED"); goto done; }
    printf("AOA_PROTOCOL_OK version=%u identity=%04x:%04x bus=%u device=%u\n", protocol, target_vendor, target_product,
           target_bus, target_device);
    if (!switching) { result = 0; goto done; }
    for (i = 0; i < 6; ++i) {
        const char* text = switching == 2 ? update_identity[i] : identity[i];
        size_t size = strlen(text) + 1;
        memcpy(buffer, text, size);
        if (!request(urb, pipe, buffer, 52, i, size, 0, &actual)) goto done;
    }
    /* START can cause immediate re-enumeration. Never retry an ambiguous result. */
    result = request(urb, pipe, buffer, 53, 0, 0, 0, &actual) ? 0 : 4;
    puts(result ? "AOA_START_OUTCOME_UNKNOWN_INSPECT_USB_NO_RETRY" : "AOA_START_SENT_INSPECT_USB");
done:
#ifdef NBT_AA_TLS_HANDSHAKE
    nbt_tls_probe_free();
#endif
    if (urb) usbd_free_urb(urb);
    if (buffer) usbd_free(buffer);
    if (pipe) usbd_close_pipe(pipe);
    if (device) usbd_detach(device);
    if (connection) usbd_disconnect(connection);
    alarm(0);
    printf("AOA_PROBE_END result=%d\n", result);
    return result;
}

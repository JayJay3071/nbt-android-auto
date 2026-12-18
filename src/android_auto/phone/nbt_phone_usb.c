/* nbt_phone_usb: the USB side of "Install update from phone" (biofotis, 2026-12-05). Bounded: one
 * given bus/device, never a device-wide scan. Started by nbt_phone:
 *   --query <bus> <device>          GET_PROTOCOL only
 *   --switch-update <bus> <device>  the NBT Updater accessory identity + START, once
 *   --update <bus> <device>         the phone in accessory mode: the release (phone_update.c)
 *   --reset <bus> <device>          usbd_reset_device() (the software version of pulling the cable)
 * The phone's identity: NBT_PHONE_ID=vvvv:pppp (normal mode); the accessory ids for --update and with NBT_RESET_AOA=1
 * (NBT_AOA_PRODUCT=2d01: accessory+ADB).
 * Control and bulk transfers adapted from NBT-AAD usb_direct.cpp, as in oneplus_aoa.c.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto) */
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
#include "phone_update.h"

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
static unsigned target_vendor, target_product;
static long long monotonic_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != EOK) return -1;
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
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
    }
    pthread_mutex_unlock(&lock);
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
struct completion {
    struct usb_wait wait;
    int rc;
    _Uint32t status, actual;
};
static void completed(struct usbd_urb* urb, struct usbd_pipe* pipe, void* context) {
    struct completion* c = (struct completion*)context;
    (void)pipe;
    pthread_mutex_lock(&c->wait.mutex);
    c->rc = usbd_urb_status(urb, &c->status, &c->actual);
    usb_wait_done_locked(&c->wait);
    pthread_mutex_unlock(&c->wait.mutex);
}
/* one bulk transfer; the completion is awaited 1 s longer than the usbd_io timeout */
static int bulk_transfer_t(struct usbd_urb* urb, struct usbd_pipe* pipe, unsigned char* buffer, unsigned size,
                           int input, _Uint32t* status, _Uint32t* actual, int* completion_rc, unsigned timeout_ms) {
    struct completion c;
    int rc, waited = 0;
    memset(&c, 0, sizeof(c));
    rc = usb_wait_init(&c.wait);
    if (rc) {
        *status = 0; *actual = 0; *completion_rc = -1;
        printf("PHONE_BULK_COMPLETION_INIT_FAILED rc=%d\n", rc);
        return rc;
    }
    rc = usbd_setup_bulk(urb, input ? URB_DIR_IN | URB_SHORT_XFER_OK : URB_DIR_OUT, buffer, size);
    if (rc == EOK)
        rc = usbd_io(urb, pipe, completed, &c, timeout_ms);
    if (rc == EOK)
        waited = usb_wait_await(&c.wait, timeout_ms + 1000);
    if (rc == EOK && waited != 1) {
        printf("PHONE_BULK_ABORT direction=%s rc=%d uptime_ms=%lld\n", input ? "IN" : "OUT", usbd_abort_pipe(pipe),
               monotonic_ms());
        if (usb_wait_await(&c.wait, 1000) != 1) {
            /* never free buffers/URBs still referenced by the USB callback */
            puts("PHONE_BULK_ABORT_UNCONFIRMED_EXITING");
            _exit(6);
        }
        rc = waited < 0 ? -waited : ETIMEDOUT;
    }
    *status = c.status; *actual = c.actual;
    *completion_rc = c.wait.done ? c.rc : -1;
    usb_wait_destroy(&c.wait);
    return rc;
}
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
                         &completion_rc, input ? c->in_timeout_ms : 5000);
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
/* the accessory's bulk pipes, then phone_update.c */
static int run_update(struct usbd_device* device, const usbd_device_instance_t* instance) {
    struct usbd_desc_node *iface = NULL, *ep = NULL;
    usbd_descriptors_t *ed, *bin = NULL, *bout = NULL;
    struct usbd_pipe *input = NULL, *output = NULL;
    struct usbd_urb* urb = NULL;
    unsigned char* buffer = NULL;
    int i, result = 3;
    if (!usbd_interface_descriptor(device, instance->config, instance->iface, instance->alternate, &iface)) goto done;
    for (i = 0; (ed = usbd_parse_descriptors(device, iface, USB_DESC_ENDPOINT, i, &ep)); ++i) {
        if ((ed->endpoint.bmAttributes & 3) != USB_ATTRIB_BULK) continue;
        if (ed->endpoint.bEndpointAddress & USB_ENDPOINT_IN) bin = ed; else bout = ed;
    }
    if (!bin || !bout) goto done;
    if (usbd_open_pipe(device, bin, &input) != EOK) { input = NULL; goto done; }
    if (usbd_open_pipe(device, bout, &output) != EOK) { output = NULL; goto done; }
    urb = usbd_alloc_urb(NULL); buffer = (unsigned char*)usbd_alloc(65536);
    if (!urb || !buffer) goto done;
    {
        struct update_usb c;
        c.urb = urb; c.input = input; c.output = output; c.dma = buffer;
        c.in_timeout_ms = 170000; c.failures = 0;
        result = nbt_update_run(update_transfer, &c);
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
    int bus, dev, switching = 0, updating = 0, resetting = 0, rc, result = 3;
    unsigned matches, removed_already, protocol, i;
    /* NBT Updater (android/): its accessory_filter.xml matches manufacturer + model */
    static const char* const update_identity[] = {
        "nbt-android-auto", "NbtUpdater", "NBT Android Auto updater", "1",
        "https://github.com/JayJay3071/nbt-android-auto/releases", "NBT-UPD"
    };
    if (argc != 4 || ((switching = !strcmp(argv[1], "--switch-update")) == 0 &&
        (updating = !strcmp(argv[1], "--update")) == 0 && (resetting = !strcmp(argv[1], "--reset")) == 0 &&
        strcmp(argv[1], "--query")) ||
        (bus = number(argv[2])) < 0 || (dev = number(argv[3])) < 1) {
        fputs("Usage: nbt_phone_usb --query|--switch-update|--update|--reset bus device\n", stderr); return 2;
    }
    alarm(updating ? 900 : 20); setvbuf(stdout, NULL, _IOLBF, 0);
    if ((switching || updating) && !window_active()) {
        /* accessory_window (nbt_phone starts it) keeps the stock AOA tools off the phone; without it they would fight */
        puts("AOA_SWITCH_REFUSED_NO_ACCESSORY_WINDOW"); return 3;
    }
    target_bus = bus; target_device = dev;
    {
        const char *id = getenv("NBT_PHONE_ID"), *aoa = getenv("NBT_AOA_PRODUCT");
        unsigned v, p;
        if (id && sscanf(id, "%4x:%4x", &v, &p) == 2 && v && p) { target_vendor = v; target_product = p; }
        if (updating || (resetting && getenv("NBT_RESET_AOA"))) {
            target_vendor = 0x18d1;
            target_product = aoa && !strcmp(aoa, "2d01") ? 0x2d01 : 0x2d00;
        }
    }
    if (!target_vendor) { puts("PHONE_ID_MISSING"); return 2; }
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
    if (updating) { result = run_update(device, &instance); goto done; }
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
        const char* text = update_identity[i];
        size_t size = strlen(text) + 1;
        memcpy(buffer, text, size);
        if (!request(urb, pipe, buffer, 52, i, size, 0, &actual)) goto done;
    }
    /* START can cause immediate re-enumeration. Never retry an ambiguous result. */
    result = request(urb, pipe, buffer, 53, 0, 0, 0, &actual) ? 0 : 4;
    puts(result ? "AOA_START_OUTCOME_UNKNOWN_INSPECT_USB_NO_RETRY" : "AOA_START_SENT_INSPECT_USB");
done:
    if (urb) usbd_free_urb(urb);
    if (buffer) usbd_free(buffer);
    if (pipe) usbd_close_pipe(pipe);
    if (device) usbd_detach(device);
    if (connection) usbd_disconnect(connection);
    alarm(0);
    printf("AOA_PROBE_END result=%d\n", result);
    return result;
}

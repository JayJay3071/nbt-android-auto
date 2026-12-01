/* nbt_decoder: Android Auto's picture through the car's own video path (2026-11-19).
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 * (license and the author's additional permissions: NOTICE.md, "GPLv3 parts by Valentin Radu")
 *
 * The phone's H.264 (Annex B, from native_service's FIFO) is decoded on the CPU with FFmpeg 2.8 (H.264 only, with its
 * SIMD assembly, scripts/ffmpeg_qnx.py) and handed to libnmsdk's INvVideo, which converts every picture into its own
 * NV24 surfaces and composites the stream into iDrive's EARLYVIDEO layer; libwal_nvidia places, raises and shows it.
 *
 *   nbt_decoder --input FIFO [--ready FILE] [--size WxH] [--fps 30|60]
 *   nbt_decoder --bench FILE         decode only, as fast as possible, and print the rate (no display needed)
 *
 *   --input  Annex B stream; one writer per Android Auto session, the program stays for the next one
 *   --ready  created whenever the program waits for a writer (native_service starts the session after it)
 *   --size   window size on the display (default 1280x480; split screen 800x480)
 *   --fps    stream rate given to the car (default 30): picture timestamps and how long the car holds each picture
 *   --rows   show only the top N rows of the phone's picture (1280x720 canvas with the interface in its top 480 rows:
 *            --rows 480 shows them 1:1 on the 1280x480 display)
 *   --hw     decode with the car's own hardware H.264 decoder (test, 2026-11-22): FFmpeg only parses (hwaccel
 *            h264_vdpau), libnmsdk's VideoDecode decodes into the car's surfaces, VideoRenderFrame shows them without
 *            any copy on the CPU (nbt_hwdec.h). If the car refuses the decoder at the start, the CPU path takes over;
 *            if hardware decoding keeps failing later, the program writes decoder.hwfail into the current folder and
 *            ends (native_service then starts the next session without --hw)
 * Files: decoder.stale in the current folder (ms without a new picture before the window is hidden, default 5000,
 *   0 = never); in /var/opt/hmi/data/rw/NbtAndroidAutoRT: decoder.timeout (NV_NMSDK_TASK_TIMEOUT_MS, default 3000),
 *   decoder.repeat (ms without a new picture before the last one is handed to the car again, default 50, 0 = never).
 *
 * Threads
 *   main, inside NvKdLaunch: reads the FIFO, cuts it into access units, decodes, writes the picture as NV12 into a
 *     three-picture mailbox (the newest picture replaces one not yet taken); runs the window policy every <= 100 ms
 *   display: takes the newest picture and, while the window is shown, uploads it (VideoFrame) and presents it
 *     (VideoRenderFrame); with nothing new for decoder.repeat ms, the last picture again (the car fades the window out
 *     when no picture comes for a short while: still screens such as YouTube Music flickered)
 * Window policy: shown while the Android Auto page is in front (no /fs/ram3/nbt-aa-hidden), the session runs
 *   (/fs/ram3/nbt-aa-state says state=running and is at most 5 s old; a stop counts after 1.5 s) and pictures keep
 *   coming (decoder.stale). Hiding waits 400 ms (short page changes do not blink); the window is set again every 2 s.
 *   Nothing is shown before the session's first picture.
 *
 * The car's interface, as libnmsdk.so (2014) exports it (CNvVideoBase with full C++ signatures):
 *   INvVideo::GetNvVideo() -> object; virtual methods 0 Init, 2 VideoOpen(void** h, ICallback*, INvAvSync*,
 *   CConfDecoder*), 4 VideoConfigure(h, const CConfVideo&), 5 VideoFrame(h, EVideoFormat, const uint8_t** planes,
 *   uint32_t* pitches, int64_t pts, EPictureFormat, void*), 12/13 SetVideoSource/SetVideoDestination(h, const CRect&),
 *   14 VideoBufferCreate(void** b, w, h, float, bool), 16 VideoRenderFrame(buffer, h, CVideoRenderFrameParams*),
 *   17 VideoStreamCreate(h, void** buffers, n); 3 VideoClose(h), 15 VideoBufferDestroy(b), 20 VideoStreamDestroy(h).
 *   All calls are queued to the library's worker thread and wait for it
 *   (NV_NMSDK_TASK_TIMEOUT_MS).
 *   - CConfVideo (OnVideoConfigure): width, height, two floats (the second the frame rate: below 32 each picture is
 *     held for two display refreshes, so 30 caps the stream at 30 pictures/s), decoder type in word 5 (0 none:
 *     pictures come with VideoFrame), a 64-bit value in words 9-10, surface count (1-20) in word 11, stream id in
 *     word 12 (stream property 0x1789 of kdCreateStreamNV)
 *   - VideoFrame: EVideoFormat 1 = NV12 (2/3 YV12, 4/5 packed 4:2:2); the library takes a free NV24 surface (it
 *     waits for one, and surfaces come back only once the window is composited) and converts into it on the CPU
 *   - VideoRenderFrame params: word 0 picture structure (3 = frame), surface 0 = the one VideoFrame just filled
 *   - window layers (libwal_nvidia LayerId): 1024 EARLYVIDEO, 1052 VIDEO; the stream with id -28 lands in EARLYVIDEO
 *     (1052 - 28), which iDrive leaves alone while Android Auto is in front (car 2026-11-19)
 * The program ends with _exit(): returning through NvKdLaunch crashed in the libraries' cleanup (car 2026-11-19).
 */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#if defined(__QNXNTO__) && defined(NBT_OPEN_TOOLCHAIN)
#include "qnx_spawn_compat.h"   /* the open sysroot has no <spawn.h> */
#elif defined(__QNXNTO__)
#include <spawn.h>   /* spawn(), struct inheritance */
#else
#include <spawn.h>   /* posix_spawn (host tests) */
#endif
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "libavcodec/avcodec.h"
#include "libavcodec/vdpau.h"
#include "libavutil/cpu.h"
#include "libavutil/pixdesc.h"
#include "nbt_hwdec.h"
#include "nbt_panel_font.h"

#define RT_DIR "/var/opt/hmi/data/rw/NbtAndroidAutoRT"
#define HIDDEN_FILE "/fs/ram3/nbt-aa-hidden"
#define STATE_FILE "/fs/ram3/nbt-aa-state"
#define LAYER_VIDEO 1052
#define STREAM_ID (-28)   /* -> layer 1024, EARLYVIDEO */
/* NBT project 2026-11-24 (F07, no camera): the first KD stream becomes the window server's "driving stream"
 * (slog: "NEW STREAM ... drivingStream <ours>, stream[0] <ours>, stream[1] 0") and its surfaces never come back:
 * VideoFrame failed 0x800f0053 from the 5th picture on, no picture at all. As manakievska-source described in
 * issue #8, a placeholder stream has to exist first. It is made by a second process (nbt_decoder --dummy, started
 * by the main one; valinet's second stream in the same process took over the window): a small stream on the
 * stock VIDEO layer (id 0 -> 1052), kept hidden and never fed. */
#define DUMMY_STREAM_ID 0
static int g_stream_id = STREAM_ID;

/* ---- the car's interfaces ---- */

struct conf_video {   /* INvVideo::CConfVideo, 13 words */
    uint32_t width, height;
    float aspect, fps;
    uint32_t word4, decoder, word6, word7, word8, value_lo, value_hi, surfaces;
    int32_t stream_id;
};
struct rect {
    uint32_t left, top, right, bottom;
};

typedef int (*nv_init_fn)(void*);
typedef int (*nv_open_fn)(void*, void**, void*, void*, void*);
typedef int (*nv_configure_fn)(void*, void*, const struct conf_video*);
typedef int (*nv_frame_fn)(void*, void*, int, const uint8_t* const*, const uint32_t*, int64_t, int, void*);
typedef int (*nv_rect_fn)(void*, void*, const struct rect*);
typedef int (*nv_buffer_fn)(void*, void**, uint32_t, uint32_t, float, int);
typedef int (*nv_render_fn)(void*, void*, void*, uint8_t*);
typedef int (*nv_stream_fn)(void*, void*, void**, uint32_t);
typedef int (*nv_handle_fn)(void*, void*);   /* VideoClose(h), VideoBufferDestroy(b), VideoStreamDestroy(h) */
/* VideoDecode(h, CBitStreamList* ({data, size} pairs), count, pts, bool, nvh264bspPictureDecode*, reference table
 * (8 bytes per row, the surface first), rows, surface in/out: -1 = take a free one and keep it, else decode into it) */
typedef int (*nv_decode_fn)(void*, void*, const void*, uint32_t, int64_t, int, void*, void**, uint32_t, void**);
typedef void* (*wal_create_fn)(void);
typedef void (*wal_place_fn)(void*, unsigned long, unsigned long, unsigned long, unsigned long, unsigned long);
typedef void (*wal_order_fn)(void*, const void*, unsigned long);
typedef void (*wal_visible_fn)(void*, unsigned long, int);

enum { NV_INIT = 0, NV_OPEN = 2, NV_CLOSE = 3, NV_CONFIGURE = 4, NV_FRAME = 5, NV_DECODE = 6, NV_SOURCE = 12,
       NV_DEST = 13, NV_BUFFER = 14, NV_BUFFER_DESTROY = 15, NV_RENDER = 16, NV_STREAM = 17, NV_STREAM_DESTROY = 20 };
enum { FORMAT_NV12 = 1, PICTURE_FRAME = 3, BUFFERS = 3, SURFACES = 4 };
/* hardware decoding: CConfVideo decoder type 3 = H.264 (NVVADecoderCreate with 16 reference frames), the library's
 * most surfaces (1-20); our handles 1..HW_HANDLES stand for them in FFmpeg's VDPAU frames */
enum { DECODER_H264 = 3, HW_HANDLES = 20, HW_GIVE_UP = 10 };

static void* nv_method(void* obj, int index) { return (*(void***)obj)[index]; }

/* ICallback for VideoOpen: nothing to report with decoder type 0, every method returns 0 */
static int callback_nothing(void) { return 0; }
static void* g_callback_methods[32];
static struct { void** methods; } g_callback = {g_callback_methods};

/* ---- state ---- */

static struct {
    const char* input;
    const char* ready;
    int width, height, fps, bench;
    long stale_ms, repeat_ms;
    int rows;   /* 0 = the whole picture */
    int hw;     /* --hw */
    int panel;  /* --panel: this process is the overlay (volume pill), started by the main one */
    const char* self;
    int hwscale; /* --hw-scale: hardware decoding with --rows into stream buffers of the whole coded height (scaled twice) */
    int dummy;   /* --dummy: this process only holds the placeholder stream (see DUMMY_STREAM_ID) */
} g_opt = {0, 0, 1280, 480, 30, 0, 5000, 50, 0, 0, 0, 0, 0, 0};

/* rows of a decoded picture that are shown */
static int shown_rows(int height) { return g_opt.rows && height > g_opt.rows ? g_opt.rows : height; }

static volatile sig_atomic_t g_quit;
extern char** environ;

static struct {
    void* nv;
    void* stream;
    void* buffers[BUFFERS];
    int w, h, ready;
    void* wal;
    wal_place_fn place;
    wal_order_fn order;
    wal_visible_fn visible;
    unsigned long window;
} g_car;

/* three NV12 pictures: one being written, the newest finished one, one being shown; with --hw the decoded surface
 * instead (the frame is held so FFmpeg does not decode into its surface while it may still be shown) */
struct picture {
    uint8_t* y;
    uint8_t* uv;
    AVFrame* hw;
    void* surface;
    unsigned long number;
};
static struct {
    struct picture pic[3];
    int writing, newest, showing, fresh;
    pthread_mutex_t lock;
    pthread_cond_t posted;
} g_box = {.writing = 0, .newest = 1, .showing = 2, .lock = PTHREAD_MUTEX_INITIALIZER,
           .posted = PTHREAD_COND_INITIALIZER};

static struct {
    volatile int shown;   /* -1 not set yet */
    long long refresh_at, hide_from, last_picture, state_read, stopped_since;
    int running, stale_said;
} g_win = {-1, 0, 0, 0, 0, 0, 1, 0};

/* statistics per interval (the display thread's part under g_box.lock) */
static struct {
    long long since;
    unsigned long decoded, errors, replaced, shown, hidden, repeated;
    long long decode_us, decode_max, upload_us, upload_max;
    unsigned long total;
} g_stat;

static AVCodecContext* g_dec;
static AVFrame* g_frame;

static struct {
    int active;                       /* this stream is decoded by the car */
    int failed;                       /* not for this program any more: the CPU path */
    AVVDPAUContext* ctx;
    void* surf[HW_HANDLES + 1];       /* the car's surface for each handle, 0 = none yet */
    void* table[2 * (HW_HANDLES + 1)];/* reference table for VideoDecode: row = handle */
    int in_use[HW_HANDLES + 1];
    uint8_t token[HW_HANDLES + 1];
    uint8_t bsp[BSP_SIZE];
    unsigned long pictures, errors, in_a_row;
    int64_t pts;
} g_hw;

/* ---- helpers ---- */

static long long now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}
static long long now_ms(void) { return now_us() / 1000; }

static void say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char* fmt, ...)
{
    char line[400];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof(line), fmt, a);
    va_end(a);
    const long long ms = now_ms();
    printf("%5lld.%03lld %s\n", ms / 1000 % 100000, ms % 1000, line);
    fflush(stdout);
}

static long read_number(const char* path, long fallback)
{
    long v = fallback;
    FILE* f = fopen(path, "r");
    if (f) {
        if (fscanf(f, "%ld", &v) != 1)
            v = fallback;
        fclose(f);
    }
    return v;
}

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

/* ---- car: video and window ---- */

static int car_open(void)
{
    void* lib = dlopen("libnmsdk.so", RTLD_NOW | RTLD_GLOBAL);
    void* (*get)(void) = lib ? (void* (*)(void))dlsym(lib, "_ZN8INvVideo10GetNvVideoEv") : 0;
    g_car.nv = get ? get() : 0;
    if (!g_car.nv) {
        say("video: libnmsdk.so not usable (%s)", lib ? "no INvVideo" : dlerror());
        return -1;
    }
    const int r = ((nv_init_fn)nv_method(g_car.nv, NV_INIT))(g_car.nv);
    if (r < 0) {
        say("video: Init failed 0x%08x", r);
        return -1;
    }

    void* wal = dlopen("/opt/sys/lib/libwal_nvidia.so", RTLD_NOW | RTLD_GLOBAL);
    if (!wal)
        wal = dlopen("libwal_nvidia.so", RTLD_NOW | RTLD_GLOBAL);
    wal_create_fn create = wal ? (wal_create_fn)dlsym(wal, "_ZN3wal15WalHmiInterface9createPtrEv") : 0;
    if (create) {
        g_car.place = (wal_place_fn)dlsym(wal, "_ZN3wal15WalHmiInterface24setWindowPositionAndSizeEmmmmm");
        g_car.order = (wal_order_fn)dlsym(wal, "_ZN3wal15WalHmiInterface9setZOrderEPKNS0_12OrderTypeDefEm");
        g_car.visible = (wal_visible_fn)dlsym(wal, "_ZN3wal15WalHmiInterface10setVisibleEmb");
        if (g_car.place && g_car.order && g_car.visible)
            g_car.wal = create();
    }
    if (!g_car.wal)
        say("window: libwal_nvidia.so not usable, the picture cannot be shown");
    g_car.window = (unsigned long)(LAYER_VIDEO + STREAM_ID);
    return 0;
}

static void panel_open(void);

/* the stream, sized like the first picture: decoder 0 = pictures from VideoFrame, DECODER_H264 = from VideoDecode;
 * source = the part of the picture shown, destination = where it goes in the stream's buffers (both 0 = the whole
 * picture); out_h = the height of those buffers (the window shows a whole buffer), h for the whole picture */
static void car_release(int streamed);

static int car_stream_with(int w, int h, uint32_t decoder, uint32_t surfaces, const struct rect* source,
                           const struct rect* destination, int out_h)
{
    for (int i = 0; i < 32; ++i)
        g_callback_methods[i] = (void*)callback_nothing;
    static uint8_t decoder_conf[32];
    void* nv = g_car.nv;
    int r = ((nv_open_fn)nv_method(nv, NV_OPEN))(nv, &g_car.stream, &g_callback, 0, decoder_conf);
    if (r < 0 || !g_car.stream) {
        say("video: VideoOpen failed 0x%08x", r);
        return -1;
    }
    const struct conf_video conf = {(uint32_t)w, (uint32_t)h, 1.0f, (float)g_opt.fps, 0, decoder, 0, 0, 0, 50000000u, 0,
                                    surfaces, g_stream_id};
    r = ((nv_configure_fn)nv_method(nv, NV_CONFIGURE))(nv, g_car.stream, &conf);
    if (r < 0) {
        say("video: VideoConfigure failed 0x%08x", r);
        car_release(0);
        return -1;
    }
    for (int i = 0; i < BUFFERS; ++i) {
        r = ((nv_buffer_fn)nv_method(nv, NV_BUFFER))(nv, &g_car.buffers[i], (uint32_t)w, (uint32_t)out_h, 0.0f, 0);
        if (r < 0) {
            say("video: VideoBufferCreate failed 0x%08x", r);
            car_release(0);
            return -1;
        }
    }
    r = ((nv_stream_fn)nv_method(nv, NV_STREAM))(nv, g_car.stream, g_car.buffers, BUFFERS);
    if (r < 0) {
        say("video: VideoStreamCreate failed 0x%08x", r);
        car_release(0);
        return -1;
    }
    const struct rect all = {0, 0, (uint32_t)w, (uint32_t)h};
    ((nv_rect_fn)nv_method(nv, NV_SOURCE))(nv, g_car.stream, source ? source : &all);
    ((nv_rect_fn)nv_method(nv, NV_DEST))(nv, g_car.stream, destination ? destination : &all);
    g_car.w = w;
    g_car.h = h;
    g_car.ready = 1;
    {   /* for native_service: a car stream was set up in this boot (another nbt_decoder would need a reboot) */
        const int fd = open("decoder.streamed", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
            close(fd);
    }
    if (!g_opt.dummy) {   /* for native_service: the stream for the phone's picture exists (its format is fixed now) */
        const int fd = open("decoder.picture", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
            close(fd);
    }
    say("video: stream %dx%d (buffers %dx%d) at %d fps, id %d, %s (window %lu, %dx%d on the display)", w, h, w, out_h,
        g_opt.fps, g_stream_id, decoder ? "decoded by the car" : "pictures from the CPU", g_car.window, g_opt.width,
        g_opt.height);
    panel_open();
    return 0;
}

static int car_stream(int w, int h) { return car_stream_with(w, h, 0, SURFACES, 0, 0, h); }

static void panel_hide(void);

static void window_set(int show)
{
    if (!show)
        panel_hide();
    if (!g_car.wal)
        return;
    if (show) {
        const struct { uint32_t id; uint16_t a, b; } order = {(uint32_t)g_car.window, 0, 0};
        g_car.place(g_car.wal, g_car.window, 0, 0, (unsigned long)g_opt.width, (unsigned long)g_opt.height);
        g_car.order(g_car.wal, &order, 1);
    }
    g_car.visible(g_car.wal, g_car.window, show);
}

/* the stream, its buffers and the decoder handed back (2026-11-24). The stream lives in the window server
 * (kdCreateStreamNV, buffers in our memory) and, as it looks, does not end with the process: car, unplug the iPhone,
 * restart the service, plug it in: the next nbt_decoder's stream (same id) showed garbage and the head unit went
 * down. streamed: VideoStreamCreate worked. */
static void car_release(int streamed)
{
    void* nv = g_car.nv;
    int r1 = 0, r2 = 0, r3 = 0;
    if (streamed)
        r1 = ((nv_handle_fn)nv_method(nv, NV_STREAM_DESTROY))(nv, g_car.stream);
    for (int i = 0; i < BUFFERS; ++i)
        if (g_car.buffers[i]) {
            const int r = ((nv_handle_fn)nv_method(nv, NV_BUFFER_DESTROY))(nv, g_car.buffers[i]);
            if (r < 0)
                r2 = r;
            g_car.buffers[i] = 0;
        }
    if (g_car.stream)
        r3 = ((nv_handle_fn)nv_method(nv, NV_CLOSE))(nv, g_car.stream);
    g_car.stream = 0;
    g_car.ready = 0;
    say("video: stream closed (stream 0x%08x, buffers 0x%08x, close 0x%08x)", r1, r2, r3);
}

static pthread_t g_display;
static int g_display_started;

/* before the program ends: the display thread stopped, the window hidden, the stream closed */
static void car_close(void)
{
    g_quit = 1;
    if (g_display_started) {
        pthread_mutex_lock(&g_box.lock);
        pthread_cond_broadcast(&g_box.posted);
        pthread_mutex_unlock(&g_box.lock);
        pthread_join(g_display, 0);
        g_display_started = 0;
    }
    if (!g_car.ready)
        return;
    window_set(0);
    car_release(1);
}

static unsigned long g_turn;

/* --hw: show a surface the car decoded (no copy) */
static void car_present_surface(const struct picture* p)
{
    uint8_t params[64];
    memset(params, 0, sizeof(params));
    params[0] = PICTURE_FRAME;
    memcpy(params + 0xc, &p->surface, sizeof(p->surface));   /* the surface to show (0 = the one VideoFrame filled) */
    params[0x14] = 1;
    const long long t0 = now_us();
    const int r = ((nv_render_fn)nv_method(g_car.nv, NV_RENDER))(g_car.nv, g_car.buffers[g_turn++ % BUFFERS], g_car.stream,
                                                                params);
    const long long dt = now_us() - t0;
    if (r < 0)
        say("video: VideoRenderFrame failed 0x%08x (picture %lu, surface %p)", r, p->number, p->surface);
    pthread_mutex_lock(&g_box.lock);
    ++g_stat.shown;
    g_stat.upload_us += dt;
    if (dt > g_stat.upload_max)
        g_stat.upload_max = dt;
    pthread_mutex_unlock(&g_box.lock);
}

/* upload and present one picture; the buffer turns over with every picture the car took */
static void car_stuck(const char* why);

static void car_present(const struct picture* p)
{
    static unsigned long presented;
    static int timeouts;
    if (p->surface) {
        car_present_surface(p);
        return;
    }
    const uint8_t* planes[3] = {p->y, p->uv, 0};
    const uint32_t pitches[3] = {(uint32_t)g_car.w, (uint32_t)g_car.w, 0};
    const int64_t pts = (int64_t)++presented * 1000000 / g_opt.fps;   /* every hand-over, repeats too */
    const long long t0 = now_us();
    int r = ((nv_frame_fn)nv_method(g_car.nv, NV_FRAME))(g_car.nv, g_car.stream, FORMAT_NV12, planes, pitches, pts,
                                                         PICTURE_FRAME, 0);
    const long long dt = now_us() - t0;
    if (r < 0) {
        say("video: VideoFrame failed 0x%08x after %lld ms (picture %lu)", r, dt / 1000, p->number);
        if (dt >= 2000000 && ++timeouts >= 3)
            car_stuck("3 uploads in a row timed out");
        return;
    }
    timeouts = 0;
    uint8_t params[64];
    memset(params, 0, sizeof(params));
    params[0] = PICTURE_FRAME;
    params[0x14] = 1;   /* set on the car since the first working picture; its meaning is not traced in the library */
    r = ((nv_render_fn)nv_method(g_car.nv, NV_RENDER))(g_car.nv, g_car.buffers[g_turn++ % BUFFERS], g_car.stream, params);
    if (r < 0)
        say("video: VideoRenderFrame failed 0x%08x (picture %lu)", r, p->number);
    pthread_mutex_lock(&g_box.lock);
    ++g_stat.shown;
    g_stat.upload_us += dt;
    if (dt > g_stat.upload_max)
        g_stat.upload_max = dt;
    pthread_mutex_unlock(&g_box.lock);
}


/* ---- overlay process (nbt_decoder --panel): the volume pill as a WAL sprite over Android Auto's window ----
 * A WAL sprite (experiments/wal-overlay): an RGBA bitmap the window server draws inside a window. Its own process (a
 * WAL client of its own: a stuck WAL call does not stop the picture), started by the main one once its stream is up;
 * the main one tells it over a pipe (its stdin) whether Android Auto's window is shown ('1' / '0'); the end of the
 * pipe means the main one has ended. Caution: the earlier sprite path for the whole picture deadlocked the WalServer
 * (docs/DEVELOPMENT.md); a watchdog ends this process if a WAL call blocks for over 4 s. */
enum { PANEL_BG = 24, PANEL_FG = 235 };

static int panel_glyph(unsigned char c)
{
    return c >= 32 && c <= 126 ? c - 32 : c == 0xb0 ? 95 : c >= 1 && c <= 12 ? 95 + c : '?' - 32;
}

static int panel_width(const char* t)
{
    int w = 0;
    for (; *t; ++t)
        w += panel_glyphs[panel_glyph((unsigned char)*t)].advance;
    return w;
}

/* align: 0 left at x, 1 centred on x, 2 right at x; into any coverage buffer of bw x bh over background level bg */
static void text_into(uint8_t* buf, int bw, int bh, int bg, const char* t, int x, int top, int align)
{
    x -= align == 1 ? panel_width(t) / 2 : align == 2 ? panel_width(t) : 0;
    for (; *t; ++t) {
        const int g = panel_glyph((unsigned char)*t);
        const unsigned char* bits = panel_bits + panel_glyphs[g].offset;
        const int gw = panel_glyphs[g].width, gx = x + panel_glyphs[g].left;
        for (int row = 0; row < PANEL_FONT_HEIGHT; ++row) {
            const int y = top + row;
            if (y < 0 || y >= bh)
                continue;
            for (int col = 0; col < gw; ++col) {
                const int px = gx + col;
                const unsigned a = bits[row * gw + col];
                if (px < 0 || px >= bw || !a)
                    continue;
                uint8_t* d = &buf[y * bw + px];
                const unsigned v = bg + (PANEL_FG - bg) * a / 255;
                if (v > *d)
                    *d = (uint8_t)v;
            }
        }
        x += panel_glyphs[g].advance;
    }
}

static int panel_read(const char* path, char* buf, size_t size)
{
    buf[0] = 0;
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    const ssize_t n = read(fd, buf, size - 1);
    close(fd);
    buf[n > 0 ? n : 0] = 0;
    return n > 0;
}

typedef void* (*spr_create_ptr_fn)(void);
typedef void (*spr_create_fn)(void*, unsigned long, const void*, unsigned long, unsigned long);
typedef void (*spr_id_fn)(void*, unsigned long);
typedef void (*spr_assign_fn)(void*, unsigned long, unsigned long);
typedef void (*spr_pos_fn)(void*, unsigned long, long, long);
typedef void (*spr_size_fn)(void*, unsigned long, unsigned long, unsigned long);
typedef void (*spr_visible_fn)(void*, unsigned long, int);
/* background colour and opacity: decoder.panelbg, hex RRGGBBAA (user 2026-11-23: to match Android Auto's dark grey
 * buttons; default 000000B4, translucent black; the car: 323232F0). Read when the overlay process starts. */
static unsigned g_bg_r = 0, g_bg_g = 0, g_bg_b = 0, g_bg_a = 0xB4;

static struct {
    void* app;
    spr_create_fn create;
    spr_id_fn destroy;
    spr_assign_fn assign;
    spr_pos_fn pos;
    spr_size_fn size;
    spr_visible_fn visible;
    unsigned long window;
    volatile long long busy_since;   /* a WAL call in progress since (ms), 0 = none */
} g_spr;
static int g_spr_flip = 1;   /* decoder.panelflip: bit 0 rows reversed (the WalServer reads sprites bottom-up), bit 1 columns */

static void* spr_watchdog(void* arg)
{
    (void)arg;
    for (;;) {
        usleep(500000);
        const long long since = g_spr.busy_since;
        if (since && now_ms() - since > 4000) {
            say("panel: a WAL call blocked for over 4 s, the overlay process ends");
            _exit(4);
        }
    }
    return 0;
}

static int spr_open(void)
{
    void* lib = dlopen("/opt/sys/lib/libwal_nvidia.so", RTLD_NOW | RTLD_GLOBAL);
    if (!lib)
        lib = dlopen("libwal_nvidia.so", RTLD_NOW | RTLD_GLOBAL);
    spr_create_ptr_fn create_ptr = lib ? (spr_create_ptr_fn)dlsym(lib, "_ZN3wal23WalApplicationInterface9createPtrEv") : 0;
    if (create_ptr) {
        g_spr.create = (spr_create_fn)dlsym(lib, "_ZN3wal23WalApplicationInterface12createSpriteEmPKvmm");
        g_spr.destroy = (spr_id_fn)dlsym(lib, "_ZN3wal23WalApplicationInterface13destroySpriteEm");
        g_spr.assign = (spr_assign_fn)dlsym(lib, "_ZN3wal23WalApplicationInterface20assignSpriteToWindowEmm");
        g_spr.pos = (spr_pos_fn)dlsym(lib, "_ZN3wal23WalApplicationInterface17setSpritePositionEmll");
        g_spr.size = (spr_size_fn)dlsym(lib, "_ZN3wal23WalApplicationInterface13setSpriteSizeEmmm");
        g_spr.visible = (spr_visible_fn)dlsym(lib, "_ZN3wal23WalApplicationInterface16setSpriteVisibleEmb");
    }
    if (!create_ptr || !g_spr.create || !g_spr.destroy || !g_spr.assign || !g_spr.pos || !g_spr.size || !g_spr.visible) {
        say("panel: libwal_nvidia.so sprite interface not usable (%s)", lib ? "symbols" : dlerror());
        return -1;
    }
    g_spr.busy_since = now_ms();
    g_spr.app = create_ptr();
    g_spr.busy_since = 0;
    if (!g_spr.app) {
        say("panel: WalApplicationInterface::createPtr failed");
        return -1;
    }
    g_spr.window = (unsigned long)read_number(RT_DIR "/decoder.panelwin", 1024);
    g_spr_flip = (int)read_number(RT_DIR "/decoder.panelflip", 1);
    {
        FILE* f = fopen(RT_DIR "/decoder.panelbg", "r");
        unsigned v;
        if (f) {
            if (fscanf(f, "%x", &v) == 1) {
                g_bg_r = v >> 24 & 255;
                g_bg_g = v >> 16 & 255;
                g_bg_b = v >> 8 & 255;
                g_bg_a = v & 255;
            }
            fclose(f);
        }
    }
    pthread_t t;
    if (pthread_create(&t, 0, spr_watchdog, 0) != 0) {
        say("panel: watchdog could not start");
        return -1;
    }
    say("panel: overlay, window %lu, background %02x%02x%02x%02x", g_spr.window, g_bg_r, g_bg_g, g_bg_b, g_bg_a);
    return 0;
}

/* main process: the overlay process and the pipe that tells it whether Android Auto's window is shown */
static struct {
    int fd, last, tried;
    long long sent_at;
} g_panelc = {-1, -1, 0, 0};

/* Volume pill (user 2026-11-24, as NBT-AAD's volume_osd): iDrive's own volume bar is under Android Auto's window, so
 * the overlay process shows the car's volume (nbt_knob writes it to VOLUME_FILE on every step) in a second sprite for
 * VOL_SHOW_MS after each change, while Android Auto's window is shown. Off with volume-osd.off in the package. */
#define VOLUME_FILE "/fs/ram3/nbt-aa-native/volume"
enum { VOL_ID = 0x7a41, VOL_W = 400, VOL_H = 56, VOL_X = (1280 - VOL_W) / 2, VOL_Y = 24, VOL_RADIUS = 28,
       VOL_SHOW_MS = 1500, VOL_BAR_X0 = 112, VOL_BAR_X1 = VOL_W - 84, VOL_BAR_H = 8 };
static struct {
    int off, created, shown, pct, dirty;
    long long until, upload_at;
    uint8_t draw[VOL_W * VOL_H];
} g_vol = {0, 0, 0, -1, 0, 0, 0, {0}};

static int vol_inside(double x, double y)
{
    const double r = VOL_RADIUS;
    const double cx = x < r ? r : x > VOL_W - r ? VOL_W - r : x, cy = y < r ? r : y > VOL_H - r ? VOL_H - r : y;
    return x >= 0 && y >= 0 && x <= VOL_W && y <= VOL_H && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

static void vol_upload(int pct)
{
    static uint8_t rgba[VOL_W * VOL_H * 4];
    char t[8];
    memset(g_vol.draw, PANEL_BG, sizeof(g_vol.draw));
    text_into(g_vol.draw, VOL_W, VOL_H, PANEL_BG, "Volume", 24, (VOL_H - PANEL_FONT_HEIGHT) / 2, 0);
    snprintf(t, sizeof(t), "%d%%", pct);
    text_into(g_vol.draw, VOL_W, VOL_H, PANEL_BG, t, VOL_W - 24, (VOL_H - PANEL_FONT_HEIGHT) / 2, 2);
    const int fill = VOL_BAR_X0 + (VOL_BAR_X1 - VOL_BAR_X0) * pct / 100, y0 = (VOL_H - VOL_BAR_H) / 2;
    for (int y = y0; y < y0 + VOL_BAR_H; ++y)
        for (int x = VOL_BAR_X0; x < VOL_BAR_X1; ++x)
            g_vol.draw[y * VOL_W + x] = (uint8_t)(x < fill ? PANEL_FG : PANEL_BG + (PANEL_FG - PANEL_BG) * 3 / 10);
    for (int i = 0; i < VOL_W * VOL_H; ++i) {
        const int row = i / VOL_W, col = i % VOL_W;
        const int src = ((g_spr_flip & 1) ? VOL_H - 1 - row : row) * VOL_W + ((g_spr_flip & 2) ? VOL_W - 1 - col : col);
        const int sx = src % VOL_W, sy = src / VOL_W;
        int in = 0;
        for (int s = 0; s < 16; ++s)
            in += vol_inside(sx + (s % 4 + 0.5) / 4, sy + (s / 4 + 0.5) / 4);
        const double t2 = (double)(g_vol.draw[src] - PANEL_BG) / (PANEL_FG - PANEL_BG), bga = g_bg_a / 255.0;
        const double a = t2 + bga * (1 - t2);
        const double bg[3] = {g_bg_r, g_bg_g, g_bg_b};
        for (int k = 0; k < 3; ++k)
            rgba[4 * i + k] = (uint8_t)(a > 0 ? (255 * t2 + bg[k] * bga * (1 - t2)) / a + 0.5 : 0);
        rgba[4 * i + 3] = (uint8_t)(a * in / 16 * 255 + 0.5);
    }
    g_spr.busy_since = now_ms();
    g_spr.create(g_spr.app, VOL_ID, rgba, VOL_W, VOL_H);
    if (!g_vol.created) {
        g_spr.assign(g_spr.app, VOL_ID, g_spr.window);
        g_spr.pos(g_spr.app, VOL_ID, VOL_X, VOL_Y);
        g_spr.size(g_spr.app, VOL_ID, VOL_W, VOL_H);
        g_vol.created = 1;
    }
    g_spr.busy_since = 0;
}

static void vol_show(int show)
{
    if (!g_vol.created || show == g_vol.shown)
        return;
    g_spr.busy_since = now_ms();
    g_spr.visible(g_spr.app, VOL_ID, show);
    g_spr.busy_since = 0;
    g_vol.shown = show;
}

/* --panel, every loop pass (100 ms): a new volume shows the pill, VOL_SHOW_MS later it hides; uploads at most 5/s */
static void vol_policy(void)
{
    if (g_vol.off)
        return;
    const long long now = now_ms();
    char buf[16];
    const int pct = panel_read(VOLUME_FILE, buf, sizeof(buf)) ? atoi(buf) : -1;
    if (pct >= 0 && pct <= 100 && pct != g_vol.pct) {
        if (g_vol.pct >= 0 && g_win.shown == 1) {   /* the level at start is no change */
            g_vol.until = now + VOL_SHOW_MS;
            g_vol.dirty = 1;
        }
        g_vol.pct = pct;
    }
    const int want = g_win.shown == 1 && now < g_vol.until;
    if (want && g_vol.dirty && now >= g_vol.upload_at) {
        vol_upload(g_vol.pct);
        g_vol.dirty = 0;
        g_vol.upload_at = now + 200;
    }
    vol_show(want);
}

static void panel_open(void)
{
    if (g_opt.panel || g_opt.dummy || g_panelc.tried)   /* no master switch any more (user 2026-11-23): iDrive's page decides */
        return;
    g_panelc.tried = 1;
    if (g_opt.width < 1259) {
        say("panel: window only %d wide (split screen), no overlay", g_opt.width);
        return;
    }
    int p[2];
    if (pipe(p) != 0) {
        say("panel: pipe: %s", strerror(errno));
        return;
    }
    fcntl(p[1], F_SETFL, O_NONBLOCK);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);
    char fps[8];
    snprintf(fps, sizeof(fps), "%d", g_opt.fps);
    char* const args[] = {(char*)g_opt.self, (char*)"--panel", (char*)"--fps", fps, 0};
    pid_t pid;
#ifdef __QNXNTO__
    /* QNX's own spawn(): fd_map = the child's 0, 1, 2 (stdout / stderr stay the log) */
    const int fds[3] = {p[0], 1, 2};
    struct inheritance inh;
    memset(&inh, 0, sizeof(inh));
    inh.flags = SPAWN_NOZOMBIE | SPAWN_SETSIGMASK;
    sigemptyset(&inh.sigmask);
    pid = spawn(g_opt.self, 3, fds, &inh, args, environ);
    const int r = pid == -1 ? errno : 0;
#else
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, p[0], 0);
    posix_spawn_file_actions_addclose(&fa, p[0]);
    const int r = posix_spawn(&pid, g_opt.self, &fa, 0, args, environ);
    posix_spawn_file_actions_destroy(&fa);
#endif
    close(p[0]);
    if (r != 0) {
        say("panel: %s --panel could not start: %s", g_opt.self, strerror(r));
        close(p[1]);
        return;
    }
    g_panelc.fd = p[1];
    say("panel: process %d started", (int)pid);
}

/* main process: tell the overlay process whether Android Auto's window is shown (on a change, else every second) */
static void panel_tell(int show, int force)
{
    if (g_panelc.fd < 0)
        return;
    const long long now = now_ms();
    if (!force && show == g_panelc.last && now - g_panelc.sent_at < 1000)
        return;
    const char c = show ? '1' : '0';
    if (write(g_panelc.fd, &c, 1) < 0 && errno != EAGAIN) {
        say("panel: its process has ended (%s)", strerror(errno));
        close(g_panelc.fd);
        g_panelc.fd = -1;
        return;
    }
    g_panelc.last = show;
    g_panelc.sent_at = now;
}

static void panel_hide(void)
{
    if (!g_opt.panel)
        panel_tell(0, 1);
}

/* main process: after the window policy, tell the overlay process; force = Android Auto's window was just set */
static void panel_policy(int force)
{
    if (!g_opt.panel)
        panel_tell(g_win.shown == 1, force);
}

/* ---- display thread ---- */

/* car 2026-11-24: after the reverse camera every upload (CPU) or VideoDecode (--hw) waits its full timeout for good; a
 * new stream in the same process got no window either. decoder.stuck makes native_service ask for a reboot. */
static void car_stuck(const char* why)
{
    static int said;
    if (said)
        return;
    said = 1;
    say("video: %s, the picture needs a reboot (decoder.stuck)", why);
    const int fd = open("decoder.stuck", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
        close(fd);
}

/* the newest picture; with nothing new for repeat_ms while the window is shown, the last one again: the car fades the
 * window out when no picture comes for a short while (car 2026-11-19: YouTube Music, ~6 pictures/s, the picture and
 * iDrive's page alternating about twice a second; Waze at ~30/s was steady) */
static void* display_thread(void* arg)
{
    (void)arg;
    int have = 0;
    for (;;) {
        pthread_mutex_lock(&g_box.lock);
        int repeat = 0;
        while (!g_box.fresh && !g_quit && !repeat) {
            if (!have || g_win.shown != 1 || g_opt.repeat_ms <= 0) {
                pthread_cond_wait(&g_box.posted, &g_box.lock);
                continue;
            }
            struct timespec until;
            clock_gettime(CLOCK_REALTIME, &until);
            until.tv_nsec += g_opt.repeat_ms % 1000 * 1000000;
            until.tv_sec += g_opt.repeat_ms / 1000 + until.tv_nsec / 1000000000;
            until.tv_nsec %= 1000000000;
            if (pthread_cond_timedwait(&g_box.posted, &g_box.lock, &until) == ETIMEDOUT && !g_box.fresh)
                repeat = 1;
        }
        if (g_quit) {
            pthread_mutex_unlock(&g_box.lock);
            return 0;
        }
        if (repeat)
            ++g_stat.repeated;
        else {
            const int take = g_box.newest;
            g_box.newest = g_box.showing;
            g_box.showing = take;
            g_box.fresh = 0;
            have = 1;
            if (g_win.shown != 1)
                ++g_stat.hidden;
        }
        const int show = g_box.showing;
        pthread_mutex_unlock(&g_box.lock);
        if (g_win.shown == 1)
            car_present(&g_box.pic[show]);
    }
}

static void post_picture(void)
{
    static int started;
    pthread_mutex_lock(&g_box.lock);
    const int done = g_box.writing;
    g_box.writing = g_box.newest;
    g_box.newest = done;
    if (g_box.fresh)
        ++g_stat.replaced;
    g_box.fresh = 1;
    pthread_cond_signal(&g_box.posted);
    pthread_mutex_unlock(&g_box.lock);
    if (!started) {
        started = 1;
        if (pthread_create(&g_display, 0, display_thread, 0) != 0) {
            say("display thread could not start");
            g_quit = 1;
        } else
            g_display_started = 1;
    }
}

/* ---- window policy ---- */

static int session_running(long long now)
{
    if (now - g_win.state_read >= 500) {
        g_win.state_read = now;
        int running = 0;
        struct stat st;
        if (stat(STATE_FILE, &st) == 0 && time(0) - st.st_mtime <= 5) {
            char text[200] = "";
            const int fd = open(STATE_FILE, O_RDONLY);
            if (fd >= 0) {
                const ssize_t n = read(fd, text, sizeof(text) - 1);
                text[n > 0 ? n : 0] = 0;
                close(fd);
            }
            running = strstr(text, "state=running") != 0;
        }
        if (running) {
            g_win.stopped_since = 0;
            if (!g_win.running)
                say("session: running");
            g_win.running = 1;
        } else {
            if (!g_win.stopped_since)
                g_win.stopped_since = now;
            if (g_win.running && now - g_win.stopped_since >= 1500) {
                say("session: not running, window hidden");
                g_win.running = 0;
            }
        }
    }
    return g_win.running;
}

static void window_policy(void)
{
    const long long now = now_ms();
    /* a picture of this session first: the stream still holds the previous session's last one */
    int show = g_win.last_picture && access(HIDDEN_FILE, F_OK) != 0 && session_running(now);
    if (show && g_opt.stale_ms && now - g_win.last_picture >= g_opt.stale_ms) {
        if (!g_win.stale_said)
            say("window: no picture for %ld ms, hidden", g_opt.stale_ms);
        g_win.stale_said = 1;
        show = 0;
    }
    if (show)
        g_win.hide_from = 0;
    else {
        if (!g_win.hide_from)
            g_win.hide_from = now + 400;
        if (g_win.shown == 1 && now < g_win.hide_from)
            show = 1;   /* not yet */
    }
    if (!g_car.ready || (show == g_win.shown && now < g_win.refresh_at)) {
        panel_policy(0);
        return;
    }
    if (show != g_win.shown)
        say("window: %s", show ? "shown" : "hidden");
    window_set(show);
    g_win.shown = show;
    g_win.refresh_at = now + 2000;
    panel_policy(1);
}

/* ---- decoding ---- */

static void stats_maybe(void)
{
    const long long now = now_ms();
    if (!g_stat.since)
        g_stat.since = now;
    if (now - g_stat.since < 5000)
        return;
    pthread_mutex_lock(&g_box.lock);
    const double secs = (now - g_stat.since) / 1000.0;
    if (g_stat.decoded || g_stat.errors)
        say("stats %.1f s: %lu decoded (%.1f/s), %lu shown (%lu repeats), %lu replaced, %lu while hidden, %lu errors; "
            "decode %.1f ms (max %.1f), upload %.1f ms (max %.1f)", secs, g_stat.decoded, g_stat.decoded / secs,
            g_stat.shown, g_stat.repeated, g_stat.replaced, g_stat.hidden, g_stat.errors,
            g_stat.decoded ? g_stat.decode_us / 1000.0 / g_stat.decoded : 0.0, g_stat.decode_max / 1000.0,
            g_stat.shown ? g_stat.upload_us / 1000.0 / g_stat.shown : 0.0, g_stat.upload_max / 1000.0);
    if (g_hw.active)
        say("hw: %lu pictures decoded by the car, %lu errors so far", g_hw.pictures, g_hw.errors);
    const unsigned long total = g_stat.total;
    memset(&g_stat, 0, sizeof(g_stat));
    g_stat.total = total;
    g_stat.since = now;
    pthread_mutex_unlock(&g_box.lock);
}

/* ---- the car's hardware decoder (--hw) ---- */

/* decoding by the car does not work out after all: note it for native_service (no --hw for the next sessions) and
 * end, the session ends with us (switching to the CPU in the middle of a stream would need a new car stream) */
static void hw_give_up(const char* why)
{
    say("hw: %s, giving up: decoder.hwfail written, the next session decodes on the CPU", why);
    const int fd = open("decoder.hwfail", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (write(fd, why, strlen(why)) < 0) {
        }
        close(fd);
    }
    car_close();
    _exit(3);
}

/* a reference picture's row in the reference table: its handle, once the car has a surface for it */
static int hw_row(VdpVideoSurface handle)
{
    return handle >= 1 && handle <= HW_HANDLES && g_hw.surf[handle] ? (int)handle : -1;
}

/* a picture the car did not decode; gives up when it never worked or keeps failing */
static VdpStatus hw_failed(VdpStatus status)
{
    ++g_hw.errors;
    ++g_hw.in_a_row;
    if (g_hw.in_a_row >= HW_GIVE_UP && !g_hw.pictures)
        hw_give_up("VideoDecode never worked");
    if (g_hw.in_a_row >= 10 * HW_GIVE_UP)
        hw_give_up("VideoDecode keeps failing");
    return status;
}

/* FFmpeg's VDPAU render call: one picture (its slices, each after 00 00 01) into the surface of handle target */
static VdpStatus hw_render(VdpDecoder decoder, VdpVideoSurface target, VdpPictureInfo const* info, uint32_t count,
                           VdpBitstreamBuffer const* buffers)
{
    (void)decoder;
    const VdpPictureInfoH264* pic = (const VdpPictureInfoH264*)info;
    static struct { const void* data; uint32_t size; } list[512];
    static int said_scaling;
    if (target < 1 || target > HW_HANDLES || count > 512)
        return VDP_STATUS_INVALID_HANDLE;
    if (!hw_flat_scaling(pic)) {
        if (!said_scaling)
            say("hw: the stream uses its own scaling matrices, which this hand-over does not carry");
        said_scaling = 1;
        hw_give_up("own scaling matrices");
    }
    if (hw_bsp_fill(g_hw.bsp, pic, hw_row) < 0) {
        if (g_hw.in_a_row < 3 || g_hw.in_a_row % 50 == 0)
            say("hw: a reference picture without a surface (picture %lu)", g_hw.pictures);
        return hw_failed(VDP_STATUS_INVALID_HANDLE);
    }
    for (uint32_t i = 0; i < count; ++i) {
        list[i].data = buffers[i].bitstream;
        list[i].size = buffers[i].bitstream_bytes;
    }
    for (int i = 0; i <= HW_HANDLES; ++i) {
        g_hw.table[2 * i] = g_hw.surf[i];
        g_hw.table[2 * i + 1] = 0;
    }
    void* surface = g_hw.surf[target] ? g_hw.surf[target] : (void*)-1;
    g_hw.pts += 1000000 / g_opt.fps;
    const long long t0 = now_us();
    const int r = ((nv_decode_fn)nv_method(g_car.nv, NV_DECODE))(g_car.nv, g_car.stream, list, count, g_hw.pts, 0,
                                                                g_hw.bsp, g_hw.table, HW_HANDLES + 1, &surface);
    const long long dt = now_us() - t0;
    if (r < 0 || !surface || surface == (void*)-1) {
        if (g_hw.in_a_row < 3 || g_hw.in_a_row % 50 == 0)
            say("hw: VideoDecode failed 0x%08x after %lld ms (picture %lu, handle %u, %u buffers, %d slices)", r,
                dt / 1000, g_hw.pictures, (unsigned)target, (unsigned)count, (int)pic->slice_count);
        return hw_failed(VDP_STATUS_ERROR);
    }
    if (!g_hw.pictures)
        say("hw: first picture decoded by the car in %lld ms (surface %p, %d slices, frame_num %u, %s)", dt / 1000,
            surface, (int)pic->slice_count, (unsigned)pic->frame_num, pic->is_reference ? "reference" : "not a reference");
    if (!g_hw.surf[target])
        say("hw: handle %u = surface %p", (unsigned)target, surface);
    g_hw.surf[target] = surface;
    g_hw.in_a_row = 0;
    ++g_hw.pictures;
    return VDP_STATUS_OK;
}

static void hw_release(void* opaque, uint8_t* data)
{
    (void)data;
    g_hw.in_use[(intptr_t)opaque] = 0;
}

static int hw_get_buffer(AVCodecContext* avctx, AVFrame* frame, int flags)
{
    if (frame->format != AV_PIX_FMT_VDPAU)
        return avcodec_default_get_buffer2(avctx, frame, flags);
    for (int h = 1; h <= HW_HANDLES; ++h) {
        if (g_hw.in_use[h])
            continue;
        frame->buf[0] = av_buffer_create(&g_hw.token[h], 1, hw_release, (void*)(intptr_t)h, 0);
        if (!frame->buf[0])
            return AVERROR(ENOMEM);
        g_hw.in_use[h] = 1;
        frame->data[3] = (uint8_t*)(intptr_t)h;
        return 0;
    }
    say("hw: all %d surfaces in use", HW_HANDLES);
    return AVERROR(ENOMEM);
}

/* FFmpeg asks for the output format once it knows the stream (SPS): the car decodes it if it takes the decoder */
static enum AVPixelFormat hw_get_format(AVCodecContext* avctx, const enum AVPixelFormat* formats)
{
    const enum AVPixelFormat* f = formats;
    while (*f != AV_PIX_FMT_NONE && *f != AV_PIX_FMT_VDPAU)
        ++f;
    if (*f == AV_PIX_FMT_VDPAU && !g_hw.failed && !g_opt.bench) {
        const int w = avctx->coded_width, h = avctx->coded_height;
        if (g_car.ready && g_hw.active && (w != g_car.w || h != g_car.h)) {
            say("hw: the stream changed to %dx%d (the car decodes %dx%d)", w, h, g_car.w, g_car.h);
            hw_give_up("picture size changed");
        }
        if (!g_car.ready) {
            const int rows = shown_rows(avctx->height);
            const struct rect source = {0, 0, (uint32_t)avctx->width, (uint32_t)rows};
            /* only some rows shown (--rows): buffers of just those rows, so they are copied 1:1 and the window shows
             * them 1:1; with buffers of the whole coded height they are scaled up into them and down again by the
             * window (--hw-scale, and the fallback if the car refuses the smaller buffers) */
            const int direct = rows < h && !g_opt.hwscale;
            const struct rect destination = {0, 0, (uint32_t)w, (uint32_t)(direct ? rows : h)};
            const struct rect whole = {0, 0, (uint32_t)w, (uint32_t)h};
            say("hw: stream %dx%d (picture %dx%d, %d rows shown), profile %d level %d: asking the car to decode it", w, h,
                avctx->width, avctx->height, rows, avctx->profile, avctx->level);
            int r = car_stream_with(w, h, DECODER_H264, HW_HANDLES, &source, &destination, direct ? rows : h);
            if (r != 0 && direct) {
                say("hw: the car refused %dx%d buffers, trying %dx%d (the rows scaled twice)", w, rows, w, h);
                r = car_stream_with(w, h, DECODER_H264, HW_HANDLES, &source, &whole, h);
            }
            if (r != 0) {
                say("hw: the car did not take the decoder, decoding on the CPU");
                g_hw.failed = 1;
                g_car.ready = 0;
            } else
                g_hw.active = 1;
        }
        if (g_hw.active)
            return AV_PIX_FMT_VDPAU;
    }
    while (*formats != AV_PIX_FMT_NONE && (av_pix_fmt_desc_get(*formats)->flags & AV_PIX_FMT_FLAG_HWACCEL))
        ++formats;
    return *formats;
}

static int decoder_open(void)
{
    avcodec_register_all();
    AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    g_dec = codec ? avcodec_alloc_context3(codec) : 0;
    g_frame = av_frame_alloc();
    if (!g_dec || !g_frame)
        return -1;
    g_dec->thread_count = 1;
    g_dec->flags |= AV_CODEC_FLAG_LOW_DELAY;   /* a picture out for every picture in */
    if (g_opt.hw) {
        g_hw.ctx = av_vdpau_alloc_context();
        if (!g_hw.ctx)
            return -1;
        g_hw.ctx->decoder = 1;   /* "created by the application": FFmpeg only calls render */
        g_hw.ctx->render = hw_render;
        g_dec->hwaccel_context = g_hw.ctx;
        g_dec->get_format = hw_get_format;
        g_dec->get_buffer2 = hw_get_buffer;
        g_dec->refcounted_frames = 1;   /* the frames we hold keep their surface (decode() unrefs g_frame) */
        for (int i = 0; i < 3; ++i)
            if (!(g_box.pic[i].hw = av_frame_alloc()))
                return -1;
    }
    if (avcodec_open2(g_dec, codec, 0) < 0)
        return -1;
    const int cpu = av_get_cpu_flags();
    say("decoder: FFmpeg %s H.264, SIMD%s%s%s", av_version_info(), cpu & AV_CPU_FLAG_SSE2 ? " SSE2" : "",
        cpu & AV_CPU_FLAG_SSSE3 ? " SSSE3" : "", cpu & AV_CPU_FLAG_SSE4 ? " SSE4.1" : "");
    return 0;
}

/* I420 -> NV12 into the picture being written */
static void to_nv12(const AVFrame* f, struct picture* p)
{
    const int h = shown_rows(f->height);
    for (int row = 0; row < h; ++row)
        memcpy(p->y + (size_t)row * g_car.w, f->data[0] + (size_t)row * f->linesize[0], (size_t)f->width);
    for (int row = 0; row < h / 2; ++row) {
        const uint8_t* u = f->data[1] + (size_t)row * f->linesize[1];
        const uint8_t* v = f->data[2] + (size_t)row * f->linesize[2];
        uint8_t* out = p->uv + (size_t)row * g_car.w;
        for (int x = 0; x < f->width / 2; ++x) {
            out[0] = u[x];
            out[1] = v[x];
            out += 2;
        }
    }
}

static void picture_out(const AVFrame* f);

/* --hw (car 2026-11-24): the car decodes only while our window is composited. With the parking camera (or another
 * screen) in front, VideoDecode waited 3 s per picture, the stream backed up and the phone dropped off USB. So while
 * hidden, or after a stalled picture, nothing goes to the car until the next IDR; keyframe.request asks the session
 * (nbt_android_auto) for one once Android Auto is on screen again. */
#define KEYFRAME_REQUEST "keyframe.request"
static int g_hw_wait_idr;
static int g_hw_slow;
static long long g_hw_asked_at;

static int unit_has_idr(const uint8_t* p, size_t n)
{
    for (size_t i = 0; i + 3 < n; ++i)
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1 && (p[i + 3] & 0x1f) == 5)
            return 1;
    return 0;
}

static void hw_ask_keyframe(void)
{
    const int fd = open(KEYFRAME_REQUEST, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
        close(fd);
    g_hw_asked_at = now_ms();
}

static void hw_wait_idr(const char* why)
{
    if (g_hw_wait_idr)
        return;
    g_hw_wait_idr = 1;
    avcodec_flush_buffers(g_dec);
    hw_ask_keyframe();
    say("hw: %s, nothing to the car until the next key frame", why);
}

static void decode(uint8_t* data, size_t size)
{
    if (!g_dec && decoder_open() < 0) {
        say("decoder: FFmpeg H.264 not available");
        g_quit = 1;
        return;
    }
    if (g_hw.active) {
        if (access(HIDDEN_FILE, F_OK) == 0) {
            hw_wait_idr("Android Auto hidden");
            return;
        }
        if (g_hw_wait_idr) {
            if (!unit_has_idr(data, size)) {
                if (now_ms() - g_hw_asked_at >= 3000 && access(KEYFRAME_REQUEST, F_OK) != 0)
                    hw_ask_keyframe();   /* the session took the request but no key frame came */
                return;
            }
            g_hw_wait_idr = 0;
            say("hw: key frame, decoding again");
        }
    }
    memset(data + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    AVPacket pkt;
    av_init_packet(&pkt);
    pkt.data = data;
    pkt.size = (int)size;
    int got = 0;
    const long long t0 = now_us();
    const int r = avcodec_decode_video2(g_dec, g_frame, &got, &pkt);
    const long long dt = now_us() - t0;
    g_stat.decode_us += dt;
    if (dt > g_stat.decode_max)
        g_stat.decode_max = dt;
    if (g_hw.active && dt >= 1000000) {
        hw_wait_idr("a picture took over 1 s");
        if (++g_hw_slow >= 3)
            car_stuck("VideoDecode timed out 3 times in a row");
    } else if (got)
        g_hw_slow = 0;
    if (r < 0) {
        ++g_stat.errors;
        return;
    }
    if (!got)
        return;
    ++g_stat.decoded;
    ++g_stat.total;
    picture_out(g_frame);
    if (g_dec->refcounted_frames)
        av_frame_unref(g_frame);
}

/* a decoded picture to the display thread */
static void picture_out(const AVFrame* f)
{
    if (g_opt.bench)
        return;
    if (f->format == AV_PIX_FMT_VDPAU) {
        const int handle = (int)(intptr_t)f->data[3];
        if (handle < 1 || handle > HW_HANDLES || !g_hw.surf[handle]) {
            ++g_stat.errors;
            return;
        }
        const long long now = now_ms();
        if (g_win.last_picture && now - g_win.last_picture >= 1000)
            say("decoder: %lld ms without a picture%s", now - g_win.last_picture, g_win.stale_said ? ", shown again" : "");
        g_win.last_picture = now;
        g_win.stale_said = 0;
        struct picture* p = &g_box.pic[g_box.writing];
        av_frame_unref(p->hw);   /* its surface may be decoded into again */
        if (av_frame_ref(p->hw, f) < 0) {
            ++g_stat.errors;
            return;
        }
        p->surface = g_hw.surf[handle];
        p->number = g_stat.total;
        post_picture();
        return;
    }
    if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) {
        ++g_stat.errors;
        return;
    }
    if (!g_car.ready) {
        say("decoder: first picture %dx%d%s", f->width, f->height, shown_rows(f->height) < f->height ? ", top rows only" : "");
        if (car_stream(f->width & ~1, shown_rows(f->height) & ~1) != 0) {
            g_quit = 1;
            return;
        }
        for (int i = 0; i < 3; ++i) {
            g_box.pic[i].y = (uint8_t*)malloc((size_t)g_car.w * g_car.h);
            g_box.pic[i].uv = (uint8_t*)malloc((size_t)g_car.w * g_car.h / 2);
            if (!g_box.pic[i].y || !g_box.pic[i].uv) {
                say("out of memory");
                g_quit = 1;
                return;
            }
        }
    }
    if (f->width > g_car.w || shown_rows(f->height) > g_car.h) {
        ++g_stat.errors;   /* larger than the stream set up for the first picture */
        return;
    }
    const long long now = now_ms();
    if (g_win.last_picture && now - g_win.last_picture >= 1000)
        say("decoder: %lld ms without a picture%s", now - g_win.last_picture, g_win.stale_said ? ", shown again" : "");
    g_win.last_picture = now;
    g_win.stale_said = 0;
    struct picture* p = &g_box.pic[g_box.writing];
    to_nv12(f, p);
    p->number = g_stat.total;
    post_picture();
}

/* ---- Annex B -> access units ---- */

enum { INPUT_SIZE = 1 << 20, AU_SIZE = 1 << 20 };
static uint8_t g_input[INPUT_SIZE];
static uint8_t g_au[AU_SIZE + AV_INPUT_BUFFER_PADDING_SIZE];
static size_t g_au_len;
static int g_au_slices;

/* a NAL unit with its start code; a new access unit starts with AUD, SPS, PPS, SEI or types 14-18 after a slice, or
 * with a slice whose first_mb_in_slice is 0 (its first bit is 1) */
static void nal_unit(const uint8_t* nal, size_t len)
{
    const size_t head = nal[2] == 1 ? 3 : 4;
    if (len <= head)
        return;
    const int type = nal[head] & 0x1f;
    if (type == 12)
        return;   /* filler */
    const int slice = type == 1 || type == 5;
    if (g_au_slices && ((type >= 6 && type <= 9) || (type >= 14 && type <= 18) ||
                        (slice && len > head + 1 && (nal[head + 1] & 0x80)))) {
        decode(g_au, g_au_len);
        g_au_len = 0;
        g_au_slices = 0;
    }
    if (g_au_len + len > AU_SIZE) {
        say("input: access unit larger than %d bytes, dropped", AU_SIZE);
        g_au_len = 0;
        g_au_slices = 0;
        return;
    }
    memcpy(g_au + g_au_len, nal, len);
    g_au_len += len;
    g_au_slices += slice;
}

/* one writer, until it closes the FIFO (0) or the program is told to stop (-1) */
static int read_session(int fd)
{
    size_t fill = 0, scan = 0;
    long start = -1;   /* the NAL unit being read */
    g_au_len = 0;
    g_au_slices = 0;
    while (!g_quit) {
        if (!g_opt.bench) {
            window_policy();
            fd_set in;
            FD_ZERO(&in);
            FD_SET(fd, &in);
            struct timeval wait = {0, 100000};
            if (select(fd + 1, &in, 0, 0, &wait) <= 0)
                continue;
        }
        stats_maybe();
        if (fill == INPUT_SIZE) {
            say("input: no start code in %d bytes, starting over", INPUT_SIZE);
            fill = scan = 0;
            start = -1;
        }
        const ssize_t n = read(fd, g_input + fill, INPUT_SIZE - fill);
        if (n == 0) {
            if (start >= 0)
                nal_unit(g_input + start, fill - (size_t)start);
            if (g_au_slices)
                decode(g_au, g_au_len);
            return 0;
        }
        if (n < 0) {
            if (errno == EINTR)
                continue;
            say("input: %s", strerror(errno));
            return 0;
        }
        fill += (size_t)n;
        for (size_t i = scan; i + 3 <= fill; ++i) {
            if (g_input[i + 2] > 1) {
                i += 2;   /* no start code can end before i + 3 */
                continue;
            }
            if (g_input[i] || g_input[i + 1] || g_input[i + 2] != 1)
                continue;
            const size_t at = i && !g_input[i - 1] ? i - 1 : i;
            if (start >= 0 && at > (size_t)start)
                nal_unit(g_input + start, at - (size_t)start);
            start = (long)at;
            /* an access unit delimiter ends the picture before it: decode now, not when the next frame comes (the
             * writer puts one after each frame) */
            const size_t h = g_input[at + 2] == 1 ? at + 3 : at + 4;
            if (h < fill && (g_input[h] & 0x1f) == 9 && g_au_slices) {
                decode(g_au, g_au_len);
                g_au_len = 0;
                g_au_slices = 0;
            }
            i += 2;
        }
        if (start > 0) {
            memmove(g_input, g_input + start, fill - (size_t)start);
            fill -= (size_t)start;
            start = 0;
        }
        scan = fill > 3 ? fill - 3 : 1;
    }
    return -1;
}

/* --panel: the overlay process; stdin = the main process's pipe */
static int run_panel(void)
{
    if (spr_open() != 0)
        return 2;
    g_vol.off = access(RT_DIR "/volume-osd.off", F_OK) == 0;
    for (;;) {
        fd_set in;
        FD_ZERO(&in);
        FD_SET(0, &in);
        struct timeval wait = {0, 100000};
        if (select(1, &in, 0, 0, &wait) > 0) {
            char buf[64];
            const ssize_t n = read(0, buf, sizeof(buf));
            if (n <= 0)
                break;
            g_win.shown = buf[n - 1] == '1';
        }
        if (g_quit)
            break;
        vol_policy();
    }
    say("panel: main process gone, overlay removed");
    vol_show(0);
    if (g_vol.created) {
        g_spr.busy_since = now_ms();
        g_spr.destroy(g_spr.app, VOL_ID);
        g_spr.busy_since = 0;
    }
    usleep(300000);
    return 0;
}

/* --dummy: the placeholder stream, until the main process ends */
static int run_dummy(void)
{
    g_stream_id = DUMMY_STREAM_ID;
    g_car.window = (unsigned long)(LAYER_VIDEO + DUMMY_STREAM_ID);
    if (car_stream_with(320, 240, 0, 2, 0, 0, 240) != 0)
        return 2;
    if (g_car.wal)
        g_car.visible(g_car.wal, g_car.window, 0);
    say("dummy: placeholder stream on window %lu, hidden", g_car.window);
    const pid_t parent = getppid();
    while (!g_quit && getppid() == parent)
        usleep(500000);
    car_release(1);
    return 0;
}

/* main process: start the placeholder process and give it time to create its stream before ours exists */
static void dummy_start(void)
{
    char* const args[] = {(char*)g_opt.self, (char*)"--dummy", 0};
    pid_t pid;
#ifdef __QNXNTO__
    const int fds[3] = {0, 1, 2};
    struct inheritance inh;
    memset(&inh, 0, sizeof(inh));
    inh.flags = SPAWN_NOZOMBIE | SPAWN_SETSIGMASK;
    sigemptyset(&inh.sigmask);
    pid = spawn(g_opt.self, 3, fds, &inh, args, environ);
    const int r = pid == -1 ? errno : 0;
#else
    const int r = posix_spawn(&pid, g_opt.self, 0, 0, args, environ);
#endif
    if (r != 0) {
        say("dummy: %s --dummy could not start: %s", g_opt.self, strerror(r));
        return;
    }
    say("dummy: process %d started, 2 s for its stream", (int)pid);
    /* ponytail: a fixed 2 s instead of a sign from the placeholder process that its stream exists; that was
     * enough on the test car, a pipe back from the placeholder process would make it exact */
    usleep(2000000);
}

static int run(void)
{
    if (g_opt.panel)
        return run_panel();
    if (!g_opt.bench && car_open() != 0)
        return 2;
    if (g_opt.dummy)
        return run_dummy();
    if (!g_opt.bench && access(RT_DIR "/dummy.off", F_OK) != 0)
        dummy_start();

    for (;;) {
        if (g_opt.ready) {
            const int r = open(g_opt.ready, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (r >= 0)
                close(r);
        }
        say("input: waiting for a writer on %s", g_opt.input);
        int fd;
        do
            fd = open(g_opt.input, O_RDONLY);
        while (fd < 0 && errno == EINTR && !g_quit);
        if (fd < 0) {
            if (!g_quit)
                say("input: %s: %s", g_opt.input, strerror(errno));
            break;
        }
        const long long t0 = now_ms();
        const int end = read_session(fd);
        close(fd);
        if (g_opt.bench) {
            const double secs = (now_ms() - t0) / 1000.0;
            say("bench: %lu pictures in %.2f s, %.1f pictures/s, %lu errors", g_stat.total, secs,
                secs > 0 ? g_stat.total / secs : 0.0, g_stat.errors);
            return 0;
        }
        if (end < 0)
            break;
        say("input: writer closed, %lu pictures so far; window hidden until the next session", g_stat.total);
        if (g_car.ready)
            window_set(0);
        g_win.shown = 0;
        g_win.last_picture = 0;
        g_win.stale_said = 0;
        if (g_dec)
            avcodec_flush_buffers(g_dec);
    }
    say("stopping: window hidden, stream closed");
    car_close();
    usleep(200000);
    return 0;
}

static int kd_main(int argc, const char* const* argv)
{
    (void)argc;
    (void)argv;
    _exit(run());
}

static int usage(void)
{
    fprintf(stderr, "usage: nbt_decoder --input FIFO [--ready FILE] [--size WxH] [--fps 30|60] [--rows N] [--hw] [--hw-scale]\n"
                    "       nbt_decoder --bench FILE\n");
    return 2;
}

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : 0;
        if (!strcmp(a, "--input") && value)
            g_opt.input = argv[++i];
        else if (!strcmp(a, "--ready") && value)
            g_opt.ready = argv[++i];
        else if (!strcmp(a, "--bench") && value) {
            g_opt.input = argv[++i];
            g_opt.bench = 1;
        } else if (!strcmp(a, "--size") && value) {
            if (sscanf(argv[++i], "%dx%d", &g_opt.width, &g_opt.height) != 2 || g_opt.width <= 0 || g_opt.height <= 0)
                return usage();
        } else if (!strcmp(a, "--hw")) {
            g_opt.hw = 1;
        } else if (!strcmp(a, "--hw-scale")) {
            g_opt.hwscale = 1;
        } else if (!strcmp(a, "--panel")) {
            g_opt.panel = 1;
        } else if (!strcmp(a, "--dummy")) {
            g_opt.dummy = 1;
        } else if (!strcmp(a, "--rows") && value) {
            g_opt.rows = atoi(argv[++i]);
            if (g_opt.rows < 2)
                return usage();
        } else if (!strcmp(a, "--fps") && value) {
            g_opt.fps = atoi(argv[++i]);
            if (g_opt.fps != 30 && g_opt.fps != 60)
                return usage();
        } else
            return usage();
    }
    g_opt.self = argv[0];
    if (!g_opt.input && !g_opt.panel && !g_opt.dummy)
        return usage();
    g_opt.stale_ms = read_number("decoder.stale", 5000);
    g_opt.repeat_ms = read_number(RT_DIR "/decoder.repeat", 50);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGPIPE, SIG_IGN);
    char timeout[16];
    snprintf(timeout, sizeof(timeout), "%ld", read_number(RT_DIR "/decoder.timeout", 3000));
    setenv("NV_NMSDK_TASK_TIMEOUT_MS", timeout, 0);
    if (g_opt.panel)
        say("nbt_decoder --panel: the overlay (volume pill)");
    else if (g_opt.dummy)
        say("nbt_decoder --dummy: the placeholder stream");
    else
        say("nbt_decoder: %s %s, window %dx%d, %d fps, stale %ld ms, repeat after %ld ms%s%s", g_opt.bench ? "bench" : "input",
        g_opt.input, g_opt.width, g_opt.height, g_opt.fps, g_opt.stale_ms, g_opt.repeat_ms,
        g_opt.rows ? ", top rows only" : "", g_opt.hw ? ", hardware decoding (test)" : "");
    if (g_opt.bench || g_opt.panel)   /* the overlay is only a WAL client: no video calls, no NvKdLaunch */
        _exit(run());
    /* the video calls need libKD's thread setup: run inside NvKdLaunch */
    void* kd = dlopen("libKD.so", RTLD_NOW | RTLD_GLOBAL);
    int (*launch)(int (*)(int, const char* const*), int, char**) =
        kd ? (int (*)(int (*)(int, const char* const*), int, char**))dlsym(kd, "NvKdLaunch") : 0;
    if (!launch) {
        say("libKD.so: NvKdLaunch not found");
        _exit(2);
    }
    launch(kd_main, argc, argv);
    _exit(0);
}

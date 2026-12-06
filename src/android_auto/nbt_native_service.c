/* native_service: the supervisor of Android Auto on the NBT (installed as NbtAndroidAutoRT/native_service).
 *
 * Started by boot.sh in /fs/ram3/nbt-aa-native (RAM). It owns only its own child processes and RAM files; the stock
 * io-nme media service and the HMI are never signalled.
 *
 * What it does, in a loop for as long as it runs:
 *   1. find exactly one phone on USB (find_phone)
 *   2. switch it to Android Open Accessory mode   (nbt_android_auto --switch-aa <bus> <device>)
 *   3. start the video chain for one session:
 *        fifo_http      serves annexb.fifo (H.264 from the phone) on http://127.0.0.1:18765
 *        decode_runner  plays that URL with the stock Cinemo player into the stock video window
 *        nbt_hwvideo    asks VideoApp (MOST) to show that window in front of iDrive
 *   4. run the Android Auto session                (nbt_android_auto --capture-video <bus> <device>)
 *   5. when the session ends, stop the chain and start over.
 * nbt_knob (iDrive controller) and accessory_window (keeps the stock USB stack away from the phone) run for the whole
 * service life.
 *
 * Behaviour switches are files in the runtime directory (written by boot.sh / the HMI plugin):
 *   hw.mode     hardware video path (the normal mode today)
 *   center800   phone canvas 800x480 1:1 in the middle of the display      split800  same, at the left edge
 *   anamorph    phone canvas 800x480 stretched 1.6x horizontally ("wide")  res720    1280x720 canvas, cropped
 *   gate.mode   only touch the phone after the HMI page was opened
 *   bt-audio    Bluetooth sound instead of Android Auto sound
 *   aa-audio    browser audio route instead of the default f6 media source (optional connection id)
 *   prompts-off disable prompts over other car sources in f6 mode
 *   decoder.mode  with nbt_decoder present (boot.sh: always, unless decoder.off in the package): it decodes and shows
 *               the picture instead of fifo_http + decode_runner + nbt_hwvideo; decoder.60fps = ask the phone for 60 fps
 *               (boot.sh: unless decoder.30fps)
 *   peer.pin    pin the phone's TLS certificate instead of checking the chain
 *   shadow.path, wal.args   old experimental modes (see experiments/), not used by the installed package
 *
 * Status for the HMI: status.txt (private) and /fs/ram3/nbt-aa-state (world readable), see report().
 * Exit status: 2 = wrong arguments, not root, runtime directory missing or service already running; otherwise 0.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "service_lock.h"
#include "aoa_reenumeration.h"
#include "video_recovery.h"

#define RUNTIME_DIR "/fs/ram3/nbt-aa-native"
/* the package folder on flash: switch and config files the user creates live here (native_service itself runs in
 * RUNTIME_DIR, so relative names there would never see them) */
#define PKG_DIR "/var/opt/hmi/data/rw/NbtAndroidAutoRT/"
#define HMI_STATE_FILE "/fs/ram3/nbt-aa-state"
#define HMI_REQUEST_FILE "/fs/ram3/nbt-aa-request"
/* "Install update from phone" on the Android Auto page (aa_entry_plugin.cpp); progress lines in UPDATE_LOG_FILE */
#define UPDATE_REQUEST_FILE "/fs/ram3/nbt-aa-update-request"
#define UPDATE_LOG_FILE "/fs/ram3/nbt-aa-update.log"
#define CINEMO_LIBRARY_PATH "/opt/mm/lib/cinemo:/opt/mm/lib:/lib:/usr/lib"
#define SYSTEM_LIBRARY_PATH "/opt/sys/lib:/lib:/usr/lib"
#define DECODER_LIBRARY_PATH "/proc/boot:/lib:/usr/lib:/opt/sys/lib"

static volatile sig_atomic_t stopping;

static void stopped(int signal_number)
{
    stopping = signal_number;
}

static long long ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Default to the f6 main source and mediaout mixer. aa-audio selects the alternative BrowserAudio route;
 * bt-audio overrides both. A failed output or pending browser route falls back on the next session.
 * The knob reads its environment only at startup; its mode is tracked so it can be restarted between sessions. */
static int audio_knob_mode = -1;
static int g_fifo_sound;   /* nbt_a2i_play (or nbt_aa_wms for iPod over Bluetooth) runs and reads audio.fifo */
static void set_audio_mode(void)
{
    static int saved;
    static char *play, *nav, *pause, *wheel, *media, *prompt, *prompt_conn;
    FILE* f;
    char line[32] = "";
    char* end = 0;
    unsigned long conn = 0xb8;
    int explicit_file = 0;
    const char* why = 0;
    if (!saved) {
#define SAVE_AUDIO_ENV(var, name) do { const char* v = getenv(name); if (v) var = strdup(v); } while (0)
        SAVE_AUDIO_ENV(play, "NBT_PLAY_AUX");
        SAVE_AUDIO_ENV(nav, "NBT_NAV_AUDIO");
        SAVE_AUDIO_ENV(pause, "NBT_AUX_PAUSE");
        SAVE_AUDIO_ENV(wheel, "NBT_WHEEL_AUX_ONLY");
        SAVE_AUDIO_ENV(media, "NBT_AA_MEDIA_OUT");
        SAVE_AUDIO_ENV(prompt, "NBT_AA_PROMPT_OUT");
        SAVE_AUDIO_ENV(prompt_conn, "NBT_PROMPT_CONN");
#undef SAVE_AUDIO_ENV
        saved = 1;
    }
    if (!access("bt-audio", F_OK))
        why = "bt-audio switch";
    else if (!access("audio-output.failed", F_OK))
        why = "audio output failed earlier (audio-output.failed)";
    else if (!access("audio-route.built", F_OK))
        why = "audio route cleanup pending";
    f = why ? 0 : fopen("aa-audio", "r");
    if (f) {
        explicit_file = 1;
        if (fgets(line, sizeof(line), f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t')
                p++;
            if (*p && *p != '\n' && *p != '\r') {
                unsigned long v = strtoul(p, &end, 0);
                /* only 0 (unrouted) or a browser connection 0xb8..0xba: anything else (e.g. 0xf6 left behind by the
                 * closed v0.9.0 package) is refused by audioconn, which marked the route failed and silently moved
                 * every later session to Bluetooth */
                if (end != p && (!*end || *end == '\n' || *end == '\r')) {
                    if (v == 0 || (v >= 0xb8 && v <= 0xba))
                        conn = v;
                    else
                        printf("audio: aa-audio connection 0x%lx ignored (only 0xb8..0xba), using 0xb8\n", v);
                }
            }
        }
        fclose(f);
    }
    if (!why && explicit_file && !access("audio-route.failed", F_OK))
        why = "audio route failed earlier (audio-route.failed)";
    unsetenv("NBT_AA_MEDIA_OUT");
    unsetenv("NBT_AA_PROMPT_OUT");
    unsetenv("NBT_AUDIOCONN");
    unsetenv("NBT_GUIDANCE_BT");
    unsetenv("NBT_AA_AUDIO_FIFO");
    /* JayJay's sound path (nbt_a2i_play / iPod over Bluetooth installed): the session hands the media PCM to the
     * player through audio.fifo instead of playing it itself */
    if (!why && !explicit_file && g_fifo_sound) {
        printf("audio: Android Auto media through audio.fifo (nbt_a2i_play)\n");
        setenv("NBT_AUDIO_MODE", "bt", 1);
        setenv("NBT_SDR_DROP", "2,4", 1);
        setenv("NBT_AA_AUDIO_FIFO", RUNTIME_DIR "/audio.fifo", 1);
        setenv("NBT_PROMPT_CONN", "0", 1);
        setenv("NBT_AUX_SOURCE", "bb", 1);
        setenv("NBT_PLAY_AUX", "0", 1);
        setenv("NBT_NAV_AUDIO", "0", 1);
        setenv("NBT_AUX_PAUSE", "0", 1);
        setenv("NBT_WHEEL_AUX_ONLY", "0", 1);
        audio_knob_mode = 0;
        return;
    }
    if (!why && !explicit_file) {
        int prompts = access("prompts-off", F_OK) && access("audio-route.failed", F_OK) &&
                      !access("audioconn", X_OK) && (!prompt_conn || strtoul(prompt_conn, 0, 16));
        printf("audio: Android Auto main source f6\n");
        setenv("NBT_AUDIO_MODE", "bt", 1); /* mediaout, not BrowserAudio */
        setenv("NBT_SDR_DROP", "2,4", 1);
        setenv("NBT_AA_MEDIA_OUT", media && *media ? media : "input_stereo_1", 1);
        setenv("NBT_GUIDANCE_BT", "0", 1);
        if (prompts)
            setenv("NBT_AA_PROMPT_OUT", prompt && *prompt ? prompt : "input_stereo_3", 1);
        else
            printf("audio: prompts over other sources disabled\n");
        setenv("NBT_PROMPT_CONN", prompts ? (prompt_conn ? prompt_conn : "b8") : "0", 1);
        setenv("NBT_AUX_SOURCE", "f6", 1);
        setenv("NBT_AUX_OPENS_AA", "0", 0);
        setenv("NBT_PLAY_AUX", play ? play : "1", 1);
        setenv("NBT_NAV_AUDIO", nav ? nav : "1", 1);
        setenv("NBT_AUX_PAUSE", pause ? pause : "1", 1);
        setenv("NBT_WHEEL_AUX_ONLY", wheel ? wheel : "1", 1);
        audio_knob_mode = prompts ? 1 : 3;
        return;
    }
    /* BrowserAudio's output device is A2I input_stereo_3 through liba2i_client (src/android_auto/audio_a2i; the original
     * HU_NBT has no libasound). Car-verified: connection 0xb8 granted and input_stereo_3 audible. */
    if (!why && !explicit_file && access("/opt/sys/lib/liba2i_client.so", F_OK))
        why = "no /opt/sys/lib/liba2i_client.so on this NBT";
    if (!why && conn && access("audioconn", X_OK)) {
        if (explicit_file)
            conn = 0; /* explicit experiment: play unrouted */
        else
            why = "no audioconn program";
    }
    if (why) {
        printf("audio: Bluetooth (%s)\n", why);
        setenv("NBT_AUDIO_MODE", "bt", 1);
        setenv("NBT_SDR_DROP", "2,4,9", 1); /* services not offered to the phone (see NBT-AAD sdr_builder) */
    } else {
        snprintf(line, sizeof(line), "0x%lx", conn);
        printf("audio: Android Auto browser, connection %s\n", line);
        setenv("NBT_AUDIO_MODE", "browser", 1);
        setenv("NBT_SDR_DROP", "2,4", 1);
        setenv("NBT_BROWSER_CONN", line, 1);
        setenv("NBT_AUDIOCONN_RETRIES", "2", 1);
        if (conn)
            setenv("NBT_AUDIOCONN", RUNTIME_DIR "/audioconn", 1);
    }
    setenv("NBT_PROMPT_CONN", "0", 1);
    setenv("NBT_AUX_SOURCE", "bb", 1);
    setenv("NBT_PLAY_AUX", "0", 1);
    setenv("NBT_NAV_AUDIO", "0", 1);
    setenv("NBT_AUX_PAUSE", "0", 1);
    setenv("NBT_WHEEL_AUX_ONLY", "0", 1);
    audio_knob_mode = 0;
}

/* After a session: connection 0xb8 is an interrupting source (radio / Bluetooth paused while it is built). If
 * nbt_android_auto ended without removing it (crash, kill, unplugged mid-song), remove it here. nbt_audioconn keeps
 * audio-route.built before sending a build, until a remove is granted. */
static void audio_route_cleanup_impl(int force)
{
    char cmd[160];
    char line[32], *end;
    unsigned long conn;
    FILE* f;
    static long long last_attempt = -15000;
    int r;
    if (access("audio-route.built", F_OK) || access("audioconn", X_OK) || (!force && ms() - last_attempt < 15000))
        return;
    last_attempt = ms();
    f = fopen("audio-route.built", "r");
    if (!f) { perror("audio-route.built"); return; }
    if (!fgets(line, sizeof(line), f)) {
        fprintf(stderr, "audio: invalid pending route file\n");
        fclose(f);
        return;
    }
    fclose(f);
    conn = strtoul(line, &end, 0);
    if (end == line || (*end != '\n' && *end != '\0') || !conn || conn > 0xffff) {
        fprintf(stderr, "audio: invalid pending route file\n");
        return;
    }
    snprintf(cmd, sizeof(cmd), "./audioconn -r 0x%lx >> audioconn-cleanup.log 2>&1",
             conn);
    r = system(cmd);
    if (r)
        fprintf(stderr, "audio: route cleanup failed (%d), will retry\n", r);
}

static void audio_route_cleanup(void)
{
    audio_route_cleanup_impl(0);
}

/* ---- persistent event log ------------------------------------------------------------------------------------------
 * /fs/ram3 is lost on every head-unit restart, so after an iDrive reboot nothing showed what happened before it. A few
 * lines per session (start, end, how long, why) plus the tail of the HMI plugin's log are appended to the package
 * directory on flash. Bounded: at 128 KB the file is moved to events.log.1 (one generation kept). Written only on
 * session start/end and every 5 minutes while a session runs, so flash wear stays negligible. */
#define PERSIST_DIR "/var/opt/hmi/data/rw/NbtAndroidAutoRT"
#define PERSIST_LOG PERSIST_DIR "/events.log"

static void plog_rotate(void)
{
    struct stat st;
    if (!stat(PERSIST_LOG, &st) && st.st_size > 128 * 1024)
        rename(PERSIST_LOG, PERSIST_LOG ".1");
}

static void plog_line(const char* fmt, const char* a, unsigned session)
{
    FILE* f;
    time_t now = time(0);
    char when[32];
    if (access(PERSIST_DIR "/incident-logging", F_OK)) return;
    plog_rotate();
    f = fopen(PERSIST_LOG, "a");
    if (!f)
        return;
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&now));
    fprintf(f, "%s up=%llds session=%u ", when, ms() / 1000, session);
    fprintf(f, fmt, a ? a : "");
    fputc('\n', f);
    fclose(f);
}

/* the last 3 KB of a RAM log, framed, into the persistent log */
static void plog_tail(const char* path, const char* label)
{
    FILE *in, *out;
    char buf[3072];
    size_t n;
    long size;
    if (access(PERSIST_DIR "/incident-logging", F_OK)) return;
    in = fopen(path, "r");
    if (!in)
        return;
    fseek(in, 0, SEEK_END);
    size = ftell(in);
    fseek(in, size > (long)sizeof(buf) ? size - (long)sizeof(buf) : 0, SEEK_SET);
    n = fread(buf, 1, sizeof(buf), in);
    fclose(in);
    plog_rotate();
    out = fopen(PERSIST_LOG, "a");
    if (!out)
        return;
    fprintf(out, "---- tail of %s ----\n", label);
    fwrite(buf, 1, n, out);
    if (n && buf[n - 1] != '\n')
        fputc('\n', out);
    fprintf(out, "---- end ----\n");
    fclose(out);
}

/* ---- incidents ----------------------------------------------------------------------------------------------------
 * Something went wrong: incident.sh (package folder) saves a snapshot (state, RAM log tails, our processes, the QNX
 * system log) to incidents/ and an INCIDENT line to events.log, so the logs can be pulled later from the Mac
 * (scripts/nbt_pull_logs.py) without anybody being connected when it happened. Detached (double fork: never blocks the
 * service, no zombie). The same kind is recorded at most once per min_gap_ms. */
static unsigned g_incident_session;

static void incident(const char* kind, const char* detail, long long min_gap_ms)
{
    static char kinds[8][24];
    static long long last[8];
    static unsigned nkinds;
    unsigned i;
    long long now = ms();
    pid_t p;
    if (access(PERSIST_DIR "/incident-logging", F_OK)) return;
    for (i = 0; i < nkinds; ++i)
        if (!strcmp(kinds[i], kind))
            break;
    if (i < nkinds && now - last[i] < min_gap_ms)
        return;
    if (i == nkinds && nkinds < 8)
        snprintf(kinds[nkinds++], sizeof(kinds[0]), "%s", kind);
    if (i < 8)
        last[i] = now;
    p = fork();
    if (p == 0) {
        if (fork() == 0) {
            char session[16];
            snprintf(session, sizeof(session), "%u", g_incident_session);
            setpgid(0, 0);
            execl("/bin/sh", "sh", PERSIST_DIR "/incident.sh", kind, session, detail ? detail : "", (char*)0);
            _exit(127);
        }
        _exit(0);
    }
    if (p > 0)
        while (waitpid(p, 0, 0) < 0 && errno == EINTR) {
        }
}

/* ---- child processes ------------------------------------------------------------------------------------------- */

typedef struct {
    pid_t pid; /* 0 = not running */
    int status;
    const char* name; /* args[0], for incident reports */
    pid_t started_pid;
    int adopted; /* not our child: nbt_decoder kept from the previous service run (keep_decoder) */
} Child;

/* pid of an nbt_decoder kept from the previous service run (keep_decoder): not our child, so it cannot be reaped */
static pid_t g_adopted;

/* 1 while the child runs; reaps it (pid = 0) once it has ended */
static int alive(Child* c)
{
    int s;
    pid_t r;
    if (!c->pid)
        return 0;
    if (c->adopted) {
        if (kill(c->pid, 0) == 0)
            return 1;
        c->pid = 0;
        c->adopted = 0;
        return 0;
    }
    do {
        r = waitpid(c->pid, &s, WNOHANG);
    } while (r < 0 && errno == EINTR);
    if (r < 0) {
        char d[112];
        snprintf(d, sizeof(d), "%s pid=%ld errno=%d", c->name, (long)c->pid, errno);
        plog_line("waitpid failed: %s", d, g_incident_session);
        c->status = -1;
        c->pid = 0;
        return 0;
    }
    if (r == c->pid) {
        c->pid = 0;
        c->status = s;
        /* died by a signal we did not send (end() uses SIGTERM, then SIGKILL): a crash (SIGSEGV, SIGABRT, ...) */
        if (WIFSIGNALED(s) && WTERMSIG(s) != SIGTERM && WTERMSIG(s) != SIGKILL) {
            char d[96];
            snprintf(d, sizeof(d), "%s died by signal %d", c->name ? c->name : "?", WTERMSIG(s));
            plog_line("CRASH %s", d, g_incident_session);
            incident("crash", d, 10000);
        }
        return 0;
    }
    return r == 0;
}

/* Stop a child and its whole process group, then SIGKILL after the caller's bounded grace. */
static void end_after(Child* c, long long grace_ms)
{
    long long until;
    if (!alive(c))
        return;
    kill(-c->pid, SIGTERM);
    until = ms() + grace_ms;
    while (alive(c) && ms() < until)
        usleep(20000);
    if (alive(c)) {
        char d[96];
        snprintf(d, sizeof(d), "%s pid=%ld did not stop after SIGTERM; sending SIGKILL", c->name, (long)c->pid);
        plog_line("child shutdown: %s", d, g_incident_session);
        kill(-c->pid, SIGKILL);
        while (!c->adopted && waitpid(c->pid, &c->status, 0) < 0 && errno == EINTR) {
        }
        if (c->pid == g_adopted)
            g_adopted = 0;
        c->pid = 0;
        c->adopted = 0;
    }
}

static void end(Child* c)
{
    end_after(c, 5000);
}

/* start args[0] in its own process group, stdin from input (or /dev/null), stdout+stderr to log (or /dev/null) */
static Child spawn(char* const args[], const char* input, const char* log)
{
    Child c = {0, -1, 0, 0, 0};
    c.name = args[0];
    c.pid = fork();
    if (!c.pid) {
        int fd;
        if (setpgid(0, 0))
            _exit(125);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        fd = open(input ? input : "/dev/null", O_RDONLY);
        if (fd < 0)
            _exit(126);
        dup2(fd, 0);
        if (fd > 2)
            close(fd);
        fd = open(log ? log : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0)
            _exit(126);
        dup2(fd, 1);
        dup2(fd, 2);
        if (fd > 2)
            close(fd);
        execv(args[0], args);
        _exit(127);
    }
    if (c.pid < 0)
        c.pid = 0;
    else {
        c.started_pid = c.pid;
        setpgid(c.pid, c.pid);
    }
    return c;
}

/* ---- status for the HMI page ------------------------------------------------------------------------------------ */

/* The private status.txt plus a world-readable copy /fs/ram3/nbt-aa-state ("state=..", "phone=0|1") for the HMI plugin
 * (aa_entry_plugin). Rewritten at least every 2 s while the service runs, so a stale file means "service down".
 * States: waiting_for_phone, several_devices, waiting_for_hmi, connecting, unsupported_device, replug_required,
 *         restart_required, starting_decoder, running, draining, stopped. */
static int g_phone_present;
static int g_reboot; /* reboot.required: the picture comes back only after a reboot (decoder_ready) */
static long long g_last_report;
static char g_last_state[32];

static void report(const char* state, unsigned session)
{
    FILE* f;
    if (!g_reboot && access("decoder.stuck", F_OK) == 0) {   /* nbt_decoder: picture gone until a reboot */
        int fd = open("reboot.required", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0)
            close(fd);
        g_reboot = 1;
        printf("[native] decoder.stuck: the picture needs a reboot\n");
    }
    f = fopen("status.tmp", "w");
    if (f) {
        fprintf(f, "pid=%d\nstate=%s\nsession=%u\nphone=%d\nreboot=%d\n", (int)getpid(), state, session,
                g_phone_present, g_reboot);
        fclose(f);
        rename("status.tmp", "status.txt");
    }
    f = fopen(HMI_STATE_FILE ".tmp", "w");
    if (f) {
        fprintf(f, "state=%s\nphone=%d\nsession=%u\nreboot=%d\n", state, g_phone_present, session, g_reboot);
        fclose(f);
        chmod(HMI_STATE_FILE ".tmp", 0644);
        rename(HMI_STATE_FILE ".tmp", HMI_STATE_FILE);
    }
    snprintf(g_last_state, sizeof(g_last_state), "%s", state);
    g_last_report = ms();
}

static void keep_reported(unsigned session)
{
    if (ms() - g_last_report >= 2000)
        report(g_last_state, session);
}

/* ---- phone detection --------------------------------------------------------------------------------------------- */

/* Generic phone detection (any Android phone, no list): every USB device except
 *   - the head unit's own devices: PEIKER telematics 2239:f004 (vendor 0x2239) is always on bus 0 address 1
 *   - Apple (0x05ac, no Android Auto), hubs (class 0x09), communication/HID/audio/mass-storage/video device classes
 *   - devices that already answered the AOA probe with "not supported" (ignored until they are unplugged)
 * is a candidate. Accessory mode is 18d1:2d00, or 18d1:2d01 with USB debugging on. Exactly one candidate is required. */
#define USB_VENDOR_PEIKER 0x2239
#define USB_VENDOR_APPLE 0x05ac
#define PHONE_CARPLAY 3 /* an iPhone while CarPlay mode is on: nbt_carplay takes it */

/* CarPlay mode (from valinet's fork): with nbt_carplay in the runtime directory, decoder mode and no carplay.off,
 * an Apple device is a candidate too; otherwise Apple devices are left alone as before */
static int g_carplay;
#define USB_VENDOR_GOOGLE 0x18d1
#define AOA_PRODUCT_ACCESSORY 0x2d00
#define AOA_PRODUCT_ACCESSORY_ADB 0x2d01
#define PHONE_NONE 0
#define PHONE_NORMAL 1    /* a candidate phone in its normal USB mode: has to be switched to accessory mode */
#define PHONE_ACCESSORY 2 /* already in Android Open Accessory mode: ready for the session */
#define PHONE_CARPLAY 3   /* an iPhone, CarPlay mode on: nbt_carplay takes it */

/* CarPlay mode (2026-11-23, docs/CARPLAY.md): with nbt_carplay in the runtime directory, decoder mode and no
 * carplay.off, an Apple device is a candidate too; otherwise Apple devices are left alone as before */
static int g_carplay;

typedef struct {
    int bus, addr;
    unsigned v, p; /* USB vendor and product id */
} UsbDev;

static UsbDev g_ignored[8];
static int g_ignored_n;

static int ignored(const UsbDev* u)
{
    int i;
    for (i = 0; i < g_ignored_n; ++i)
        if (g_ignored[i].bus == u->bus && g_ignored[i].addr == u->addr && g_ignored[i].v == u->v &&
            g_ignored[i].p == u->p)
            return 1;
    return 0;
}

static void ignore_dev(int bus, int addr, unsigned v, unsigned p)
{
    if (g_ignored_n < 8) {
        UsbDev u = {bus, addr, v, p};
        g_ignored[g_ignored_n++] = u;
    }
}

static unsigned found_v, found_p; /* vendor/product of the last normal-mode candidate (for NBT_PHONE_ID) */
static unsigned found_aoa;        /* product id of the last accessory-mode device (0x2d00 or 0x2d01) */

/* Parses the output of the QNX "usb" tool. Returns PHONE_NORMAL / PHONE_ACCESSORY with *bus / *device set when exactly
 * one candidate is present, else PHONE_NONE. Also updates g_phone_present (any candidate seen). */
static int find_phone(int* bus, int* device)
{
    FILE* f = popen("LD_LIBRARY_PATH=/lib:/usr/lib:/opt/sys/lib usb", "r");
    char line[256];
    int b = -1, result = 0, matches = 0, n = 0, cur = -1, overflow = 0, i, j;
    UsbDev dev[64];
    unsigned cls[64];
    int have_cls[64];
    if (!f)
        return 0;
    while (fgets(line, sizeof(line), f)) {
        int d;
        unsigned x;
        if (sscanf(line, "USB %d", &b) == 1) {
            cur = -1;
            continue;
        }
        if (sscanf(line, "Device Address : %d", &d) == 1) {
            cur = -1;
            if (b >= 0 && d > 0) {
                if (n < (int)(sizeof(dev) / sizeof(dev[0]))) {
                    cur = n++;
                    dev[cur].bus = b;
                    dev[cur].addr = d;
                    dev[cur].v = dev[cur].p = 0;
                    cls[cur] = 0;
                    have_cls[cur] = 0;
                } else {
                    overflow = 1;
                }
            }
            continue;
        }
        if (cur < 0)
            continue;
        if (sscanf(line, "Vendor : 0x%x", &x) == 1)
            dev[cur].v = x;
        else if (sscanf(line, "Product : 0x%x", &x) == 1)
            dev[cur].p = x;
        else if (!have_cls[cur] && sscanf(line, "Class : 0x%x", &x) == 1) {
            cls[cur] = x; /* the first Class line is the device class */
            have_cls[cur] = 1;
        }
    }
    pclose(f);

    /* forget ignored devices that are gone */
    for (i = 0; i < g_ignored_n;) {
        int seen = 0;
        for (j = 0; j < n; ++j)
            if (dev[j].bus == g_ignored[i].bus && dev[j].addr == g_ignored[i].addr && dev[j].v == g_ignored[i].v &&
                dev[j].p == g_ignored[i].p)
                seen = 1;
        if (seen)
            ++i;
        else
            g_ignored[i] = g_ignored[--g_ignored_n];
    }

    g_phone_present = 0;
    for (i = 0; i < n; ++i) {
        UsbDev* u = &dev[i];
        int type = PHONE_NONE;
        unsigned c = cls[i];
        if (!u->v || !u->p || u->v == USB_VENDOR_PEIKER || (u->v == USB_VENDOR_APPLE && !g_carplay))
            continue;
        /* audio, communication, HID, mass storage, hub, video */
        if (c == 0x01 || c == 0x02 || c == 0x03 || c == 0x08 || c == 0x09 || c == 0x0e)
            continue;
        if (u->v == USB_VENDOR_APPLE) {
            if (!ignored(u))
                type = PHONE_CARPLAY;
        } else if (u->v == USB_VENDOR_GOOGLE && (u->p == AOA_PRODUCT_ACCESSORY || u->p == AOA_PRODUCT_ACCESSORY_ADB))
            type = PHONE_ACCESSORY;
        else if (!ignored(u))
            type = PHONE_NORMAL;
        if (!type)
            continue;
        g_phone_present = 1;
        ++matches;
        *bus = u->bus;
        *device = u->addr;
        result = type;
        if (type == PHONE_NORMAL || type == PHONE_CARPLAY) {
            found_v = u->v;
            found_p = u->p;
        } else
            found_aoa = u->p;
    }
    if (overflow)
        return 0;
    return matches == 1 ? result : 0;
}

/* AOA START disconnects the normal-mode device. Wait through the empty/old-device/temporary-multiple window without
 * sending START twice. The only success criterion is one accessory-mode candidate from a fresh inventory scan. */
static int wait_for_accessory(int* bus, int* device, unsigned session)
{
    const long long deadline = ms() + 5000;
    for (;;) {
        const int inventory_type = find_phone(bus, device);
        const int action = aoa_reenumeration_action(stopping, inventory_type, PHONE_ACCESSORY, ms(), deadline);
        if (action == AOA_REENUMERATION_READY)
            return 1;
        if (action == AOA_REENUMERATION_STOPPED)
            return -1;
        if (action == AOA_REENUMERATION_FAILED)
            return 0;
        keep_reported(session);
        usleep(100000);
    }
}

/* ---- small helpers ------------------------------------------------------------------------------------------------ */

/* 1 if the file contains token on one of its lines */
static int log_has(const char* path, const char* token)
{
    FILE* f = fopen(path, "r");
    char l[256];
    int hit = 0;
    if (!f)
        return 0;
    while (!hit && fgets(l, sizeof(l), f))
        hit = strstr(l, token) != 0;
    fclose(f);
    return hit;
}

static int switch_log_action(const char* path)
{
    const int protocol_ok = log_has(path, "AOA_PROTOCOL_OK");
    const int unsupported = log_has(path, "AOA_PROTOCOL_UNSUPPORTED") ||
        log_has(path, "AOA_REQUEST id=51 index=0 result=0 status=02000004 ") ||
        log_has(path, "AOA_REQUEST id=51 index=0 result=0 status=01000000 ");
    return aoa_switch_action(protocol_ok, unsupported);
}

/* USB reset of the phone; log of the last one in reset.log. */
static void reset_phone(int bus, int device, int type, int n)
{
    char bus_text[16], device_text[16];
    char* args[] = {"./nbt_android_auto", "--reset", bus_text, device_text, 0};
    Child c;
    long long limit;
    snprintf(bus_text, sizeof(bus_text), "%d", bus);
    snprintf(device_text, sizeof(device_text), "%d", device);
    if (type == PHONE_ACCESSORY) {
        setenv("NBT_RESET_AOA", "1", 1);
        if (found_aoa == AOA_PRODUCT_ACCESSORY_ADB)
            setenv("NBT_AOA_PRODUCT", "2d01", 1);
        else
            unsetenv("NBT_AOA_PRODUCT");
    } else {
        char id[16];
        snprintf(id, sizeof(id), "%04x:%04x", found_v, found_p);
        setenv("NBT_PHONE_ID", id, 1);
        unsetenv("NBT_RESET_AOA");
    }
    printf("native_service: failed attempt, USB reset %d of 3 (bus %d device %d)\n", n, bus, device);
    c = spawn(args, 0, "reset.log");
    limit = ms() + 10000;
    while (alive(&c) && ms() < limit)
        usleep(100000);
    end(&c);
    unsetenv("NBT_RESET_AOA");
}

static void update_line(const char* text)
{
    FILE* f = fopen(UPDATE_LOG_FILE, "a");
    printf("[native] update: %s\n", text);
    if (f) {
        fprintf(f, "%s\n", text);
        fclose(f);
        chmod(UPDATE_LOG_FILE, 0644);
    }
}

/* "Install update from phone": the phone goes to accessory mode as NBT Updater instead of Android Auto and
 * nbt_android_auto --update takes the signed package from it (aa_update.c). One try per request; the phone is reset
 * afterwards so Android Auto comes back. */
static void phone_update(int bus, int device, int type, unsigned session)
{
    char bus_text[16], device_text[16], id[16];
    char* sw_args[] = {"./nbt_android_auto", "--switch-update", bus_text, device_text, 0};
    char* up_args[] = {"./nbt_android_auto", "--update", bus_text, device_text, 0};
    Child c;
    int reenumerated;
    report("connecting", session);
    if (type == PHONE_ACCESSORY) { /* still in Android Auto's accessory mode: back to its normal mode first */
        long long limit;
        update_line("Phone: leaving Android Auto");
        reset_phone(bus, device, type, 1);
        limit = ms() + 15000;
        while (!stopping && ms() < limit && (type = find_phone(&bus, &device)) != PHONE_NORMAL) {
            keep_reported(session);
            usleep(500000);
        }
        if (type != PHONE_NORMAL) {
            update_line("The phone did not come back: unplug it and plug it in again");
            unlink(UPDATE_REQUEST_FILE);
            return;
        }
    }
    snprintf(bus_text, sizeof(bus_text), "%d", bus);
    snprintf(device_text, sizeof(device_text), "%d", device);
    snprintf(id, sizeof(id), "%04x:%04x", found_v, found_p);
    setenv("NBT_PHONE_ID", id, 1);
    c = spawn(sw_args, 0, "update-switch.log");
    while (!stopping && alive(&c))
        usleep(100000);
    end(&c);
    if (switch_log_action("update-switch.log") != AOA_SWITCH_WAIT) {
        update_line("This phone did not switch to the updater: unplug it and try again");
        unlink(UPDATE_REQUEST_FILE);
        return;
    }
    reenumerated = wait_for_accessory(&bus, &device, session);
    if (reenumerated <= 0) {
        if (!reenumerated)
            update_line("The phone did not come back as NBT Updater: unplug it and try again");
        unlink(UPDATE_REQUEST_FILE);
        return;
    }
    snprintf(bus_text, sizeof(bus_text), "%d", bus);
    snprintf(device_text, sizeof(device_text), "%d", device);
    if (found_aoa == AOA_PRODUCT_ACCESSORY_ADB)
        setenv("NBT_AOA_PRODUCT", "2d01", 1);
    else
        unsetenv("NBT_AOA_PRODUCT");
    c = spawn(up_args, 0, "update.log");
    while (!stopping && alive(&c)) {
        keep_reported(session);
        usleep(200000);
    }
    end(&c);
    plog_line("update from the phone ended (%s)",
              c.status >= 0 && WIFEXITED(c.status) && WEXITSTATUS(c.status) == 0 ? "installed" : "not installed",
              session);
    unlink(UPDATE_REQUEST_FILE);
    /* out of the updater's accessory mode, so the phone comes back for Android Auto */
    reset_phone(bus, device, PHONE_ACCESSORY, 1);
}

/* read and discard everything currently in a non-blocking descriptor */
static void drain(int fd)
{
    char b[65536];
    while (read(fd, b, sizeof(b)) > 0) {
    }
}

/* split a line into at most max-1 space separated tokens in place (for the optional wal.args file) */
static int split(char* s, char** v, int max)
{
    int n = 0;
    char* p = s;
    while (*p && n < max - 1) {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        v[n++] = p;
        while (*p && *p != ' ')
            p++;
        if (*p)
            *p++ = 0;
    }
    v[n] = 0;
    return n;
}

/* center800: nbt_hwvideo hides the iDrive HMI window while Android Auto is in front; make sure it is visible again after
 * nbt_hwvideo ended (also after a crash or SIGKILL of it) */
static void hmi_visible(void)
{
    int r = system("LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib ./nbt_hwvideo --hmi-visible >/dev/null 2>&1");
    (void)r;
}

/* nbt_hwvideo for one session; viewport x,y,w,h on the 1280x480 display: centred (240,0) or left edge (0,0, iDrive
 * stays visible). restart > 0: a later attempt in the same session (own log file). */
static Child start_hwvideo(int center, int right, unsigned session, unsigned restart)
{
    char* args[] = {"./nbt_hwvideo", "--rows", "480", center ? "--viewport" : 0,
                    right ? "0,0,800,480" : "240,0,800,480", right ? "--keep-hmi" : 0, 0};
    char hwname[48];
    Child c;
    if (restart)
        snprintf(hwname, sizeof(hwname), "hwvideo-%u.%u.log", session, restart);
    else
        snprintf(hwname, sizeof(hwname), "hwvideo-%u.log", session);
    setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
    c = spawn(args, 0, hwname);
    setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
    return c;
}

static int start_video_chain(Child* http, Child* decoder, Child* frames, Child* hwv, Child* capture,
                             int hw, int wal, int center, int ana, int right, int res720, char** wargv,
                             unsigned session, unsigned generation)
{
    char *http_args[] = {"./fifo_http", "annexb.fifo", "http.ready", 0};
    char *frame_args[] = {"./native_frames", "--seconds", "0", "--fps", "3", 0};
    char *decoder_args[] = {"./decode_runner", "0", RUNTIME_DIR "/NmeCmdLine",
                            "http://127.0.0.1:18765/live.h264",
                            hw ? ((center || ana) ? "screencenter" : res720 ? "screen720" : "screen")
                               : RUNTIME_DIR "/raw.fifo", 0};
    char name[64];
    long long limit;
    unlink("http.ready");
    snprintf(name, sizeof(name), "fifo-http-%u.%u.log", session, generation);
    *http = spawn(http_args, 0, name);
    if (!hw) {
        snprintf(name, sizeof(name), "%s-%u.%u.log", wal ? "present" : "frames", session, generation);
        *frames = spawn(wal ? wargv : frame_args, "raw.fifo", name);
    }
    snprintf(name, sizeof(name), "decoder-%u.%u.log", session, generation);
    *decoder = spawn(decoder_args, 0, name);
    limit = ms() + 10000;
    while (!stopping && access("http.ready", F_OK) && alive(http) && alive(decoder) &&
           (hw || alive(frames)) && (!capture || alive(capture)) && ms() < limit) {
        keep_reported(session);
        usleep(100000);
    }
    if (stopping || access("http.ready", F_OK) || !alive(http) || !alive(decoder) ||
        (!hw && !alive(frames)) || (capture && !alive(capture)))
        return 0;
    if (hw && (!generation || access("/fs/ram3/nbt-aa-hidden", F_OK)))
        *hwv = start_hwvideo(center, right, session, generation);
    return 1;
}

static int video_recovery_failed(const char* token, unsigned generation, const char* stage, int error)
{
    printf("AA_VIDEO_RECOVERY session=%s generation=%u state=failed stage=%s errno=%d uptime_ms=%lld\n",
           token, generation, stage, error, ms());
    return 0;
}

static int recover_video_chain(Child* http, Child* decoder, Child* frames, Child* hwv, Child* capture,
                               int hw, int wal, int center, int ana, int right, int res720, char** wargv,
                               unsigned session, unsigned generation, const char* token, int guard)
{
    long long limit = ms() + 5000;
    unsigned seen;
    char state[32];
    int fifo, opened = 0;
    const char* bg_focus = getenv("NBT_AA_BG_FOCUS");
    printf("AA_VIDEO_RECOVERY session=%s generation=%u state=requested uptime_ms=%lld\n", token, generation, ms());
    if (!video_recovery_publish(NBT_VIDEO_CONTROL, token, generation, "pause"))
        return video_recovery_failed(token, generation, "request_pause", errno);
    while (!stopping && alive(capture) && ms() < limit) {
        if (video_recovery_read(NBT_VIDEO_STATUS, token, &seen, state, sizeof(state)) &&
            seen == generation && !strcmp(state, "paused"))
            break;
        keep_reported(session);
        usleep(100000);
    }
    if (stopping || !alive(capture) || ms() >= limit)
        return video_recovery_failed(token, generation, "await_pause", 0);
    end(hwv);
    end(http);
    end(decoder);
    end(frames);
    if (center)
        hmi_visible();
    drain(guard);
    fifo = open("annexb.fifo", O_RDONLY | O_NONBLOCK);
    if (fifo < 0)
        return video_recovery_failed(token, generation, "drain_fifo", errno);
    drain(fifo);
    close(fifo);
    if (!alive(capture) || stopping ||
        !start_video_chain(http, decoder, frames, hwv, capture, hw, wal, center, ana, right, res720, wargv,
                           session, generation))
        return video_recovery_failed(token, generation, "start_children", 0);
    if (!video_recovery_publish(NBT_VIDEO_CONTROL, token, generation, "ready"))
        return video_recovery_failed(token, generation, "publish_ready", errno);
    limit = ms() + 10000;
    while (!stopping && alive(capture) && alive(http) && alive(decoder) && (hw || alive(frames))) {
        if (video_recovery_read(NBT_VIDEO_STATUS, token, &seen, state, sizeof(state)) && seen == generation) {
            if (!strcmp(state, "running"))
                return 1;
            if (!strcmp(state, "failed") || !strcmp(state, "fault"))
                break;
            if (!strcmp(state, "opened") && !opened) {
                opened = 1;
                limit = ms() + 10000;
            }
        }
        if (opened && bg_focus && !strcmp(bg_focus, "1") && !access("/fs/ram3/nbt-aa-hidden", F_OK))
            limit = ms() + 10000;
        else if (ms() >= limit)
            break;
        keep_reported(session);
        usleep(100000);
    }
    return video_recovery_failed(token, generation, opened ? "await_idr" : "await_open", 0);
}

/* nbt_decoder outlives the service (2026-11-24): its car stream can be set up once per boot only. A second
 * nbt_decoder after a service restart got no picture: the window server kept the first stream's window (slog
 * "window 1024 ... already allocated", "buffer increment mismatch"), the car's decoder ran out of surfaces after 41
 * pictures (VideoDecode 0x80110053); without closing the stream first the head unit went down (car, unplug iPhone,
 * restart service, plug in). So the service leaves it running when it stops and the next one takes it over when its
 * arguments are the same: decoder.pid and decoder.argv in the runtime directory. */
static void argv_text(char* const* argv, const char* skip, char* out, size_t size)
{
    size_t n = 0;
    out[0] = 0;
    for (; *argv; ++argv) {
        int w;
        if (skip && !strcmp(*argv, skip))
            continue;
        w = snprintf(out + n, size - n, "%s%s", n ? " " : "", *argv);
        if (w < 0 || (size_t)w >= size - n)
            break;
        n += (size_t)w;
    }
}

/* pid is a running nbt_decoder: its command line from "pidin -p <pid> arg" (/proc/<pid>/exefile is not there on the car) */
static int is_decoder(pid_t pid)
{
    char cmd[48], line[256];
    int found = 0;
    FILE* p;
    if (pid <= 0 || kill(pid, 0) != 0)
        return 0;
    snprintf(cmd, sizeof(cmd), "pidin -p %d arg 2>/dev/null", (int)pid);
    p = popen(cmd, "r");
    if (!p)
        return 0;
    while (fgets(line, sizeof(line), p))
        if (atoi(line) == (int)pid && strstr(line, "nbt_decoder"))
            found = 1;
    pclose(p);
    return found;
}

/* at the start: the previous run's nbt_decoder taken over (same arguments) or ended (other arguments, no decoder mode) */
static void keep_decoder(Child* ndec, char** ndargv, int dmode)
{
    char want[400], want_cpu[400], had[400];
    int pid = 0;
    FILE* f = fopen("decoder.pid", "r");
    if (f) {
        if (fscanf(f, "%d", &pid) != 1)
            pid = 0;
        fclose(f);
    }
    had[0] = 0;
    f = fopen("decoder.argv", "r");
    if (f) {
        if (!fgets(had, sizeof(had), f))
            had[0] = 0;
        fclose(f);
        had[strcspn(had, "\n")] = 0;
    }
    if (is_decoder((pid_t)pid)) {
        ndec->pid = (pid_t)pid;
        ndec->adopted = 1;
        if (dmode) {   /* ndargv is set only in decoder mode */
            argv_text(ndargv, 0, want, sizeof(want));
            argv_text(ndargv, "--hw", want_cpu, sizeof(want_cpu));   /* it gave up on --hw (decoder.hwfail) */
            if (!strcmp(want, had) || !strcmp(want_cpu, had)) {
                printf("[native] nbt_decoder %d kept from the previous run\n", pid);
                return;
            }
        }
        printf("[native] nbt_decoder %d ended (%s): the picture may need a reboot\n", pid,
               dmode ? "other arguments" : "no decoder mode");
        end(ndec);
    }
    unlink("decoder.pid");
    unlink("decoder.argv");
}

/* decoder mode: nbt_decoder (started once, kept across sessions; again only if it ended), then up to 10 s until it
 * waits for a writer (http.ready). 1 = ready. */
static int decoder_ready(Child* ndec, char** ndargv, unsigned session)
{
    if (!alive(ndec)) {
        char ndecname[40];
        unlink("http.ready");
        if (access("decoder.hwfail", F_OK) == 0) {   /* nbt_decoder gave up on the hardware decoder */
            int k = 0, j = 0;
            for (; ndargv[k]; ++k)
                if (strcmp(ndargv[k], "--hw") != 0)
                    ndargv[j++] = ndargv[k];
            if (j != k)
                printf("[native] decoder.hwfail: nbt_decoder again without --hw\n");
            ndargv[j] = 0;
        }
        /* decoder.streamed (written by nbt_decoder with its car stream): one already had the stream in this boot, so
         * this one gets no picture until a reboot (iDrive's page asks for it: reboot=1 in the state file) */
        if (access("decoder.streamed", F_OK) == 0 && !g_reboot) {
            int fd = open("reboot.required", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0)
                close(fd);
            g_reboot = 1;
            printf("[native] nbt_decoder started again: the picture needs a reboot\n");
        }
        snprintf(ndecname, sizeof(ndecname), "nbt_decoder-%u.log", session);
        setenv("LD_LIBRARY_PATH", DECODER_LIBRARY_PATH, 1);
        *ndec = spawn(ndargv, 0, ndecname);
        setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
        if (ndec->pid) {
            char text[400];
            FILE* f = fopen("decoder.pid", "w");
            if (f) {
                fprintf(f, "%d\n", (int)ndec->pid);
                fclose(f);
            }
            f = fopen("decoder.argv", "w");
            if (f) {
                argv_text(ndargv, 0, text, sizeof(text));
                fprintf(f, "%s\n", text);
                fclose(f);
            }
        }
    }
    {
        long long limit = ms() + 10000;
        while (!stopping && access("http.ready", F_OK) && alive(ndec) && ms() < limit)
            usleep(100000);
    }
    return !access("http.ready", F_OK) && alive(ndec);
}

/* ---- session history ------------------------------------------------------------------------------------------------- */

/* Appends why a session (or its decoder) ended to a file that survives restarts and reboots: the tail of the session log
 * without the per-frame lines, the decoder statistics and what the stock media service logged about our stream.
 * Car 2026-11-11: the reason for a drop-out was lost again, the snapshot of the restart button only keeps the last
 * three session logs and 400 system log lines. The installer's "save diagnostic logs" fetches the file. */
#define HISTORY_FILE "/var/opt/hmi/data/rw/NbtAndroidAutoRT/sessions.log"

static void history(const char* what, unsigned session, const char* decoder_log, long seconds)
{
    char cmd[900];
    struct stat st;
    int r;
    if (!stat(HISTORY_FILE, &st) && st.st_size > 300000)
        rename(HISTORY_FILE, HISTORY_FILE ".1");
    snprintf(cmd, sizeof(cmd),
             "{ echo \"=== `date` %s session %u after %ld s\";"
             " grep -v -e 'Frame RX' -e ' Data: ' -e 'Streaming Media' -e '^.NAV' capture-%u.log | tail -25;"
             " echo '--- decoder'; tail -12 %s;"
             " echo '--- media service'; sloginfo | grep -e io-nme -e a2i | grep -v -e AVRCP -e 'no PTS' -e 'NmeGraph video' | tail -40; }"
             " >> " HISTORY_FILE " 2>&1",
             what, session, seconds, session, decoder_log);
    r = system(cmd);
    (void)r;
}

/* One kind of phone per start of the head unit (car 2026-11-24): an iPhone after an Android phone in the same
 * nbt_decoder ended the car's hardware decoder on its first pictures (1280x720 Baseline, then 1280x480 High), and the
 * decoder started in its place took the whole head unit down. decoder.picture is written by nbt_decoder with its
 * stream for the phone's picture; decoder.kind then names the kind of phone whose session it was. Both are in the
 * runtime directory (RAM), so they are gone after a restart of the head unit.
 * ponytail: the other kind is refused until then (page: "restart the NBT first"); a decoder that can change the stream
 * format inside one start would make this unnecessary. */
static void kind_note(const char* kind)
{
    FILE* f;
    if (access("decoder.picture", F_OK) != 0 || access("decoder.kind", F_OK) == 0)
        return;
    f = fopen("decoder.kind", "w");
    if (f) {
        fprintf(f, "%s\n", kind);
        fclose(f);
    }
}

/* 1 = another kind of phone had the decoder's picture stream in this start of the head unit */
static int kind_blocked(const char* kind)
{
    char had[16] = "";
    FILE* f = fopen("decoder.kind", "r");
    if (!f)
        return 0;
    if (!fgets(had, sizeof(had), f))
        had[0] = 0;
    fclose(f);
    had[strcspn(had, "\r\n")] = 0;
    return had[0] && strcmp(had, kind) != 0;
}

/* ---- main ------------------------------------------------------------------------------------------------------------ */

int main(int argc, char** argv)
{
    Child lease = {0, -1, 0, 0, 0};   /* accessory_window: keeps the stock USB stack from claiming the phone */
    Child http = {0, -1, 0, 0, 0};    /* fifo_http (or nbt_live_file in the old shadow mode) */
    Child decoder = {0, -1, 0, 0, 0}; /* decode_runner -> NmeCmdLine */
    Child frames = {0, -1, 0, 0, 0};  /* old modes only: native_frames (PNG) or nbt_wal_present */
    Child capture = {0, -1, 0, 0, 0}; /* nbt_android_auto --capture-video: the Android Auto session */
    Child knob = {0, -1, 0, 0, 0};    /* nbt_knob: iDrive controller -> input.fifo */
    Child hwv = {0, -1, 0, 0, 0};     /* nbt_hwvideo: shows the video window in front of iDrive */
    Child ndec = {0, -1, 0, 0, 0};    /* decoder mode: nbt_decoder, started once and kept across sessions */
    Child carplay = {0, -1, 0, 0, 0}; /* CarPlay mode: nbt_carplay, one per iPhone session */
    int carplay_failures = 0;
    int kept = 0; /* nbt_decoder left running for the next service run */
    Child sound = {0, -1, 0, 0, 0};   /* nbt_a2i_play (or nbt_aa_wms): media sound from audio.fifo, optional */
    (void)argv;
    int guard = -1, lock = -1, bus, device, type, attempts = 0, resets = 0;
    int recovered = 0; /* pid of a native_service whose stale lock we took over */
    long long absent_since = 0;
    int live = 0, wal = 0, gate = 0, hw = 0, res720 = 0, center = 0, ana = 0, right = 0, dmode = 0; /* mode switches */
    unsigned session = 0;
    char bus_text[16], device_text[16], shadow[200], walargs[160], *wargv[16], ndecargs[160], *ndargv[24];

    if (argc != 1 || geteuid() != 0 || chdir(RUNTIME_DIR))
        return 2;
    signal(SIGTERM, stopped);
    signal(SIGINT, stopped);
    signal(SIGPIPE, SIG_IGN);
    lock = acquire_service_lock(&recovered);
    if (lock < 0) {
        perror("native_service: cannot acquire service lock");
        return 2;
    }
    /* stale raw.fifo of a killed instance; annexb.fifo stays while a kept nbt_decoder waits on it */
    unlink("raw.fifo");
    plog_line("service start%s", 0, 0);
    if (recovered) {
        char d[64];
        snprintf(d, sizeof(d), "the previous native_service (pid %d) had died", recovered);
        incident("service-recovered", d, 0);
    }
    if ((mkfifo("annexb.fifo", 0600) && errno != EEXIST) || mkfifo("raw.fifo", 0600))
        goto done;
    /* keep a reader on raw.fifo open so a writer (shared Cinemo service in the old PNG mode) never gets SIGPIPE */
    guard = open("raw.fifo", O_RDONLY | O_NONBLOCK);
    if (guard < 0)
        goto done;
    fcntl(guard, F_SETFD, FD_CLOEXEC);

    /* ---- environment for nbt_android_auto and the NBT-AAD core (read by the children) ---- */
    setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
    setenv("NBT_AA_TLS_CERT", RUNTIME_DIR "/cert.pem", 1);
    setenv("NBT_AA_TLS_KEY", RUNTIME_DIR "/key.pem", 1);
    setenv("NBT_AA_TLS_CA", RUNTIME_DIR "/ca.pem", 1);
    setenv("NBT_AA_TLS_ALLOW_DATE_ERRORS", access(PKG_DIR "tls-allow-date-errors", F_OK) ? "0" : "1", 1);
    /* Any phone: the phone's certificate must chain to ca.pem = Google Automotive Link root (valid until 2044), the root
     * behind every Android Auto phone; validity and key usage are still checked. No per-app leaf pin any more (the OnePlus
     * leaf sha256:893145f5... would break with another phone or an Android Auto app update). peer.pin restores a pin. */
    setenv("NBT_AA_TLS_PEER", "chain", 1);
    {
        FILE* f = fopen("peer.pin", "r");
        char pin[80];
        if (f) {
            if (fgets(pin, sizeof(pin), f)) {
                size_t n = strlen(pin);
                while (n && (pin[n - 1] == '\n' || pin[n - 1] == '\r'))
                    pin[--n] = 0;
                if (n == 71 && !strncmp(pin, "sha256:", 7)) /* "sha256:" + 64 hex digits */
                    setenv("NBT_AA_TLS_PEER", pin, 1);
            }
            fclose(f);
        }
    }
    setenv("NBT_AA_CAPTURE_PREFIX", RUNTIME_DIR "/session", 1);
    setenv("NBT_AA_LIVE_FIFO", RUNTIME_DIR "/annexb.fifo", 1);
    setenv("NBT_AA_USB_RX_16K", access(PKG_DIR "usb-rx-16k", F_OK) == 0 ? "1" : "0", 1);
    /* identity the head unit reports to the phone in the service discovery response */
    setenv("NBT_SDR_IDENTITY", "1", 1);
    setenv("NBT_CAR_MAKE", "BMW", 1);
    setenv("NBT_CAR_MODEL", "F07", 1);
    /* Phone canvas 800x480 (NBT_VID_RES=1 in capture). The reference default insets 0,240,0,0 are meant for a 1280x720 canvas
     * and left the phone only the top 240 rows (vehicle 2026-11-06: picture in the upper half only). 0,180,0,0 leaves
     * 800x300 = the 8:3 shape of the 1280x480 display, stretched 1.6x both ways. Not overwritten when the caller sets it. */
    setenv("NBT_VID_INSETS", "0,180,0,0", 0);
    /* pad each H.264 access unit to 8 KB with a filler NAL so the decoder's byte buffers fill quickly (input lag) */
    setenv("NBT_AA_PAD", "8192", 0);
    /* access unit delimiter behind every picture (input lag, see aa_video_capture.cpp); off with the file aud.off */
    if (!access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/aud.off", F_OK))
        setenv("NBT_AA_AUD", "0", 1);
    /* SPS frame rate stays off (car 2026-11-12: ~10 s delay); sps.off kept for the binaries that had it on */
    if (!access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/sps.off", F_OK))
        setenv("NBT_AA_SPS_FPS", "0", 1);
    /* Video frame rate limit (aa_session.cpp, paced video acks): the stock player shows about 25 pictures/s, the
     * phone sends 30 while the map moves and the player fell behind until it was restarted (every ~65 s, car
     * 2026-11-12). Default 20/s; the file video.fps holds another number (0 = no limit). */
    {
        char fps[16] = "20";
        FILE* f = fopen("/var/opt/hmi/data/rw/NbtAndroidAutoRT/video.fps", "r");
        if (f) {
            if (!fgets(fps, sizeof(fps), f))
                strcpy(fps, "20");
            fclose(f);
            fps[strcspn(fps, "\r\n ")] = 0;
        }
        setenv("NBT_AA_VIDEO_FPS", fps, 1);
    }
    /* Flow control (2026-11-12): a picture is acked to the phone only after it went to the player (aa_video_capture.cpp,
     * AASession::setVideoAckGate), and fifo_http waits 10 s for a player that does not read instead of 2 s. Off with
     * the file video.gate.off. Optional test values: video.pad (bytes each picture is padded to, default 8192) and
     * http.stall (milliseconds fifo_http waits). */
    setenv("NBT_AA_VIDEO_GATE", access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/video.gate.off", F_OK) ? "1" : "0", 1);
    {
        static const char* const files[2][2] = {{"/var/opt/hmi/data/rw/NbtAndroidAutoRT/video.pad", "NBT_AA_PAD"},
                                                {"/var/opt/hmi/data/rw/NbtAndroidAutoRT/http.stall", "NBT_HTTP_STALL_MS"}};
        int i;
        for (i = 0; i < 2; ++i) {
            char value[16];
            FILE* f = fopen(files[i][0], "r");
            if (!f)
                continue;
            if (fgets(value, sizeof(value), f)) {
                value[strcspn(value, "\r\n ")] = 0;
                if (value[0] >= '0' && value[0] <= '9')
                    setenv(files[i][1], value, 1);
            }
            fclose(f);
        }
    }
    /* Media keys (skip from the steering wheel): declared to the phone unless the file mediakeys.off exists */
    if (access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/mediakeys.off", F_OK))
        setenv("NBT_SDR_MEDIA_KEYS", "1", 1);
    setenv("NBT_CAR_YEAR", "2014", 1);
    setenv("NBT_HU_MODEL", "HU_NBT", 1);
    set_audio_mode();
    /* USB IN may wait 8 s, followed by callback/abort grace and a bounded socket handoff. */
    setenv("NBT_RX_TIMEOUT_S", "15", 1);
    /* now playing (song / artist / state) for nbt_cluster's track line in the cluster / HUD */
    setenv("NBT_NOWPLAYING_FILE", RUNTIME_DIR "/nowplaying", 1);
    unlink("nowplaying");
    /* the car's master volume steers the Android Auto gain (nbt_knob -> "V" lines); aa-volume-off keeps 0 dB */
    setenv("NBT_AA_VOLUME", access(PKG_DIR "aa-volume-off", F_OK) ? "1" : "0", 1);
    /* the f6 main source is attenuated by the amplifier already: no software gain there unless aa-volume-main */
    setenv("NBT_AA_VOLUME_MAIN", access(PKG_DIR "aa-volume-main", F_OK) ? "0" : "1", 1);
    /* the phone is asked not to draw clock, signal and battery in its rail (iDrive shows its own); rail-show keeps them */
    setenv("NBT_RAIL_HIDE", access(PKG_DIR "rail-show", F_OK) ? "all" : "none", 0);

    /* ---- mode switches (files in the runtime directory) ---- */
    /* Old experimental mode: if shadow.path names a file under /fs/usb0/, nbt_live_file shadows that file with the live
     * H.264 stream so the STOCK USB video player plays it (experiments/usb-file-overlay). In that mode fifo_http,
     * native_frames and decode_runner are not started. Without shadow.path nothing changes. */
    shadow[0] = 0;
    {
        FILE* f = fopen("shadow.path", "r");
        if (f) {
            if (fgets(shadow, sizeof(shadow), f)) {
                size_t n = strlen(shadow);
                while (n && (shadow[n - 1] == '\n' || shadow[n - 1] == '\r' || shadow[n - 1] == ' '))
                    shadow[--n] = 0;
                if ((strncmp(shadow, "/fs/usb0/", 9) && strncmp(shadow, "/fs/pfs0/", 9)) || n <= 9)
                    shadow[0] = 0;
            }
            fclose(f);
        }
    }
    live = shadow[0] != 0;
    /* Old experimental mode: if wal.args exists, nbt_wal_present (decoded picture as a WAL sprite in front of the HMI,
     * arguments from that file, may be empty) replaces native_frames (experiments/wal-overlay; crashed the car). */
    walargs[0] = 0;
    {
        FILE* f = fopen("wal.args", "r");
        if (f) {
            wal = 1;
            if (fgets(walargs, sizeof(walargs), f)) {
                size_t n = strlen(walargs);
                while (n && (walargs[n - 1] == '\n' || walargs[n - 1] == '\r'))
                    walargs[--n] = 0;
            }
            fclose(f);
        }
    }
    if (wal) {
        wargv[0] = "./nbt_wal_present";
        split(walargs, wargv + 1, 15);
    }
    gate = access("gate.mode", F_OK) == 0;
    /* Hardware video mode (hw.mode, car-proven path 2026-11-07): the decoder renders into the stock video window
     * (decode_runner "screen"), nbt_hwvideo asks VideoApp for the video connection and shows it in front of iDrive.
     * No YUV FIFO, no RGBA conversion, no WAL sprites. Takes precedence over wal.args. */
    hw = access("hw.mode", F_OK) == 0 && access("nbt_hwvideo", X_OK) == 0;
    /* res720 (hardware mode only): the phone sends 1280x720 and draws into rows 0..479 (1280x480, the display shape);
     * the decoder crops these rows. Sharper vertically than 800x300; the capture stays 800x480. */
    res720 = hw && access("res720", F_OK) == 0;
    if (res720) {
        setenv("NBT_VID_RES", "2", 1);
        setenv("NBT_VID_INSETS", "0,240,0,0", 1);
    }
    /* center800 (hardware mode only, wins over res720; user request 2026-11-08): the phone draws the whole 800x480 canvas,
     * shown 1:1 in the middle of the 1280x480 display (black bars of 240 px left and right). No scaling at all: as sharp as
     * the video path allows (the capture is 800x480 anyway), instead of 800x300 stretched 1.6x both ways. */
    center = hw && access("center800", F_OK) == 0;
    /* split800 (user idea 2026-11-08): same 1:1 picture at the LEFT edge (0..799); iDrive stays visible on the right
     * 480 px, exactly where its own split screen (480x480 windows) sits. This is the "16:9" mode of the HMI page. */
    right = hw && !center && access("split800", F_OK) == 0;
    if (right)
        center = 1;
    if (center) {
        res720 = 0;
        setenv("NBT_VID_RES", "1", 1);
        setenv("NBT_VID_INSETS", "0,0,0,0", 1);
    }
    /* anamorph (hardware mode only, user idea 2026-11-08): the phone is told that the pixels are 1.6x wider than tall
     * (VideoConfig pixel_aspect_ratio_e4 = 16000) and draws its whole 800x480 canvas squeezed horizontally; the GPU
     * stretches 800 -> 1280 only horizontally, so the picture fills the display with 480 instead of 300 rows.
     * This is the "wide" mode of the HMI page. */
    ana = hw && !center && access("anamorph", F_OK) == 0;
    if (ana) {
        res720 = 0;
        setenv("NBT_VID_RES", "1", 1);
        setenv("NBT_VID_INSETS", "0,0,0,0", 1);
        setenv("NBT_VID_PAR", "16000", 0);
    }
    /* decoder mode (optional, 2026-11-18): the picture is decoded and shown by nbt_decoder (src/android_auto/decoder:
     * FFmpeg H.264 on the CPU, shown through the car's INvVideo in iDrive's EARLYVIDEO window). Replaces fifo_http +
     * Cinemo (decode_runner) + nbt_hwvideo for each session; the window hides itself while /fs/ram3/nbt-aa-hidden
     * exists. Whole 800x480 canvas: full width (anamorph, stretched to 1280x480) or, with split800, 1:1 in an 800x480
     * window (--size 800x480) so iDrive's split screen stays visible on the right. center800 is not offered here.
     * decoder.60fps: ask the phone for 60 fps (NBT_VID_FPS) and configure the car's stream for 60 (--fps 60). decoder.args: extra
     * arguments for nbt_decoder (one line, after ours). */
    dmode = hw && access("decoder.mode", F_OK) == 0 && access("nbt_decoder", X_OK) == 0;
    if (dmode) {
        int n = 0;
        const int gsplit = right;
        const int want60 = access("decoder.60fps", F_OK) == 0;
        /* decoder.720 (full screen, default since 2026-11-23: nbt-aa-boot.sh writes it unless $P/decoder.800): the phone draws a 1280x720 canvas with its interface in the top
         * 480 rows (inset 0,240,0,0, as NBT-AAD's own default for this panel) and nbt_decoder shows those rows 1:1:
         * sharp, instead of 800x480 stretched 1.6x horizontally. 2.4x the pixels to decode on the CPU. */
        const int sharp = !gsplit && access("decoder.720", F_OK) == 0;
        center = right = res720 = 0;
        ana = !gsplit && !sharp;
        setenv("NBT_VID_RES", sharp ? "2" : "1", 1);
        setenv("NBT_VID_INSETS", sharp ? "0,240,0,0" : "0,0,0,0", 1);
        if (gsplit || sharp)
            unsetenv("NBT_VID_PAR");
        else
            setenv("NBT_VID_PAR", "16000", 0);
        if (want60)
            setenv("NBT_VID_FPS", "60", 1);
        ndargv[n++] = "./nbt_decoder";
        ndargv[n++] = "--input";
        ndargv[n++] = "annexb.fifo";
        ndargv[n++] = "--ready";
        ndargv[n++] = "http.ready";
        if (gsplit) {
            ndargv[n++] = "--size";
            ndargv[n++] = "800x480";
        }
        if (sharp) {
            ndargv[n++] = "--rows";
            ndargv[n++] = "480";
        }
        /* decoder.hw (test 2026-11-22): the car's own hardware H.264 decoder; decoder.hwfail (written by nbt_decoder
         * when it gave up on it) turns it off until the next boot */
        if (access("decoder.hw", F_OK) == 0) {
            if (access("decoder.hwfail", F_OK) == 0)
                printf("[native] decoder.hw: off until the next boot (decoder.hwfail)\n");
            else
                ndargv[n++] = "--hw";
        }
        if (want60) {
            ndargv[n++] = "--fps";
            ndargv[n++] = "60";
        }
        ndargv[n] = 0;
        {
            FILE* f = fopen("decoder.args", "r");
            if (f) {
                if (fgets(ndecargs, sizeof(ndecargs), f)) {
                    size_t k = strlen(ndecargs);
                    while (k && (ndecargs[k - 1] == '\n' || ndecargs[k - 1] == '\r'))
                        ndecargs[--k] = 0;
                    split(ndecargs, ndargv + n, 24 - n);
                }
                fclose(f);
            }
        }
    }

    keep_decoder(&ndec, ndargv, dmode);
    g_reboot = access("reboot.required", F_OK) == 0;   /* RAM: until the next boot */

    g_carplay = dmode && access("nbt_carplay", X_OK) == 0 && access("carplay.off", F_OK) != 0;
    if (g_carplay)
        printf("[native] CarPlay mode: an iPhone starts nbt_carplay\n");

    /* ---- processes that run for the whole service life ---- */
    if (live) {
        char* args[] = {"./nbt_live_file", "--path", shadow, "--fifo", "annexb.fifo", "--ready", "http.ready",
                        "--seconds", "0", 0};
        unlink("http.ready");
        http = spawn(args, 0, "live_file.log");
        {
            long long limit = ms() + 5000;
            while (!stopping && access("http.ready", F_OK) && alive(&http) && ms() < limit)
                usleep(100000);
        }
        if (access("http.ready", F_OK) || !alive(&http))
            goto done;
    }
    {
        char* args[] = {"./accessory_window", "--owned-window", 0};
        lease = spawn(args, 0, "window.log");
    }
    usleep(500000);
    if (!alive(&lease))
        goto done;
    /* Optional iDrive controller (nbt_knob present): observe-only MOST client, writes key lines into input.fifo, which the
     * live AA session (nbt_android_auto --capture-video) reads. Runs for the whole service life, independent of sessions.
     * nbt_knob needs /opt/sys/lib (libsys_dsi_colibry.so.3 and its dependencies; car 2026-11-07: "Library cannot be found"
     * with the Cinemo library path), so it gets its own library path for the fork. */
    if (!access("nbt_knob", X_OK) && (!mkfifo("input.fifo", 0600) || errno == EEXIST)) {
        char* args[] = {"./nbt_knob", 0};
        /* steering-wheel voice button: a long press starts the Google Assistant while Android Auto is on screen (the
         * car's microphone goes to the phone, aa_mic); a short press stays with BMW's voice control.
         * NBT_PTT_ASSISTANT=0 leaves the long press to iDrive too. */
        setenv("NBT_PTT_ASSISTANT", "1", 0);
        setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
        knob = spawn(args, 0, "knob.log");
        setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
    }
    /* Optional media sound over USB (nbt_a2i_play present, 2026-11-11): the media audio sink (9) is offered to the phone,
     * the session writes its 48 kHz PCM into audio.fifo and nbt_a2i_play plays it through the head unit's media input.
     * Without the program the phone keeps playing over Bluetooth as before. */
    if (!access("nbt_a2i_play", X_OK) && (!mkfifo("audio.fifo", 0600) || errno == EEXIST)) {
        /* optional sound.args: "<endpoint> <channels>" instead of the program's default */
        static char sargs[80];
        char* sv[4];
        char* args[] = {"./nbt_a2i_play", "audio.fifo", 0, 0, 0};
        FILE* f = fopen("sound.args", "r");
        if (f) {
            if (fgets(sargs, sizeof(sargs), f)) {
                size_t n = strlen(sargs);
                while (n && (sargs[n - 1] == '\n' || sargs[n - 1] == '\r'))
                    sargs[--n] = 0;
                if (split(sargs, sv, 3) == 2) {
                    args[2] = sv[0];
                    args[3] = sv[1];
                }
            }
            fclose(f);
        }
        setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
        sound = spawn(args, 0, "sound.log");
        setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
        g_fifo_sound = sound.pid != 0;
    }

    /* Decoder mode right after boot (valinet's car, 2026-11-18, DECODER.md in his fork): a picture shown before iDrive is
     * up (it logs "MARKER HMIReady" at ~26 s; safe from about 34-40 s) stalls for good, every upload then waits its
     * full timeout. So the phone is not touched before 40 s of uptime and that marker; at 60 s it goes on anyway. */
    while (dmode && !stopping && ms() < 60000 &&
           (ms() < 40000 || system("sloginfo 2>/dev/null | grep -q 'MARKER HMIReady'") != 0)) {
        report("waiting_for_hmi", session);
        usleep(500000);
    }

    /* decoder mode at boot (car 2026-11-18): with the phone already plugged in, nbt_decoder started ~19 s after boot
     * (our plugin starts the service as soon as iDrive loads it) showed its first pictures from 23 s on, and from
     * ~26 s every upload waited 3 s (VideoFrame 0x800f0053) for good. At 26 s iDrive logs "MARKER HMIReady" and its
     * navigation guidance viewer attaches its views; started after that (phone plugged in later) it works.
     * Car 2026-11-26 (boots 20-24): sessions started at ~38 s, after HMIReady, stalled for good at ~53 s and the phone
     * dropped off USB at ~58 s, at the end of iDrive's start-up (APP_IPCE, SYS_SPEEDSTEP loaded, "STRT_MP: OPERATING
     * STATE REACHED::Normal"; 40 s in a quicker boot); sessions started after that ran fine. So right after boot the
     * phone is not touched until that line is in the system log, plus decoder.delay seconds (default 2). Later starts
     * (mode change, service restart) do not wait: after 120 s of uptime the check is skipped, and the wait ends at 90 s
     * at the latest. */
    if (dmode && ms() < 120000) {
        long grace = 2;
        FILE* f = fopen("decoder.delay", "r");
        if (f) {
            long v;
            if (fscanf(f, "%ld", &v) == 1 && v >= 0 && v <= 60)
                grace = v;
            fclose(f);
        }
        while (!stopping && ms() < 90000 &&
               system("sloginfo 2>/dev/null | grep -q 'OPERATING STATE REACHED::Normal'") != 0) {
            report("waiting_for_hmi", session);
            usleep(500000);
        }
        {
            long long until = ms() + grace * 1000;
            while (!stopping && ms() < until)
                usleep(100000);
        }
    }

    /* ---- one Android Auto session per loop pass ---- */
    while (!stopping && alive(&lease)) {
        char session_end[160] = "";
        char video_token[64];
        int video_started = 0;
        audio_route_cleanup();
        /* Optional HMI gate (file gate.mode in the runtime directory): the phone is only touched after the Android Auto
         * page in the HMI was opened, which creates /fs/ram3/nbt-aa-request (see src/idrive/aa_entry_plugin.cpp). */
        if (gate && access(HMI_REQUEST_FILE, F_OK) && access(UPDATE_REQUEST_FILE, F_OK)) {
            find_phone(&bus, &device);
            report("waiting_for_hmi", session);
            sleep(1);
            continue;
        }
        type = find_phone(&bus, &device);
        if (!type) {
            attempts = 0;
            /* gone for more than 10 s: really unplugged (a USB reset of ours only makes it vanish for a moment) */
            if (!absent_since)
                absent_since = ms();
            if (ms() - absent_since > 10000)
                resets = 0;
            report(g_phone_present ? "several_devices" : "waiting_for_phone", session);
            if (!access(UPDATE_REQUEST_FILE, F_OK) && access("/fs/ram3/nbt-aa-update.wait", F_OK)) {
                int fd = open("/fs/ram3/nbt-aa-update.wait", O_WRONLY | O_CREAT, 0644);
                if (fd >= 0)
                    close(fd);
                update_line(g_phone_present ? "More than one USB device: leave only the phone plugged in"
                                            : "Plug the phone into the car's USB port");
            }
            sleep(1);
            continue;
        }
        absent_since = 0;
        unlink("/fs/ram3/nbt-aa-update.wait");
        if (!access(UPDATE_REQUEST_FILE, F_OK) && type != PHONE_CARPLAY) {
            phone_update(bus, device, type, session);
            attempts = resets = 0;
            if (!stopping)
                sleep(2);
            continue;
        }
        /* An iPhone (CarPlay mode): nbt_carplay does everything itself (USB configuration, pairing, iAP2, AirPlay)
         * and writes the picture into annexb.fifo for nbt_decoder, as nbt_android_auto does; it ends when the iPhone is
         * unplugged or the session fails. Three short runs in a row: the iPhone is left alone until it is unplugged.
         * carplay.args: one line of extra arguments (e.g. --no-audio). */
        if (type == PHONE_CARPLAY) {
            static char cpargs[120];
            /* 30 pictures/s asked of the iPhone (JayJay's car 2026-11-24: at its 60 the car's decoder fell behind) */
            char* args[14] = {"./nbt_carplay", "--fps", "30", 0};
            char cpname[40];
            long long began;
            FILE* f;
            if (kind_blocked("carplay")) {
                report("restart_required", session);
                sleep(2);
                continue;
            }
            f = fopen("carplay.args", "r");
            if (f) {
                if (fgets(cpargs, sizeof(cpargs), f)) {
                    cpargs[strcspn(cpargs, "\r\n")] = 0;
                    split(cpargs, args + 3, 11);
                }
                fclose(f);
            }
            ++session;
            report("starting_decoder", session);
            if (!decoder_ready(&ndec, ndargv, session)) {
                report("connecting", session);
                sleep(2);
                continue;
            }
            snprintf(cpname, sizeof(cpname), "carplay-%u.log", session);
            unlink("/fs/ram3/nbt-aa-media");
            /* nbt_carplay plays into audio.fifo too when JayJay's sound program runs (cp_audio.c) */
            if (g_fifo_sound)
                setenv("NBT_AA_AUDIO_FIFO", RUNTIME_DIR "/audio.fifo", 1);
            else
                unsetenv("NBT_AA_AUDIO_FIFO");
            setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
            carplay = spawn(args, 0, cpname);
            setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
            report("running", session);
            began = ms();
            while (!stopping && alive(&carplay) && alive(&ndec)) {
                usleep(200000);
                kind_note("carplay");
                keep_reported(session);
            }
            report("draining", session);
            end(&carplay);
            if (ms() - began >= 60000)
                carplay_failures = 0;
            else if (++carplay_failures >= 3) {
                printf("[native] nbt_carplay ended early 3 times: the iPhone is left alone until it is unplugged\n");
                if (find_phone(&bus, &device) == PHONE_CARPLAY)   /* its address after the CarPlay re-connect */
                    ignore_dev(bus, device, found_v, found_p);
                carplay_failures = 0;
            }
            if (!stopping)
                sleep(2);
            continue;
        }
        /* The last attempt failed (user 2026-11-12: after "Restart Android Auto" the phone often did not come back until
         * it was replugged): reset its USB port, the software version of pulling the cable, and try again. "Reconnect the
         * phone" only after 3 resets in a row; a real unplug (> 10 s) or a good session starts the count again. */
        if (attempts > 0) {
            if (resets >= 3) {
                report("replug_required", session);
                g_incident_session = session;
                incident("replug", "3 USB resets did not bring the phone back", 600000);
                sleep(2);
                continue;
            }
            ++resets;
            report("connecting", session);
            reset_phone(bus, device, type, resets);
            attempts = 0;
            sleep(3);
            continue;
        }

        /* step 2: switch a normal-mode phone to accessory mode; it then reappears as 18d1:2d00/2d01 */
        if (type == PHONE_NORMAL) {
            Child sw;
            char* args[] = {"./nbt_android_auto", "--switch-aa", bus_text, device_text, 0};
            char id[16];
            report("connecting", session);
            snprintf(id, sizeof(id), "%04x:%04x", found_v, found_p);
            setenv("NBT_PHONE_ID", id, 1);
            snprintf(bus_text, sizeof(bus_text), "%d", bus);
            snprintf(device_text, sizeof(device_text), "%d", device);
            sw = spawn(args, 0, "switch.log");
            while (!stopping && alive(&sw))
                usleep(100000);
            end(&sw);
            if (stopping)
                break;
            /* Only ignore devices that actually refused GET_PROTOCOL (unsupported version, STALL, or short reply).
             * Transient attach/connect/USB errors before a definitive answer should retry instead of blacklisting. */
            {
                const int action = switch_log_action("switch.log");
                if (action == AOA_SWITCH_UNSUPPORTED) {
                    ignore_dev(bus, device, found_v, found_p);
                    report("unsupported_device", session);
                    sleep(1);
                    continue;
                }
                if (action == AOA_SWITCH_RETRY) {
                    ++attempts;
                    sleep(1);
                    continue;
                }
            }
            {
                const int reenumerated = wait_for_accessory(&bus, &device, session);
                if (reenumerated < 0)
                    break;
                if (!reenumerated) {
                    ++attempts;
                    continue;
                }
            }
        }

        /* step 3: the video chain for this session */
        if (dmode && kind_blocked("android")) {
            report("restart_required", session);
            sleep(2);
            continue;
        }
        report("connecting", session);
        ++attempts;
        ++session;
        snprintf(video_token, sizeof(video_token), "%ld-%u", (long)getpid(), session);
        unlink(NBT_VIDEO_CONTROL);
        unlink(NBT_VIDEO_STATUS);
        if (!live && !dmode)
            setenv("NBT_AA_VIDEO_SESSION", video_token, 1);
        else
            unsetenv("NBT_AA_VIDEO_SESSION");
        g_incident_session = session;
        report("starting_decoder", session);
        drain(guard);
        /* no leftover client of the shared io-nme from an earlier, abruptly ended session (only our own NmeCmdLine copy
         * exists: the stock player works through mme/io-media-cinemo, never NmeCmdLine) */
        if (hw) {
            int r = system("slay -f -Q -s TERM NmeCmdLine >/dev/null 2>&1");
            (void)r;
            usleep(500000);
            r = system("slay -f -Q -s KILL NmeCmdLine >/dev/null 2>&1");
            (void)r;
        }
        if (found_aoa == AOA_PRODUCT_ACCESSORY_ADB)
            setenv("NBT_AOA_PRODUCT", "2d01", 1);
        else
            unsetenv("NBT_AOA_PRODUCT");
        if (dmode)
            /* nbt_decoder reads the FIFO itself and creates http.ready when it waits for a writer. It is started once
             * and kept for the following sessions (a closed FIFO only ends that session's stream): car
             * 2026-11-18/19, starting and killing it for every session froze the whole iDrive display when the phone
             * was plugged in again (once "NO SIGNAL" and an iDrive restart). Started again only if it ended. */
            video_started = decoder_ready(&ndec, ndargv, session);
        else if (!live)
            video_started = start_video_chain(&http, &decoder, &frames, &hwv, NULL, hw, wal, center, ana, right,
                                              res720, wargv, session, 0);

        /* step 4: the Android Auto session itself (old live mode: nbt_live_file, kept in 'http', runs all the time) */
        if (!stopping && (live ? alive(&http) : video_started)) {
            char* args[] = {"./nbt_android_auto", "--capture-video", bus_text, device_text, 0};
            int previous_knob_mode = audio_knob_mode;
            set_audio_mode(); /* again per session: a failed audio route falls back to Bluetooth */
            if (previous_knob_mode != audio_knob_mode && knob.pid) {
                char* knob_args[] = {"./nbt_knob", 0};
                end(&knob);
                audio_route_cleanup_impl(1);
                set_audio_mode();
                setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
                knob = spawn(knob_args, 0, "knob.log");
                setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
            }
            snprintf(bus_text, sizeof(bus_text), "%d", bus);
            snprintf(device_text, sizeof(device_text), "%d", device);
            {
                char capname[40];
                snprintf(capname, sizeof(capname), "capture-%u.log", session);
                /* /opt/sys/lib last: liba2i_client.so (A2I audio output) and what it links */
                setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH ":/opt/sys/lib", 1);
                unlink("/fs/ram3/nbt-aa-media"); /* the phone's media state, written anew by this session */
                capture = spawn(args, 0, capname);
                setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
            }
            report("running", session);
            {
                long long began = ms(), last_hwv = ms(), last_persist = ms();
                unsigned hwv_restarts = 0;
                unsigned video_generation = 0;
                long long last_video_recovery = 0;
                int recovery_failed = 0;
                int update_requested = 0;
                const Child* ended = NULL;
                const char* phone = getenv("NBT_PHONE_ID");
                char detail[112];
                snprintf(detail, sizeof(detail), "phone=%s capture_pid=%ld http_pid=%ld decoder_pid=%ld",
                         phone ? phone : "unknown", (long)capture.started_pid, (long)http.started_pid, (long)decoder.pid);
                plog_line("session running (%s)", detail, session);
                while (!stopping) {
                    if (!alive(&capture))
                        ended = &capture;
                    else if (dmode && !alive(&ndec))
                        ended = &ndec;
                    else if (!dmode && !alive(&http))
                        ended = &http;
                    else if (!live && !dmode && !alive(&decoder))
                        ended = &decoder;
                    else if (!live && !dmode && !hw && !alive(&frames))
                        ended = &frames;
                    if (!live && !dmode && alive(&capture)) {
                        unsigned seen;
                        char state[32];
                        int writer_fault = video_recovery_read(NBT_VIDEO_STATUS, video_token, &seen, state,
                                                               sizeof(state)) &&
                                           seen == video_generation && !strcmp(state, "fault");
                        if ((ended && ended != &capture) || writer_fault) {
                            printf("AA_VIDEO_RECOVERY session=%s generation=%u cause=%s pid=%ld status=%d "
                                   "uptime_ms=%lld\n", video_token, video_generation,
                                   ended ? ended->name : "fifo_peer", ended ? (long)ended->started_pid : 0L,
                                   ended ? ended->status : -1, ms());
                            if ((last_video_recovery && ms() - last_video_recovery < 10000) ||
                                !recover_video_chain(&http, &decoder, &frames, &hwv, &capture, hw, wal, center,
                                                     ana, right, res720, wargv, session, ++video_generation,
                                                     video_token, guard)) {
                                recovery_failed = 1;
                                break;
                            }
                            last_video_recovery = ms();
                            ended = NULL;
                            continue;
                        }
                    }
                    if (ended)
                        break;
                    if (!access(UPDATE_REQUEST_FILE, F_OK)) { /* "Install update from phone": this session ends */
                        update_requested = 1;
                        break;
                    }
                    if (dmode)
                        kind_note("android");
                    usleep(200000);
                    keep_reported(session);
                    /* "connected, but no picture": nbt_hwvideo gives up (exit 5) when VideoApp never acknowledged the
                     * video connection, or it died. The session and the phone are fine, so only the picture side is
                     * started again (at most every 10 s, 6 times per session) instead of leaving a black page that
                     * only a restart fixed. */
                    /* only while the Android Auto page is on screen: every start takes VideoApp's sink (StopVideo, Set
                     * source 0x16), which would interrupt the reverse camera or a DVD that made it give up */
                    if (hw && !live && !dmode && !alive(&hwv) && hwv_restarts < 6 && ms() - last_hwv >= 10000 &&
                        access("/fs/ram3/nbt-aa-hidden", F_OK)) {
                        char line[64];
                        snprintf(line, sizeof(line), "%d",
                                 hwv.status >= 0 && WIFEXITED(hwv.status) ? WEXITSTATUS(hwv.status) : -1);
                        plog_line("nbt_hwvideo ended (exit %s): starting it again", line, session);
                        incident("no-picture", line, 60000);
                        hwv = start_hwvideo(center, right, session, ++hwv_restarts);
                        last_hwv = ms();
                    }
                    if (!unlink("stall")) { /* session saw no video for 15 s while the page was on screen */
                        plog_line("FREEZE no video for 15 s while Android Auto was on screen%s", 0, session);
                        incident("freeze", "no video frame for 15 s while the Android Auto page was on screen", 300000);
                    }
                    if (ms() - last_persist >= 300000) {
                        last_persist = ms();
                        plog_line("session still running%s", 0, session);
                    }
                }
                if (recovery_failed) {
                    snprintf(detail, sizeof(detail), "video recovery failed generation=%u", video_generation);
                } else if (ended) {
                    const char* outcome = "status unavailable";
                    int code = -1;
                    if (ended->status >= 0 && WIFEXITED(ended->status)) {
                        outcome = "exit";
                        code = WEXITSTATUS(ended->status);
                    } else if (ended->status >= 0 && WIFSIGNALED(ended->status)) {
                        outcome = "signal";
                        code = WTERMSIG(ended->status);
                    }
                    snprintf(detail, sizeof(detail), "%s ended after %llds, pid=%ld %s=%d",
                             ended->name ? ended->name : "unknown child", (ms() - began) / 1000,
                             (long)ended->started_pid, outcome, code);
                } else if (update_requested) {
                    snprintf(detail, sizeof(detail), "ended for the update from the phone after %llds",
                             (ms() - began) / 1000);
                } else {
                    snprintf(detail, sizeof(detail), "service stopping after %llds, signal=%d", (ms() - began) / 1000,
                             (int)stopping);
                }
                snprintf(session_end, sizeof(session_end), "%s, picture restarts %u", detail, hwv_restarts);
                plog_line("session end: %s", session_end, session);
                plog_tail("/fs/ram3/nbt-aa-plugin.log", "HMI plugin log");
                {
                    char decname[64];
                    if (dmode)
                        snprintf(decname, sizeof(decname), "`ls -t nbt_decoder-*.log | sed 1q`");
                    else
                        snprintf(decname, sizeof(decname), "decoder-%u.%u.log", session, video_generation);
                    history("end of", session, decname, (long)((ms() - began) / 1000));
                }
                /* a session that ran for a minute was a good one: its end is not a failed attempt (review 2026-11-09:
                 * the counter was only reset by unplugging, so the third normal session end of a drive showed
                 * "replug the phone") */
                if (ms() - began >= 60000)
                    attempts = resets = 0;
            }
        }

        /* step 5: tear the chain down (video window first, so iDrive is visible again) */
        report("draining", session);
        end(&hwv);
        if (center)
            hmi_visible();
        /* An OUT transfer plus its packet terminator can each take the bounded USB wait. The capture observes the
         * signal, cancels outstanding URBs and joins first, so allow that path to finish rather than SIGKILLing the
         * process while io-usb still owns a callback. */
        end_after(&capture, 10000);
        if (*session_end && !stopping && access(UPDATE_REQUEST_FILE, F_OK))
            incident("session-end", session_end, 30000);
        audio_route_cleanup();
        if (!live)
            end(&http);
        {
            long long limit = ms() + 3000;
            while (alive(&decoder) && ms() < limit)
                usleep(20000);
        }
        end(&decoder);
        {
            long long limit = ms() + 2000;
            while (alive(&frames) && ms() < limit)
                usleep(20000);
        }
        end(&frames);
        drain(guard);
        if (!live && !dmode)
            unlink("http.ready");
        /* Clear only the FIFO bytes left by this completed session (live mode: nbt_live_file owns the FIFO reader;
         * decoder mode: nbt_decoder keeps reading it). */
        if (!live && !dmode) {
            int fd = open("annexb.fifo", O_RDONLY | O_NONBLOCK);
            if (fd >= 0) {
                drain(fd);
                close(fd);
            }
        }
        if (!stopping)
            sleep(2);
    }

done:
    end(&carplay);
    /* nbt_decoder stays for the next service run (keep_decoder) */
    if (dmode && alive(&ndec))
        kept = 1;
    else
        end(&ndec);
    end(&hwv);
    if (center)
        hmi_visible();
    end_after(&capture, 10000);
    audio_route_cleanup();
    end(&http);
    end(&decoder);
    end(&frames);
    end(&knob);
    audio_route_cleanup_impl(1);
    end(&sound);
    end(&lease);
    unlink("input.fifo");
    unlink("audio.fifo");
    if (guard >= 0) {
        drain(guard);
        close(guard);
    }
    if (!kept && access("decoder.pid", F_OK) != 0) {   /* decoder.pid: not taken over yet (an early end) */
        unlink("annexb.fifo");
        unlink("http.ready");
    }
    unlink("raw.fifo");
    unlink("service.lock");
    close(lock);
    plog_line("service stop%s", 0, session);
    report("stopped", session);
    unlink(HMI_STATE_FILE);
    return 0;
}

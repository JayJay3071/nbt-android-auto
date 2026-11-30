// nbt_knob - iDrive controller -> Android Auto key events for the original NBT (in the installed package, car-proven
// since 2026-11-07).
//
// It registers one DSI client on the MOST server and receives COPIES of controller status messages.
// iDrive still receives the original events; selected controller and source commands are also sent.
// The MOST/DSI client and the decoder are the NBT-AAD reference code (src/android_auto/knob/ref, PolyForm Noncommercial,
// notices kept), adapted for this NBT: libsys_dsi_colibry.so.3, MOSTSubSystemIntel.DSYSMOSTServer 4.4.
//
// Mapping wanted by the user (2026-11-06):
//   turn            -> AA rotary (keycode 65536, delta)   = focus forward / back in Android Auto
//   tilt up/down/left/right -> DPAD_UP/DOWN/LEFT/RIGHT (19..22)
//   push            -> DPAD_CENTER (23)
//   BACK key        -> BACK (4)
//   MENU, OPTION, COM, MEDIA, NAV, MAP -> NOT forwarded: they stay with iDrive (they leave the Android Auto page)
// Each event is one text line written to the FIFO the AA session reads (nbt_android_auto --capture-video, live mode):
//   "R <keycode> <delta>\n"   or   "K <keycode> <1 down|0 up>\n"
// While /fs/ram3/nbt-aa-hidden exists (Android Auto page not on screen) presses are not forwarded; releases always are,
// so the phone never keeps a key held down.
//
// Split-screen mode (2026-11-12, user: "pressing BACK right after fixes it"): iDrive also sees every tilt RIGHT and puts its
// focus into the split screen (menu on the right), also in the full-width modes where the split screen is behind the
// picture. When a tilt right is released while Android Auto is on screen (any picture mode), nbt_knob answers it with a BACK sent to the HMI as if the controller had sent it (the one place this
// program sends anything). Car-tested with nbt_key: this controller speaks the older CCS protocol, E5/01 fkt C20 from
// 3002 to 2025, one event per message, [2] = message counter; the BACK copies the controller's addresses and continues
// its counter. Only for C20 controllers (C46/C47 ones: not implemented). The BACK arrives here too: it is not forwarded
// to the phone (600 ms window).
//
// Steering wheel roller (2026-11-12, user: phone audio over AUX, so the wheel's skip buttons did nothing): MOST FBlock
// 0x15 instance 02, op Status, src 3002, one byte each (car trace 2026-11-12, every message arrives twice, once per HMI
// receiver):
//   fkt C30  0x80 = one step up, 0x7e = one step down, 0x7f = no step (also sent with every press)
//   fkt C31  01 pressed, 00 released
// Startup NEXT (user 2026-11-17: once per start, Android Auto skipped to the next song; knob.log of that boot showed one
// WHEEL_UP ~30-60 s after start with nobody touching the roller): the first C30 after nbt_knob starts is a status
// report, not a turn, and is only taken as the baseline now; and only 0x80 / 0x7e count as one step (before, any value
// above / below 0x7f did). The raw value is logged.
// Phone list (user 2026-11-17: the roller also skipped songs while scrolling the contact list opened with the steering
// wheel phone button). Car trace 2026-11-17: the phone button = 15/02 fkt 400 (01 pressed, 00 released); nothing on MOST
// marks the list closing. So after the phone button the roller stays with iDrive until it has been still for
// NBT_LIST_HOLD_S seconds (default 4, the list's own timeout: user 2026-11-17, it closes 4 s after the last turn;
// every step inside the list restarts the time). 0 = off.
// Forwarded as Android Auto media keys, also while the Android Auto page is not on screen: up -> NEXT 87,
// down -> PREVIOUS 88, press -> PLAY_PAUSE 85. Override / switch off with NBT_WHEEL_UP / _DOWN / _PUSH = keycode / 0.
// iDrive still gets the roller too.
// 2026-11-13 (user): only while the audio source is AUX (the phone's audio); on Bluetooth / radio the roller is left to
// iDrive alone. Source from the C03 status below (asked for at start); still unknown = treated as AUX.
// NBT_WHEEL_AUX_ONLY=0: always forward, as before.
//
// Start at boot: once per boot, unless start-at-boot.off exists, request that the HMI shows Android Auto.
//
// Pause on source change (2026-11-12, user: phone audio over AUX; music should stop when iDrive switches away from AUX).
// Car trace 2026-11-12 (AUX -> Bluetooth -> AUX -> Radio -> AUX): on every source switch 100E sends FBlock 03 inst 00
// fkt C03 op Status to the HMI (and 2011 / 2038): first "00 00" (2 bytes, the old source off), then 5 bytes with the new
// source in byte 3: BB = AUX, C7 = Bluetooth audio, 01 = radio. When the source leaves AUX while Android Auto runs,
// nbt_knob sends PLAY_PAUSE (85) to the phone; when it comes back to AUX and that pause was ours, PLAY_PAUSE again.
// Not MEDIA_PAUSE 127 / MEDIA_PLAY 126: car 2026-11-13, after a 127 the phone dropped the session and reconnected; 85 is
// the key the steering wheel push has sent without trouble. Drawback: 85 toggles, so music that was already paused when
// AUX was left starts (unheard, the source is not AUX) and is paused again on the way back. So the key goes out only
// while the phone reports "playing": the session writes the phone's media state to /fs/ram3/nbt-aa-media (2 = playing,
// 3 = paused, car 2026-11-13; written by aa_video_capture.cpp); no file = unknown = as before.
// Current source at start (car 2026-11-17, nbt_key source): a Get of 03/00 C03 is refused (Error 05), but a
// notification registration with 100E (03/00 fkt 001 Set {01, our device id, 0C 03}) is answered at once with the
// current C03 status, and later switches come to us as well. nbt_knob registers whenever its MOST link comes up and
// clears the registration (02 ...) when it ends normally.
// Source switch (car 2026-11-17, nbt_key cm): 03/00 fkt 053 op StartResultAck to 100E, data {handle hi, handle lo,
// source hi, source lo}: "00 10 00 bb" switched the car to AUX (C03 to the HMI, then ResultAck "00 10"); with 2 or 3
// bytes 100E answers ErrorAck "06 01" (parameter 1 wrong). No HMI page change, the picture stays.
// Play -> AUX (user 2026-11-17): when the phone's media state changes to playing (2) while a session runs and the known
// source is not AUX, nbt_knob switches the source to AUX that way. Only on the change to "playing" (session start with
// autoplay, play on the phone / wheel / in Android Auto), so leaving AUX while music plays is not undone.
// NBT_PLAY_AUX=0 off.
// NBT_AUX_SOURCE = source byte of AUX (hex, default BB), NBT_AUX_PAUSE=0 off, NBT_AUX_RESUME=0 pause only.
// 2026-11-18: with Android Auto sound in the car (aa_media_out) native_service sets NBT_AUX_SOURCE=f6 (main source
// f6, io-amp input input_stereo_1): the legacy names above refer to f6. iDrive's own AUX stays factory.
// NAV while Android Auto is on screen (user 2026-11-18, instead of a long NAV press): the source is not AUX -> switch
// to AUX and start playback on the phone unless it already plays (or unless our earlier AUX-left pause is about to be
// undone by the back-to-AUX resume); the source is AUX -> PLAY_PAUSE (85) to the phone. The show request still goes
// out, because iDrive opens its navigation on NAV. NBT_NAV_AUDIO=0 off.
//
// usage: nbt_knob --probe                 only dlopen the DSI library and resolve its symbols (no connection)
//        nbt_knob [--seconds N] [--fifo PATH]   observe and forward (default FIFO /fs/ram3/nbt-aa-native/input.fifo)
// Environment: NBT_MOST_ROLE / NBT_MOST_MAJOR / NBT_MOST_MINOR, NBT_DSI_LIB, NBT_KNOB_INST, NBT_KNOB_CCS_INST,
//              NBT_KNOB_INVERT=1, NBT_KEY_<MENU|BACK|OPTIONS|COM|MEDIA|NAV|MAP>=keycode (0 = keep for iDrive)
#include "most/client.hpp"
#include "car/ccs_config.hpp"
#include "car/ccs_input.hpp"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#ifndef NBT_AA_STATE_FILE
#define NBT_AA_STATE_FILE "/fs/ram3/nbt-aa-state"
#endif
#ifndef NBT_AA_PROMPT_REQ
#define NBT_AA_PROMPT_REQ "/fs/ram3/nbt-aa-prompt"
#define NBT_AA_PROMPT_READY "/fs/ram3/nbt-aa-prompt-ready"
#endif

namespace {
volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }
const char* g_fifo = "/fs/ram3/nbt-aa-native/input.fifo";
int g_fd = -1;
pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
unsigned g_sent = 0, g_dropped = 0;

void forward(const char* line, size_t n) {
    // DSI callback thread: never block (non-blocking FIFO, a full or absent reader just drops the event)
    pthread_mutex_lock(&g_mx);
    if (g_fd < 0) g_fd = open(g_fifo, O_WRONLY | O_NONBLOCK);
    if (g_fd >= 0 && write(g_fd, line, n) == (ssize_t)n) ++g_sent;
    else {
        ++g_dropped;
        if (g_fd >= 0 && errno != EAGAIN) { close(g_fd); g_fd = -1; }
    }
    pthread_mutex_unlock(&g_mx);
}

long long nowMs() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

// --- BACK after a tilt right (split-screen mode), see the header ---
pthread_mutex_t g_backMx = PTHREAD_MUTEX_INITIALIZER;
uint16_t g_ccsSrc = 0, g_ccsDst = 0;   // addresses of the controller's last C20
// Controller messages in iDrive (HmiMain3D CHmiCCSController::onCCSPushButton, disassembled 2026-11-19): the counter is
// not checked for sequence. A C20 is dropped when its counter is ff or when the controller is not "alive" yet (no
// message since HMI start); either case marks it alive and makes iDrive send the rotary encoder config again. Other
// drops: sender / receiver not 01 / 1D, HMI power state not 3..5, key state unchanged (press while pressed).
// nbt_knob asks the controller for its counter at start (Get, E5/01 fkt C20, to 3002 from our own device), only to
// know whether the controller has sent anything yet (answer ff: nothing since boot).
uint16_t g_selfDev = 0;
bool g_counterKnown = false;
uint8_t g_ccsCounter = 0;              // its last counter
bool g_tiltRightDown = false;
bool g_backPending = false;            // tilt right released: the main loop sends BACK
long long g_ignoreBackUntil = 0;       // our own BACK coming back: not for the phone
// NAV on request (2026-11-19, parking assistant): switched off with its button while it had come up over Android Auto,
// iDrive stays on its inactive parking screen and ignores the HMI plugin's focus events there (car log: 5 events, none
// taken); the driver's NAV there brings Android Auto back (iDrive leaves the screen, our NAV handler sends the show
// request). The plugin creates /fs/ram3/nbt-aa-hmi-nav; nbt_knob sends one NAV (C20 hard key bit 0x20, as the
// controller would), which comes back here and is handled exactly like the driver's NAV.
bool g_navKeyPending = false;
// our own C20 (BACK guard, BACK, NAV) comes back here with our own device as its source (car 2026-11-19: 2032): while
// they can still come back, a C20 does not change the controller's addresses or counter
long long g_ownC20Until = 0;
// Our own NAV to iDrive (sendNavIfPending: after the parking assistant, iDrive's call screens) comes back to onKnob like
// the driver's. Car 2026-11-20: during a call (on another phone over Bluetooth) the call screen's NAV was taken for NAV
// in Android Auto, which toggled play / pause: the music paused for the call played again when the call was answered.
// Until this time a NAV is ours: the show request still, never the audio action.
volatile long long g_ownNavUntil = 0;
// BACK guard (2026-11-17, test): iDrive's BACK goes back in its history and leaves Android Auto; bringing the page back
// with a focus event per BACK made iDrive ignore the event after a burst (car log 2026-11-17, as on 2026-11-07). A BACK
// pressed while iDrive's focus is in the split screen only brings the focus back (car: our BACK after a tilt right).
// So on the driver's BACK press, while Android Auto is on screen, nbt_knob sends a tilt right (press + release) at once:
// if iDrive acts on the BACK release, the focus is in the split screen by then and BACK just returns it. Our own tilt
// is neither answered with a BACK nor sent to the phone. /fs/ram3/nbt-aa-guard tells the plugin to wait for it.
// NBT_BACK_GUARD=0 off. Car 2026-11-17: works (iDrive acts on the BACK release).
// Tilt left (2026-11-17, test): iDrive treats it as "back" too, but climbs one of the 8 nested hold levels per tilt (car
// log: level 7 -> 0, then the entry page and one hold event). The same guard on the tilt left press: if iDrive acts on
// the tilt release with its focus in the split screen, no level is used. NBT_TILT_GUARD=0 off.
// Car 2026-11-17: the focus went into the split screen (its options entry showed) and came back only sometimes, slowly.
// So the driver's tilt left release is now answered with a BACK, exactly like the tilt right fix: the focus returns at
// once. Our own tilt coming back (press, then release, within 300 ms) is recognised in order, so the driver's release
// is not mistaken for ours.
bool g_backGuard = true;
bool g_tiltGuard = true;
bool g_guardPending = false;
bool g_guardTiltLeft = false;          // the guard was for a tilt left: its release gets a BACK
int g_ownTiltStage = 0;                // our guard tilt coming back: 2 = its press next, 1 = its release next
long long g_ownTiltUntil = 0;
long long g_ignoreTiltUntil = 0;       // our tilt right: not for the phone (onKnob)

bool sessionRunning();
// the controller tricks (BACK guard, tilt left guard, BACK after tilt right) only while the Android Auto picture is on
// screen AND a phone session runs (user 2026-11-17: not in the Android Auto menus while no phone is connected)
bool aaActive() { return access("/fs/ram3/nbt-aa-hidden", F_OK) != 0 && sessionRunning(); }

void onC20(const nbt::most::View& m, void*) {
    if (m.len < 7) return;
    pthread_mutex_lock(&g_backMx);
    if (g_selfDev && m.dst == g_selfDev) {   // the answer to our Get: only its counter
        const bool fresh = !g_counterKnown;
        if (m.data[2] != 0xFF) { g_ccsCounter = m.data[2]; g_counterKnown = true; }
        pthread_mutex_unlock(&g_backMx);
        if (fresh) printf("[Knob] controller answered the Get (from %04X): counter %02x%s\n", m.src, m.data[2],
                          m.data[2] == 0xFF ? " (none)" : "");
        return;
    }
    const long long tm = nowMs();
    if (m.data[2] != 0xFF && tm >= g_ownC20Until) {
        g_ccsSrc = m.src; g_ccsDst = m.dst; g_ccsCounter = m.data[2]; g_counterKnown = true;
    }
    if (g_backGuard && m.data[5] == 0x00 && m.data[3] == 1 && (m.data[6] & 0x02) && tm >= g_ignoreBackUntil &&
        aaActive())
        g_guardPending = true;                                         // the driver's BACK press: tilt right now
    if (m.data[5] == 0x1D && g_ownTiltStage && tm < g_ownTiltUntil) {   // our own guard tilt coming back
        if (g_ownTiltStage == 2 && m.data[3] == 1 && m.data[4] == 2) { g_ownTiltStage = 1; pthread_mutex_unlock(&g_backMx); return; }
        if (g_ownTiltStage == 1 && m.data[3] == 0) { g_ownTiltStage = 0; pthread_mutex_unlock(&g_backMx); return; }
    }
    if (tm >= g_ownTiltUntil) g_ownTiltStage = 0;
    if (g_tiltGuard && m.data[5] == 0x1D && m.data[3] == 1 && m.data[4] == 8 && aaActive()) {
        g_guardPending = true;                                         // the driver's tilt left press: the same guard
        g_guardTiltLeft = true;
    } else if (m.data[5] == 0x1D && m.data[3] == 0 && g_guardTiltLeft) {
        g_guardTiltLeft = false;                                       // its release: BACK, as after a tilt right
        if (aaActive()) g_backPending = true;
    }
    if (m.data[5] == 0x1D && m.data[3] == 1 && m.data[4] == 2) g_tiltRightDown = true;
    else if (m.data[5] == 0x1D && m.data[3] == 0 && g_tiltRightDown) {
        g_tiltRightDown = false;
        if (aaActive()) g_backPending = true;   // Android Auto on screen
    }
    pthread_mutex_unlock(&g_backMx);
}

uint8_t nextCounter(uint8_t c) { c = (uint8_t)(c + 1); return c == 0xFF ? 0 : c; }   // 0xFF = "ignore" (firmware)

// hard key message as the controller sends it; sensor bit = slot of ccs_decoder.hpp (0x01 MENU, 0x02 BACK, ...)
nbt::most::Msg hardKeyMsg(uint16_t src, uint16_t dst, uint8_t counter, bool down, uint8_t bit) {
    nbt::most::Msg m;
    m.txType = 0; m.varTag = 1; m.varVal = 0;      // as nbt_hwvideo sends (vehicle-tested)
    m.dst = dst; m.src = src; m.fblock = 0xE5; m.inst = 0x01; m.fkt = 0xC20; m.opType = 0xC; m.hdrTag = 0xFFFFu;
    const uint8_t d[7] = { 0x01, 0x1D, counter, (uint8_t)(down ? 1 : 0), 0x00, 0x00, bit };
    m.data.assign(d, d + 7);
    return m;
}
// counter ff, status 3 (no change): dropped by iDrive, which marks the controller alive (see g_selfDev)
nbt::most::Msg rebaseMsg(uint16_t src, uint16_t dst) {
    nbt::most::Msg m = hardKeyMsg(src, dst, 0xFF, false, 0x00);
    m.data[3] = 0x03;
    return m;
}
nbt::most::Msg backMsg(uint16_t src, uint16_t dst, uint8_t counter, bool down) {
    return hardKeyMsg(src, dst, counter, down, 0x02);   // hard key, sensor BACK
}

// --- steering wheel roller -> media keys (see the header) ---
unsigned wheelKey(const char* name, unsigned dflt) {
    const char* v = getenv(name);
    return v && *v ? (unsigned)strtoul(v, 0, 10) : dflt;
}
unsigned g_wheelUp = 87, g_wheelDown = 88, g_wheelPush = 85;
bool g_wheelPushDown = false;     // under g_backMx (callback thread and main loop)
bool g_wheelPushLong = false;     // this press was long (handled), its release does nothing
long long g_wheelPushDownMs = 0;
int g_pushLongMs = 700;
uint16_t g_wheelLastFkt = 0;
uint8_t g_wheelLastVal = 0;
long long g_wheelLastMs = 0;

void wheelKeyLine(unsigned key, int down, const char* what) {
    char line[48];
    const int n = snprintf(line, sizeof(line), "K %u %d\n", key, down);
    if (n <= 0 || n >= (int)sizeof(line)) return;
    printf("[Wheel->AA] %s %s", what, line);
    forward(line, (size_t)n);
}

unsigned g_auxSource = 0xBB;
int g_lastSource = -1;          // -1 unknown until the first status, -2 no main source (empty table)
bool g_wheelAuxOnly = true;

bool wheelAllowed(const char* what) {
    if (!g_wheelAuxOnly || g_lastSource < 0 || g_lastSource == (int)g_auxSource) return true;
    printf("[Wheel] %s ignored: source %02X is not the Android Auto source %02X\n", what, g_lastSource, g_auxSource);
    return false;
}

long long g_listUntil = 0;      // roller for iDrive's phone list until then
unsigned g_listHoldMs = 4000;

void onVoiceButton(const nbt::most::View& m);   // below, with the audio source
void onWheel(const nbt::most::View& m, void*) {
    if (m.fkt == 0x512) { onVoiceButton(m); return; }                    // voice button (PTTButton1)
    if (m.fkt == 0x400 && m.len >= 1 && m.data[0] == 1 && g_listHoldMs) {   // phone button pressed
        const bool copy = g_listUntil - (nowMs() + g_listHoldMs) > -200;   // the same press, once per HMI receiver
        g_listUntil = nowMs() + g_listHoldMs;
        if (!copy) printf("[Wheel] phone button: roller stays with iDrive (phone list) until %u s without a turn\n", g_listHoldMs / 1000);
        return;
    }
    if (m.len < 1 || (m.fkt != 0xC30 && m.fkt != 0xC31)) return;
    const uint8_t v = m.data[0];
    const long long t = nowMs();
    // the same message once per HMI receiver, ~1 ms apart: take the first copy only
    if (m.fkt == g_wheelLastFkt && v == g_wheelLastVal && t - g_wheelLastMs < 40) return;
    g_wheelLastFkt = m.fkt; g_wheelLastVal = v; g_wheelLastMs = t;
    static bool seenC30 = false;
    if (m.fkt == 0xC30 && !seenC30) {
        seenC30 = true;
        printf("[Wheel] first roller status %02x after start: baseline only, no key\n", v);
        return;
    }
    if (nowMs() < g_listUntil) {                                         // scrolling iDrive's phone list
        if (m.fkt == 0xC30) g_listUntil = nowMs() + g_listHoldMs;
        printf("[Wheel] %s %02x: phone list open, not for the phone\n", m.fkt == 0xC30 ? "roller" : "push", v);
        return;
    }
    if (m.fkt == 0xC30) {
        if (v != 0x80 && v != 0x7e && v != 0x7f) printf("[Wheel] roller value %02x: not one step, ignored\n", v);
        const unsigned key = v == 0x80 ? g_wheelUp : v == 0x7e ? g_wheelDown : 0;
        if (!key || !wheelAllowed(v > 0x7f ? "WHEEL_UP" : "WHEEL_DOWN")) return;
        wheelKeyLine(key, 1, v > 0x7f ? "WHEEL_UP" : "WHEEL_DOWN");
        wheelKeyLine(key, 0, v > 0x7f ? "WHEEL_UP" : "WHEEL_DOWN");
    } else {
        // roller push (car 2026-11-23: 01 pressed, 00 released, 3.4 s apart when held; the roller reports 7f once a
        // second meanwhile). Short: play / pause on the release. Held NBT_PUSH_LONG_MS (700): the short-term average
        // speed on / off (wheelLongIfNeeded, main thread); its release does nothing then.
        pthread_mutex_lock(&g_backMx);
        if (v == 1 && !g_wheelPushDown) {
            g_wheelPushDown = true;
            g_wheelPushDownMs = t;
            g_wheelPushLong = false;
            pthread_mutex_unlock(&g_backMx);
            return;
        }
        if (v != 0 || !g_wheelPushDown) { pthread_mutex_unlock(&g_backMx); return; }
        g_wheelPushDown = false;
        const bool wasLong = g_wheelPushLong;
        pthread_mutex_unlock(&g_backMx);
        if (wasLong || !g_wheelPush || !wheelAllowed("WHEEL_PUSH")) return;
        wheelKeyLine(g_wheelPush, 1, "WHEEL_PUSH");
        wheelKeyLine(g_wheelPush, 0, "WHEEL_PUSH");
    }
}

// --- long roller push: short-term average speed (user 2026-11-23) ---
// Toggles /fs/ram3/nbt-aa-avgspeed (RAM). On: the file holds the start time (ms, monotonic) and nbt_decoder's trip
// computer box averages driving.speedActual from then on, shown on its title line; off: the file is removed.
void wheelLongIfNeeded() {
    pthread_mutex_lock(&g_backMx);
    const bool go = g_wheelPushDown && !g_wheelPushLong && nowMs() - g_wheelPushDownMs >= g_pushLongMs;
    if (go) g_wheelPushLong = true;
    pthread_mutex_unlock(&g_backMx);
    if (!go) return;
    const char* const file = "/fs/ram3/nbt-aa-avgspeed";
    if (unlink(file) == 0) { printf("[Wheel] long push: average speed off\n"); return; }
    const int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    char buf[32];
    const int n = snprintf(buf, sizeof(buf), "%lld\n", nowMs());
    if (write(fd, buf, (size_t)n) != n) printf("[Wheel] average speed file not written\n");
    close(fd);
    printf("[Wheel] long push: average speed on\n");
}

// --- pause / resume Android Auto when the audio source leaves / returns to AUX (see the header) ---
bool g_auxPause = true, g_auxResume = true;
bool g_wePaused = false;        // the last pause came from us (resume only then)

bool sessionRunning() {
    char buf[160];
    FILE* f = fopen(NBT_AA_STATE_FILE, "r");
    if (!f) return false;
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, "state=running") != 0;
}

int mediaState() {   // 2 = playing, 3 = paused, 0 = unknown
    FILE* f = fopen("/fs/ram3/nbt-aa-media", "r");
    if (!f) return 0;
    int st = 0;
    if (fscanf(f, "%d", &st) != 1) st = 0;
    fclose(f);
    return st;
}

// registers (set) / clears our notification for the source status with the source master 100E
bool sourceNotification(nbt::most::Client& most, bool set) {
    const uint16_t me = (uint16_t)most.deviceId();
    nbt::most::Msg m;
    m.txType = 0; m.varTag = 1; m.varVal = 0;
    m.dst = 0x100E; m.src = me; m.fblock = 0x03; m.inst = 0x00; m.fkt = 0x001; m.opType = 0x0; m.hdrTag = 0xFFFFu;
    const uint8_t d[5] = { (uint8_t)(set ? 0x01 : 0x02), (uint8_t)(me >> 8), (uint8_t)me, 0x0C, 0x03 };
    m.data.assign(d, d + 5);
    const bool ok = most.send(m);
    printf("[Source] notification %s for %04X at 100E: %s\n", set ? "set" : "cleared", me, ok ? "sent" : "FAILED");
    return ok;
}

// one ConnectionMaster command to 100E (car 2026-11-18): fkt 053 BuildHighSyncConnection / 054 Remove..., op 6
// StartResultAck, data {handle hi, lo, connection hi, lo}. Returns the handle (0 = not sent).
unsigned connectionCmd(nbt::most::Client& most, unsigned fkt, unsigned conn) {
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

// asks the source master 100E to switch to `source` (ConnectionMaster 053, see the header)
bool requestSource(nbt::most::Client& most, unsigned source) {
    const unsigned handle = connectionCmd(most, 0x053, source);
    printf("[Source] switch to %02X requested (handle %04X): %s\n", source, handle, handle ? "sent" : "FAILED");
    return handle != 0;
}

// --- Android Auto prompts while another source plays (2026-11-18, aa_media_out) ---
// The session requests an interrupting browser connection while a prompt is pending. Use audioconn so an
// unanswered build or remove leaves a persistent cleanup marker for native_service rather than muting the radio.
const char* const kSourceFile = "/fs/ram3/nbt-aa-source";
const char* const kPromptReq = NBT_AA_PROMPT_REQ;
const char* const kPromptReady = NBT_AA_PROMPT_READY;
unsigned g_promptConn = 0xB8;      // NBT_PROMPT_CONN (0 = off)
bool g_promptBuilt = false;        // route may be up until removal is confirmed
bool g_promptRemoving = false;
bool g_promptDisabled = false;
pid_t g_promptChild = 0;
long long g_promptNext = 0;

bool startPromptRoute(bool remove) {
    char conn[16];
    snprintf(conn, sizeof(conn), "0x%x", g_promptConn);
    pid_t pid = fork();
    if (pid < 0) { perror("[Prompt] fork audioconn"); return false; }
    if (!pid) {
        execl("./audioconn", "audioconn", remove ? "-r" : "-b", conn, (char*)0);
        perror("[Prompt] exec audioconn");
        _exit(127);
    }
    g_promptChild = pid;
    g_promptRemoving = remove;
    return true;
}

// The Google Assistant (2026-11-20): from the phone's voice session START to its STOP (the session creates and removes
// kVoice; aa_mic creates kMicOpen while the microphone is open), while another source plays (radio, Bluetooth, ...),
// b8 is built as for a prompt: the main source is muted, so the Assistant hears the driver and its answer is heard,
// however long listening, thinking and answering take. Not on Android Auto's own source: the phone handles its music.
const char* const kVoice = "/fs/ram3/nbt-aa-voice";
const char* const kMicOpen = "/fs/ram3/nbt-aa-mic";
bool g_voiceMute = false;

void promptRouteIfNeeded() {
    if (!g_promptConn) return;
    const long long now = nowMs();
    if (now < g_promptNext) return;
    g_promptNext = now + 50;
    const bool voice = (access(kVoice, F_OK) == 0 || access(kMicOpen, F_OK) == 0) && g_lastSource >= 0 &&
                       g_lastSource != (int)g_auxSource && sessionRunning();
    if (voice != g_voiceMute) {
        g_voiceMute = voice;
        if (voice) printf("[Prompt] Google Assistant while the source is %02X: mute it (%02X)\n", g_lastSource, g_promptConn);
        else printf("[Prompt] Google Assistant over\n");
    }
    const bool want = (access(kPromptReq, F_OK) == 0 || voice) && sessionRunning();
    if (!want) g_promptDisabled = false;
    if (g_promptChild) {
        int status = 0;
        pid_t result = waitpid(g_promptChild, &status, WNOHANG);
        if (!result) return;
        if (result < 0) perror("[Prompt] waitpid audioconn");
        const bool ok = result > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        g_promptChild = 0;
        if (g_promptRemoving) {
            g_promptBuilt = !ok && access("audio-route.built", F_OK) == 0;
            if (!ok) {
                fprintf(stderr, "[Prompt] route removal failed; retrying cleanup\n");
                g_promptNext = now + 15000;
                return;
            }
        } else {
            g_promptBuilt = ok || access("audio-route.built", F_OK) == 0;
            if (ok && want) {
                if (FILE* f = fopen(kPromptReady, "w")) fclose(f);
                else perror("[Prompt] cannot signal route ready");
            } else if (!ok) {
                fprintf(stderr, "[Prompt] route build failed\n");
                g_promptDisabled = true;
            }
        }
    }
    if ((!want || g_promptDisabled || access("audio-route.failed", F_OK) == 0) && g_promptBuilt) {
        unlink(kPromptReady);
        if (!startPromptRoute(true)) g_promptNext = now + 15000;
    } else if (want && !g_promptBuilt && !g_promptDisabled && access("audio-route.failed", F_OK) != 0) {
        unlink(kPromptReady);
        if (!startPromptRoute(false)) g_promptNext = now + 15000;
    }
}

// 100E's answer to our build / remove: ResultAck (D) or ErrorAck (9, "06 nn" = parameter nn wrong, 42 not available)
void onSourceResult(const nbt::most::View& m, void*) {
    if ((m.fkt != 0x053 && m.fkt != 0x054) || m.len < 2 || m.data[0] == 0x00) return;  // handles below 0x0100: the HMI's
    const unsigned handle = (unsigned)m.data[0] << 8 | m.data[1];
    printf("[Source] %s handle %04X: %s", m.fkt == 0x053 ? "build" : "remove", handle,
           m.op == 0xD ? "done" : m.op == 0x9 ? "ERROR" : "?");
    for (size_t i = 2; i < m.len && i < 8; ++i) printf(" %02x", m.data[i]);
    printf("\n");
}

// --- BMW's voice control over Android Auto music (2026-11-20) ---
// A short press of the steering-wheel voice button starts the car's own voice dialog, which mutes the music; the phone
// would keep playing into the mute. While Android Auto's source plays and the phone plays, the short press pauses the
// phone (PLAY_PAUSE), and it plays again when the dialog is over: when Android Auto's source, muted by the dialog's
// interrupting connection (state 04 in the 100E table), plays again (state 00). If the source is not muted within 4 s
// of the press, the dialog did not take the sound and the phone plays again then. Leaving Android Auto's source in the
// meantime drops the resume. A long press is the Google Assistant (CcsInput, NBT_PTT_ASSISTANT): nothing here.
// Calls (user 2026-11-20: pause on a call made / answered in iDrive, play again after it). Car 2026-11-20: a call
// does not mute Android Auto's source with state 04; it adds connection 090 to the 100E table (00 f6 01 00 90 01, then
// 00 f6 00 00 90 00). While 090 (or 093, the second phone's in the same category: a guess) is in the table, the
// phone is paused if it played on Android Auto's source; it plays again when the call connection is gone.
// NBT_CALL_PAUSE=0 off.
bool g_callPause = true;
bool g_callActive = false, g_callPaused = false;   // under g_voiceMx
bool isCallConnection(unsigned id) { return id == 0x090 || id == 0x093; }
bool g_voiceHeld = false;
long long g_voiceDownMs = 0;
bool g_voicePaused = false, g_voiceMuted = false;
long long g_voicePausedMs = 0;
int g_auxState = -1;            // Android Auto's source in the 100E table: 0 playing, 4 muted, -1 not in it
pthread_mutex_t g_voiceMx = PTHREAD_MUTEX_INITIALIZER;   // the button and the table come on the MOST thread, the timer on main

void voiceResume(const char* why) {
    g_voicePaused = false;
    const int st = mediaState();
    const bool play = sessionRunning() && g_lastSource == (int)g_auxSource && st != 2;
    printf("[Voice] %s: phone media state %d%s\n", why, st, play ? ", play again" : ", nothing to do");
    if (play) { wheelKeyLine(85, 1, "VOICE_RESUME"); wheelKeyLine(85, 0, "VOICE_RESUME"); }
}

void onVoiceButton(const nbt::most::View& m) {
    if (m.len < 1) return;
    const uint8_t v = m.data[0];
    const long long t = nowMs();
    if (v == 1) {                                  // pressed (copies for the other receivers: already held)
        if (!g_voiceHeld) { g_voiceHeld = true; g_voiceDownMs = t; }
        return;
    }
    if ((v != 0 && v != 3) || !g_voiceHeld) return; // 2 ignored; a release copy after the first one
    g_voiceHeld = false;
    if (v == 3 || t - g_voiceDownMs >= 750) return; // cancelled, or a long press (the Assistant)
    const int st = mediaState();
    pthread_mutex_lock(&g_voiceMx);
    if (g_voicePaused || !sessionRunning() || g_lastSource != (int)g_auxSource || st != 2) {
        printf("[Voice] short press: BMW voice control (source %02X, phone media state %d: no pause)\n",
               g_lastSource < 0 ? 0xFF : g_lastSource, st);
    } else {
        printf("[Voice] short press: BMW voice control, pause the phone until it is over\n");
        wheelKeyLine(85, 1, "VOICE_PAUSE");
        wheelKeyLine(85, 0, "VOICE_PAUSE");
        g_voicePaused = true;
        g_voiceMuted = g_auxState == 4;
        g_voicePausedMs = t;
    }
    pthread_mutex_unlock(&g_voiceMx);
}

// main thread: the dialog did not mute Android Auto's source within 4 s
void voiceIfNeeded() {
    pthread_mutex_lock(&g_voiceMx);
    if (g_voicePaused && !g_voiceMuted && nowMs() - g_voicePausedMs > 4000) voiceResume("source not muted within 4 s");
    pthread_mutex_unlock(&g_voiceMx);
}

// Call end (user 2026-11-20: an incoming call paused the music, picking it up played it again; it must stay paused
// until the call is over). Ringing and talking need not be one unbroken connection 090 in the table. So the call ends
// only once the table has had no call connection and no other interrupting connection (not a main source, not our b8)
// for 2 s; the [Source] table lines show what the car did.
long long g_callGoneMs = 0;                    // under g_voiceMx: the call connection left the table (0 = still there)

// under g_voiceMx: the call is over
void callOver() {
    g_callActive = false;
    g_callGoneMs = 0;
    unlink("/fs/ram3/nbt-aa-call");
    const int st = mediaState();
    if (g_callPaused) {
        g_callPaused = false;
        const bool play = sessionRunning() && g_lastSource == (int)g_auxSource && st != 2;
        printf("[Call] call over: phone media state %d%s\n", st, play ? ", play again" : ", nothing to do");
        if (play) { wheelKeyLine(85, 1, "CALL_RESUME"); wheelKeyLine(85, 0, "CALL_RESUME"); }
    } else {
        printf("[Call] call over\n");
    }
}

// from onSource: a call connection in the table (call = its id, -1 none); other: another interrupting connection is
// in it (not a main source, not our b8)
void callState(int call, bool other) {
    pthread_mutex_lock(&g_voiceMx);
    if (g_callActive) {
        if (call >= 0 || other) {
            if (g_callGoneMs) printf("[Call] call still on (connection %03X)\n", call >= 0 ? call : 0xfff);
            g_callGoneMs = 0;
        } else if (!g_callGoneMs) {
            g_callGoneMs = nowMs();
            printf("[Call] call connection gone: the call is over if it stays gone for 2 s\n");
        }
        pthread_mutex_unlock(&g_voiceMx);
        return;
    }
    if (call < 0) { pthread_mutex_unlock(&g_voiceMx); return; }
    g_callActive = true;
    g_callGoneMs = 0;
    // the HMI plugin sends iDrive's call screen back while Android Auto was on screen (aa_entry_plugin, kCall)
    if (FILE* cf = fopen("/fs/ram3/nbt-aa-call", "w")) fclose(cf);
    const int st = mediaState();
    if (g_callPause && !g_voicePaused && sessionRunning() && g_lastSource == (int)g_auxSource && st == 2) {
        printf("[Call] call (connection %03X): pause the phone until it is over\n", call);
        wheelKeyLine(85, 1, "CALL_PAUSE");
        wheelKeyLine(85, 0, "CALL_PAUSE");
        g_callPaused = true;
    } else {
        printf("[Call] call (connection %03X), source %02X, phone media state %d: nothing to pause\n", call,
               g_lastSource < 0 ? 0xFF : g_lastSource, st);
    }
    pthread_mutex_unlock(&g_voiceMx);
}

// main thread: the call connection has stayed gone for 2 s
void callIfNeeded() {
    pthread_mutex_lock(&g_voiceMx);
    if (g_callActive && g_callGoneMs && nowMs() - g_callGoneMs >= 2000) callOver();
    pthread_mutex_unlock(&g_voiceMx);
}

// from onSource: Android Auto's source muted / playing again / gone; other = the first connection in the table that is
// not a main source, -1 none
void voiceSourceState(int auxState, int other, const nbt::most::View& m) {
    pthread_mutex_lock(&g_voiceMx);
    if (auxState == g_auxState) { pthread_mutex_unlock(&g_voiceMx); return; }
    printf("[Voice] Android Auto source %02X: %s", g_auxSource,
           auxState == 0 ? "playing" : auxState == 4 ? "muted (interrupting connection)" : auxState < 0 ? "not in the table" : "other state");
    if (other >= 0) printf(", other connection %03X", other);
    printf(" (table:");
    for (size_t i = 2; i < m.len && i < 26; ++i) printf(" %02x", m.data[i]);
    printf(")\n");
    g_auxState = auxState;
    if (g_voicePaused) {
        if (auxState == 4) g_voiceMuted = true;
        else if (auxState == 0 && g_voiceMuted) voiceResume("voice dialog over");
        else if (auxState < 0) { g_voicePaused = false; printf("[Voice] Android Auto source left: no resume\n"); }
    }
    pthread_mutex_unlock(&g_voiceMx);
}

// Main audio sources: the connection IDs of category 01 in HmiMain3D's connection table (0x9877344, car 2026-11-18).
// The C03 table can list more than one connection: an interrupting one (traffic news, a prompt, the browser b8) sits
// next to the main source and mutes it. The source is the first main-source entry; none = -2 (car 2026-11-18: CD/DVD
// without a disc leaves the table empty, "00 00", so Android Auto music had no connection while nbt_knob still
// believed in F6 and NAV only toggled play / pause).
const uint16_t kMainSources[] = {
    0x001, 0x068, 0x062, 0x018, 0x020, 0x024, 0x027, 0x028, 0x086, 0x01b, 0x050, 0x053, 0x04d, 0x080, 0x07d,
    0x077, 0x09a, 0x09d, 0x0a0, 0x0b4, 0x0bb, 0x0be, 0x123, 0x0c1, 0x122, 0x1b0, 0x1b3, 0x088, 0x0c7, 0x150,
    0x153, 0x156, 0x159, 0x0ea, 0x0fc, 0x0ed, 0x0fd, 0x0f0, 0x0fe, 0x0f3, 0x0f6, 0x0f9, 0x1d0, 0x1d3, 0x1d6,
    0x0df, 0x100, 0x109, 0x110, 0x119, 0x124, 0x127, 0x12a, 0x12d, 0x200, 0x209, 0x20f, 0x212, 0x10c, 0x11c,
    0x20c, 0x2a0, 0x2a3, 0x166, 0x169, 0x16c, 0x16f, 0x071, 0x220, 0x221
};
bool isMainSource(unsigned id) {
    for (size_t i = 0; i < sizeof(kMainSources) / sizeof(kMainSources[0]); ++i)
        if (kMainSources[i] == id) return true;
    return false;
}

void onSource(const nbt::most::View& m, void*) {
    if (m.fkt != 0xC03 || m.len < 2) return;
    // {00 00} then per connection {id hi, id lo, state}: state 00 playing, 04 muted by an interrupting connection
    int s = -2, aux = -1, other = -1, call = -1;
    bool interrupting = false;
    for (size_t i = 2; i + 2 < (size_t)m.len && i < 2 + 3 * 8; i += 3) {
        const unsigned id = (unsigned)m.data[i] << 8 | m.data[i + 1];
        if (id == g_auxSource && aux < 0) aux = m.data[i + 2];
        if (s == -2 && isMainSource(id)) s = (int)id;
        if (other < 0 && !isMainSource(id)) other = (int)id;
        if (call < 0 && isCallConnection(id)) call = (int)id;
        if (!isMainSource(id) && id != 0xb8 && id != g_auxSource) interrupting = true;
    }
    static uint8_t lastTable[24];
    static size_t lastLen = 0;
    const size_t n = m.len - 2 < sizeof(lastTable) ? m.len - 2 : sizeof(lastTable);
    if (n != lastLen || memcmp(lastTable, m.data + 2, n)) {       // every change, for calls and announcements
        memcpy(lastTable, m.data + 2, n);
        lastLen = n;
        printf("[Source] table:");
        for (size_t i = 0; i < n; ++i) printf(" %02x", lastTable[i]);
        printf("\n");
    }
    voiceSourceState(aux, other, m);
    callState(call, interrupting);
    if (s == g_lastSource) return;                        // the same status once per receiver
    const int prev = g_lastSource;
    g_lastSource = s;
    printf("[Source] %02X -> %02X (table:", prev < 0 ? 0xFF : prev, s < 0 ? 0xFF : s);
    for (size_t i = 2; i < m.len && i < 26; ++i) printf(" %02x", m.data[i]);
    printf(")\n");
    if (FILE* f = fopen(kSourceFile, "w")) {               // for the session's prompt routing (aa_media_out)
        if (s >= 0) fprintf(f, "%04x\n", s); else fputs("none\n", f);
        fclose(f);
    }
    if (!g_auxPause || prev == -1) return;                // -1: the first status after start, nothing changed
    if (prev == (int)g_auxSource && s != (int)g_auxSource) {
        const int st = mediaState();
        g_wePaused = sessionRunning() && st != 3;          // already paused: nothing to do, nothing to resume
        printf("[Source] Android Auto source %02X left, phone media state %d\n", g_auxSource, st);
        if (g_wePaused) { wheelKeyLine(85, 1, "AUX_LEFT_PAUSE"); wheelKeyLine(85, 0, "AUX_LEFT_PAUSE"); }
    } else if (s == (int)g_auxSource && g_wePaused) {
        g_wePaused = false;
        const int st = mediaState();
        printf("[Source] back on the Android Auto source %02X, phone media state %d\n", g_auxSource, st);
        if (g_auxResume && sessionRunning() && st != 2) { wheelKeyLine(85, 1, "AUX_BACK_PLAY"); wheelKeyLine(85, 0, "AUX_BACK_PLAY"); }
    }
}

unsigned g_aaButton = 8;
bool g_favDone = false;          // once per service life
long long g_favNextCheck = 0;
const char* const kFavDone = "/fs/ram3/nbt-aa-fav-done";                          // once per boot
const char* const kFavOff = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/start-at-boot.off";   // menu: "Start at boot" off

// main thread, every 200 ms until done: the service's public state
// --- phone starts playing while the source is not AUX: switch the source to AUX (see the header) ---
bool g_playAux = true;
bool g_navOpensAa = true;
int g_prevMedia = -1;           // -1 = not read yet (the first read is only the starting point)
long long g_mediaNextCheck = 0;
bool g_navAudio = true;
bool g_navAudioPending = false;  // NAV pressed while Android Auto was on screen; under g_backMx

void playSwitchIfNeeded(nbt::most::Client& most) {
    if (!g_playAux) return;
    const long long now = nowMs();
    if (now < g_mediaNextCheck) return;
    g_mediaNextCheck = now + 200;
    // Google Assistant (2026-11-20): its reply plays over b8 (aa_media_out) without a source switch; a "playing" that
    // starts during the voice session (music asked for) is taken once the session is over
    if (access(kVoice, F_OK) == 0) return;
    const int st = mediaState(), prev = g_prevMedia;
    g_prevMedia = st;
    if (prev < 0 || st != 2 || prev == 2) return;                // only the change to "playing"
    if (g_lastSource == -1 || g_lastSource == (int)g_auxSource || !sessionRunning()) return;   // -2 (no source): switch
    printf("[Source] phone plays while the source is %02X\n", g_lastSource < 0 ? 0xFF : g_lastSource);
    requestSource(most, g_auxSource);
}

// --- trip computer from the cluster (user 2026-11-23: a box over Android Auto, drawn by nbt_decoder) ---
// iDrive's own trip computer page gets it from the cluster over MOST: HmiMain3D's CPxyKombiInterface = FBlock E0/00 at
// 0101 (nbt_key trip, car 2026-11-23, against iDrive's page: start 12:04, 44 min, 30 km, 7.4 l/100 km, 42.1 km/h).
// Status payloads (big endian; the first u16 was 0 in every E0 status, not traced):
//   509 BordcomputerAverage      00 00 01bd 01a5 0043 004a 01 01: u16, speed 1 / speed 2 / consumption 1 /
//                                consumption 2 (x0.1; 2 = the trip computer's), speed unit, consumption unit
//   510 BordcomputerTravelStart  00 00 07ea 17 0c 04 0b: u16, year, day, hour, minute, month (start 12:04)
//   511 BordcomputerTravelData   00 00 0000 2c 001e 0000: u16, hours (assumed: 0 here), minutes, km, s16 (not traced)
// The cluster also sends them to iDrive's notification registrations; the route sees those copies too. A Get from our
// own device every 30 s keeps them fresh (the cluster answers us and iDrive's registrations alike, as on the car).
// Latest values go to /fs/ram3/nbt-aa-tripkombi (key=value lines) whenever one changes. NBT_TRIP=0 off.
const char* const kTripKombi = "/fs/ram3/nbt-aa-tripkombi";
pthread_mutex_t g_tripMx = PTHREAD_MUTEX_INITIALIZER;
int g_tripStartH = -1, g_tripStartM = -1, g_tripHours = -1, g_tripMin = -1, g_tripKm = -1, g_tripCons = -1, g_tripSpeed = -1;
bool g_tripDirty = false;
bool g_trip = true;
long long g_tripNextGet = 0;
unsigned be16(const uint8_t* p) { return (unsigned)p[0] << 8 | p[1]; }
void setTrip(int& v, int x) { if (v != x) { v = x; g_tripDirty = true; } }

void onTripStatus(const nbt::most::View& m, void*) {
    if (m.src != 0x0101 || m.op != 0xC) return;
    pthread_mutex_lock(&g_tripMx);
    if (m.fkt == 0x509 && m.len >= 10) {
        setTrip(g_tripSpeed, (int)be16(m.data + 4));
        setTrip(g_tripCons, (int)be16(m.data + 8));
    } else if (m.fkt == 0x510 && m.len >= 8) {
        setTrip(g_tripStartH, m.data[5] < 24 ? m.data[5] : -1);
        setTrip(g_tripStartM, m.data[6] < 60 ? m.data[6] : -1);
    } else if (m.fkt == 0x511 && m.len >= 7) {
        setTrip(g_tripHours, (int)be16(m.data + 2));
        setTrip(g_tripMin, m.data[4] < 60 ? m.data[4] : -1);
        setTrip(g_tripKm, (int)be16(m.data + 5));
    }
    pthread_mutex_unlock(&g_tripMx);
}

void tripIfNeeded(nbt::most::Client& most) {
    if (!g_trip || most.state() != nbt::most::kUp) return;
    const long long now = nowMs();
    if (now >= g_tripNextGet) {
        g_tripNextGet = now + 30000;
        static const uint16_t fkts[] = { 0x509, 0x510, 0x511 };
        for (size_t i = 0; i < 3; ++i) {
            nbt::most::Msg q;
            q.txType = 0; q.varTag = 1; q.varVal = 0;
            q.dst = 0x0101; q.src = (uint16_t)most.deviceId(); q.fblock = 0xE0; q.inst = 0x00; q.fkt = fkts[i]; q.opType = 0x1;
            q.hdrTag = 0xFFFFu;
            most.send(q);
        }
    }
    pthread_mutex_lock(&g_tripMx);
    if (!g_tripDirty) { pthread_mutex_unlock(&g_tripMx); return; }
    g_tripDirty = false;
    char buf[200];
    const int n = snprintf(buf, sizeof(buf), "start=%d:%02d\nhours=%d\nminutes=%d\nkm=%d\ncons=%d\nspeed=%d\n", g_tripStartH,
                           g_tripStartM < 0 ? 0 : g_tripStartM, g_tripHours, g_tripMin, g_tripKm, g_tripCons, g_tripSpeed);
    pthread_mutex_unlock(&g_tripMx);
    const int fd = open("/fs/ram3/nbt-aa-tripkombi.new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    const bool ok = write(fd, buf, (size_t)n) == n;
    close(fd);
    if (ok) rename("/fs/ram3/nbt-aa-tripkombi.new", kTripKombi);
}

// --- long NAV in Android Auto: the trip computer box on / off (user 2026-11-23) ---
// NAV's audio action (navAudioIfNeeded) now comes with the release of a short press; held for NBT_NAV_LONG_MS (default
// 700) it toggles /fs/ram3/nbt-aa-panel-off instead (nbt_decoder hides the box while it exists; RAM: on after a boot).
// The show request still goes out on the press.
bool g_navHeld = false;          // NAV down in Android Auto, not yet released / not yet long; under g_backMx
bool g_navHeldAudio = false;     // its release is the audio action
long long g_navDownMs = 0;
int g_navLongMs = 700;

void navLongIfNeeded() {
    pthread_mutex_lock(&g_backMx);
    const bool go = g_navHeld && nowMs() - g_navDownMs >= g_navLongMs;
    if (go) g_navHeld = false;                                  // its release does nothing now
    pthread_mutex_unlock(&g_backMx);
    if (!go) return;
    const char* const off = "/fs/ram3/nbt-aa-panel-off";
    // "Widget size: Small" (user 2026-11-23, the default: decoder.panelsize missing or "small"): page 1, page 2, off;
    // /fs/ram3/nbt-aa-panel-page2 = page 2. The other sizes ("full", "trip", "car"): on / off.
    const char* const page2 = "/fs/ram3/nbt-aa-panel-page2";
    bool paged = true;
    if (FILE* f = fopen("/var/opt/hmi/data/rw/NbtAndroidAutoRT/decoder.panelsize", "r")) {
        char size[16] = "";
        if (fgets(size, sizeof(size), f))
            paged = !strncmp(size, "small", 5);
        fclose(f);
    }
    if (access(off, F_OK) == 0) {
        unlink(page2);                                          // back on, on the first page
        unlink(off);
        printf("[Knob] long NAV: trip computer box on\n");
    } else if (paged && access(page2, F_OK) != 0) {
        const int fd = open(page2, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        printf("[Knob] long NAV: trip computer box, page 2\n");
    } else {
        const int fd = open(off, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        printf("[Knob] long NAV: trip computer box off\n");
    }
}

// main thread: NAV pressed while Android Auto was on screen -> Android Auto audio / play-pause (see the header)
void navAudioIfNeeded(nbt::most::Client& most) {
    pthread_mutex_lock(&g_backMx);
    const bool go = g_navAudioPending;
    g_navAudioPending = false;
    pthread_mutex_unlock(&g_backMx);
    if (!go || !sessionRunning()) return;
    const int st = mediaState();
    const bool onAux = g_lastSource == (int)g_auxSource;
    printf("[Knob] NAV in Android Auto: source %02X, phone media state %d\n", g_lastSource < 0 ? 0xFF : g_lastSource, st);
    if (!onAux) {
        requestSource(most, g_auxSource);
        if (st == 2) return;                                       // already playing
        if (g_wePaused && g_auxResume) return;                     // the back-to-AUX resume (onSource) starts it
        g_prevMedia = 2;                                           // our own play: no second switch request
        g_mediaNextCheck = nowMs() + 3000;
    }
    wheelKeyLine(85, 1, "NAV_PLAY_PAUSE");
    wheelKeyLine(85, 0, "NAV_PLAY_PAUSE");
}

void favouritesIfNeeded(nbt::most::Client& most) {
    (void)most;
    if (g_favDone) return;
    const long long now = nowMs();
    if (now < g_favNextCheck) return;
    g_favNextCheck = now + 200;                     // native_service writes "running" as soon as a session starts
    char buf[160];
    FILE* f = fopen("/fs/ram3/nbt-aa-state", "r");
    if (!f) return;
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    if (!strstr(buf, "state=running")) return;
    // Decoder mode (2026-11-19): brought to the front automatically while iDrive was still starting, nbt_decoder's
    // window got stuck for good (picture up at 22.8, 31.5, 32.0, 33.3 s after boot: stuck; 34.3 s: worked; opened by
    // hand later: always worked). With decoder.mode the show waits until the head unit
    // has run for decoder.showdelay seconds (default 40); the session itself starts as early as before.
    if (access("/fs/ram3/nbt-aa-native/decoder.mode", F_OK) == 0) {
        static long long minUp = -1;
        if (minUp < 0) {
            minUp = 40;
            if (FILE* d = fopen("/var/opt/hmi/data/rw/NbtAndroidAutoRT/decoder.showdelay", "r")) {
                long v;
                if (fscanf(d, "%ld", &v) == 1 && v >= 0 && v <= 300) minUp = v;
                fclose(d);
            }
        }
        struct timespec up;
        clock_gettime(CLOCK_MONOTONIC, &up);
        if (up.tv_sec < minUp) {
            static bool told = false;
            if (!told) {
                told = true;
                printf("[Knob] start at boot: decoder mode, waiting until %lld s after boot (now %ld s)\n", minUp,
                       (long)up.tv_sec);
            }
            return;   // checked again in 200 ms
        }
    }
    g_favDone = true;
    if (access(kFavDone, F_OK) == 0) { printf("[Knob] start at boot: already done in this boot\n"); return; }
    if (FILE* m = fopen(kFavDone, "w")) fclose(m);
    if (access(kFavOff, F_OK) == 0) { printf("[Knob] start at boot: switched off in the menu\n"); return; }
    if (g_aaButton) {
        if (FILE* s = fopen("/fs/ram3/nbt-aa-show", "w")) fclose(s);   // the HMI plugin shows the picture (see the header)
        printf("[Knob] start at boot: Android Auto to the front (show request)\n");
    }
}

nbt::most::Msg tiltRightMsg(uint16_t src, uint16_t dst, uint8_t counter, bool down) {
    nbt::most::Msg m = backMsg(src, dst, counter, down);
    m.data[4] = down ? 0x02 : 0x00; m.data[5] = 0x1D; m.data[6] = 0x01;   // car trace: 01 1d c 01 02 1d 01 / 01 1d c 00 00 1d 01
    return m;
}

// main thread: the tilt right of the BACK guard
void sendGuardIfPending(nbt::most::Client& most) {
    pthread_mutex_lock(&g_backMx);
    if (!g_guardPending) { pthread_mutex_unlock(&g_backMx); return; }
    g_guardPending = false;
    const uint16_t src = g_ccsSrc, dst = g_ccsDst;
    const uint8_t c1 = nextCounter(g_ccsCounter), c2 = nextCounter(c1);
    g_ccsCounter = c2;
    g_ignoreTiltUntil = nowMs() + 600;
    g_ownC20Until = nowMs() + 600;
    g_ownTiltStage = 2; g_ownTiltUntil = nowMs() + 300;
    pthread_mutex_unlock(&g_backMx);
    if (!src || !dst) { pthread_mutex_lock(&g_backMx); g_ownTiltStage = 0; pthread_mutex_unlock(&g_backMx); return; }
    if (FILE* f = fopen("/fs/ram3/nbt-aa-guard", "w")) fclose(f);
    most.send(tiltRightMsg(src, dst, c1, true));
    usleep(30000);
    most.send(tiltRightMsg(src, dst, c2, false));
    printf("[Knob] BACK guard: tilt right to iDrive (%04X->%04X, counters %02x %02x)\n", src, dst, c1, c2);
}

// HMI address and controller-side sender, from the controller's periodic E5/0F C06 (sendNavIfPending's fallback)
uint16_t g_hmiDev = 0, g_hmiSrc = 0;
void onE5Periodic(const nbt::most::View& m, void*) {
    pthread_mutex_lock(&g_backMx);
    g_hmiDev = m.dst; g_hmiSrc = m.src;
    pthread_mutex_unlock(&g_backMx);
}

// main thread: the NAV asked for by the HMI plugin (parking assistant off).
// Addresses (car 2026-11-19, nbt_key --watch right after boot): the controller sends to the HMI at 2021 (C20 3002 ->
// 2021, and its periodic E5/0F C06 too). Until then nbt_knob had sent NAV to 2025 when no controller key had been seen
// since boot, and iDrive never got it; after one real press it had learned 3002 -> 2021 and NAV worked. So without a
// controller key seen yet, the addresses of the periodic C06 (every 2 s) are used, as for the favourite buttons.
// The first controller message after an HMI start is dropped by iDrive (HmiMain3D onCCSPushButton: it only marks the
// controller "alive"), and so is any with counter ff: one ff message goes first while the controller is silent.
void sendNavIfPending(nbt::most::Client& most) {
    pthread_mutex_lock(&g_backMx);
    if (!g_navKeyPending) { pthread_mutex_unlock(&g_backMx); return; }
    g_navKeyPending = false;
    uint16_t src = g_ccsSrc, dst = g_ccsDst;
    const char* from = "last controller key";
    if (!src || !dst) {
        src = g_hmiSrc; dst = g_hmiDev; from = "periodic C06";
        if (!src || !dst) { src = 0x3002; dst = 0x2021; from = "default"; }
    }
    const bool known = g_counterKnown;
    const uint8_t c1 = nextCounter(g_ccsCounter), c2 = nextCounter(c1);
    g_ccsCounter = c2;
    g_ownC20Until = nowMs() + 1000;
    g_ownNavUntil = nowMs() + 1500;
    pthread_mutex_unlock(&g_backMx);
    printf("[Knob] NAV to iDrive for the HMI plugin (%04X->%04X from the %s, counters %02x %02x%s)\n", src, dst, from,
           c1, c2, known ? "" : ", controller silent since boot: ff first");
    if (!known) { most.send(rebaseMsg(src, dst)); usleep(100000); }
    most.send(hardKeyMsg(src, dst, c1, true, 0x20));
    usleep(100000);
    most.send(hardKeyMsg(src, dst, c2, false, 0x20));
}

// main thread: never send from the DSI callback thread
void sendBackIfPending(nbt::most::Client& most) {
    pthread_mutex_lock(&g_backMx);
    if (!g_backPending) { pthread_mutex_unlock(&g_backMx); return; }
    g_backPending = false;
    const uint16_t src = g_ccsSrc, dst = g_ccsDst;
    const uint8_t c1 = nextCounter(g_ccsCounter), c2 = nextCounter(c1);
    g_ccsCounter = c2;
    g_ignoreBackUntil = nowMs() + 600;
    g_ownC20Until = nowMs() + 600;
    pthread_mutex_unlock(&g_backMx);
    if (!src || !dst) return;
    printf("[Knob] tilt right: BACK to iDrive (%04X->%04X, counters %02x %02x)\n", src, dst, c1, c2);
    most.send(backMsg(src, dst, c1, true));
    usleep(100000);
    most.send(backMsg(src, dst, c2, false));
}

void onKnob(const nbt::car::CcsEvent& ev, void*) {
    char line[48];
    int n;
    if (!strcmp(ev.what, "TILT_RIGHT")) {
        pthread_mutex_lock(&g_backMx);
        const bool ours = nowMs() < g_ignoreTiltUntil;
        pthread_mutex_unlock(&g_backMx);
        if (ours) { printf("[Knob] TILT_RIGHT %s: our own (BACK guard), not for the phone\n", ev.down ? "down" : "up"); return; }
    }
    if (ev.keycode == nbt::AAK_BACK) {
        pthread_mutex_lock(&g_backMx);
        const bool ours = nowMs() < g_ignoreBackUntil;
        pthread_mutex_unlock(&g_backMx);
        if (ours) { printf("[Knob] %s %s: our own BACK, not for the phone\n", ev.what, ev.down ? "down" : "up"); return; }
        // the driver's BACK while Android Auto is on screen (2026-11-17): iDrive goes back in its own history and leaves
        // the page; this flag tells the HMI plugin to bring Android Auto back (aa_entry_plugin, Checker)
        if (ev.down && access("/fs/ram3/nbt-aa-hidden", F_OK) != 0) {
            int fd = open("/fs/ram3/nbt-aa-back", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) close(fd);
        }
    }
    // NAV opens Android Auto (user 2026-11-17): iDrive still gets the key and opens its navigation, the show request
    // (HMI plugin, checked every 250 ms) brings Android Auto back over it. NBT_NAV_OPENS_AA=0: NAV stays with iDrive.
    if (!ev.keycode && ev.kind == 1 && ev.down && !ev.cancel && g_navOpensAa && !strcmp(ev.what, "NAV") && sessionRunning()) {
        const bool own = nowMs() < g_ownNavUntil;
        if (own) printf("[Knob] NAV: our own (HMI plugin), no audio action\n");
        else if (aaActive()) {               // already in Android Auto: short = its audio (on release), long = the box
            pthread_mutex_lock(&g_backMx);
            g_navHeld = true;
            g_navHeldAudio = g_navAudio;
            g_navDownMs = nowMs();
            pthread_mutex_unlock(&g_backMx);
        }
        if (FILE* s = fopen("/fs/ram3/nbt-aa-show", "w")) fclose(s);
        printf("[Knob] NAV: Android Auto to the front (show request)\n");
        return;
    }
    // NAV released after a short press in Android Auto: its audio action (main thread)
    if (!ev.keycode && ev.kind == 1 && !ev.down && !strcmp(ev.what, "NAV")) {
        pthread_mutex_lock(&g_backMx);
        if (g_navHeld && !ev.cancel && g_navHeldAudio) g_navAudioPending = true;
        g_navHeld = false;
        pthread_mutex_unlock(&g_backMx);
        return;
    }
    // a hard key that stays with iDrive (MENU, OPTION, COM, MEDIA, NAV, MAP: keycode 0) while Android Auto is on
    // screen: tell the HMI page (aa_entry_plugin) that the driver wants iDrive, so it does not pull the page back
    if (!ev.keycode && ev.kind == 1 && ev.down && !ev.cancel && access("/fs/ram3/nbt-aa-hidden", F_OK) != 0) {
        int fd = open("/fs/ram3/nbt-aa-leave", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        // and hide the picture at once: the plugin only reacts to a focus CHANGE of its hold state, which does not come
        // when the state had already lost the focus (car 2026-11-07: MENU without effect after a while)
        fd = open("/fs/ram3/nbt-aa-hidden", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        printf("[Knob] %s: leave Android Auto (iDrive key)\n", ev.what);
        return;
    }
    // the same key while the picture is hidden (car 2026-11-18): a show request may still be pending in the HMI plugin
    // (its retry after an ignored focus event), which must not pull Android Auto back over the iDrive screen chosen now
    if (!ev.keycode && ev.kind == 1 && ev.down && !ev.cancel) {
        int fd = open("/fs/ram3/nbt-aa-leave", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
    }
    if (!ev.keycode) return;
    const bool release = ev.kind == 1 && !ev.down;
    if (!release && access("/fs/ram3/nbt-aa-hidden", F_OK) == 0) {
        printf("[Knob] %s ignored: Android Auto page not on screen\n", ev.what);
        return;
    }
    if (ev.kind == 2) n = snprintf(line, sizeof(line), "R %u %d\n", (unsigned)ev.keycode, ev.delta);
    else n = snprintf(line, sizeof(line), "K %u %d\n", (unsigned)ev.keycode, ev.down ? 1 : 0);
    if (n <= 0 || n >= (int)sizeof(line)) return;
    printf("[Knob->AA] %s %s", ev.what, line);
    forward(line, (size_t)n);
}

// ---- steering wheel: volume and media keys (user report 2026-11-19: "steering-mounted controls for audio and track
// change don't work") ---------------------------------------------------------------------------------------------------
// Volume: Android Auto sound plays on the browser connection, which the car's master volume does not attenuate. The car's
// master level is observed (FBlock 0x20 AudioMaster inst 00, fkt 0xC08 Status, 5 bytes 01 00 LEVEL 00 MAX; car-verified
// in NBT-AAD car/volume_level.hpp: one message ~6 ms after each steering-wheel volume step) and sent to the session as
// "V <percent> 0", which sets the Android Auto media gain. Copies only: the HMI still draws its own volume bar.
// The last level is also kept in volume (RAM) so a new session starts at the right volume.
const char* const kRouteBuilt = "/fs/ram3/nbt-aa-native/audio-route.built";
const char* const kVolumeFile = "/fs/ram3/nbt-aa-native/volume";
int g_volLevel = -1, g_volMax = -1;
uint32_t g_volMs = 0;
void onVolume(const nbt::most::View& m, void*) {
    // main volume only (inst 00): other instances (rear-seat headphones of the 6FH entertainment, call volume, ...) must
    // not change the Android Auto gain. Logged once each so the car log shows them.
    static unsigned otherLogged = 0;
    if (m.inst != 0x00) {
        if (otherLogged < 5 && m.len >= 5) { ++otherLogged; printf("[Volume] 20/%02X level %u/%u ignored (not the main volume)\n", m.inst, m.data[2], m.data[4]); }
        return;
    }
    if (m.len < 5) return;
    const int lv = m.data[2], mx = m.data[4];
    if (mx <= 0 || lv > mx) return;
    if (lv == g_volLevel && mx == g_volMax && m.rxMs - g_volMs < 40) return;   // the same step, repeated within ms
    g_volLevel = lv; g_volMax = mx; g_volMs = m.rxMs;
    const int pct = lv * 100 / mx;
    char line[32];
    int n = snprintf(line, sizeof(line), "V %d 0\n", pct);
    printf("[Volume] car level %d/%d -> Android Auto %d%%\n", lv, mx, pct);
    forward(line, (size_t)n);
    FILE* f = fopen("/fs/ram3/nbt-aa-native/volume.tmp", "w");
    if (f) { fprintf(f, "%d\n", pct); fclose(f); rename("/fs/ram3/nbt-aa-native/volume.tmp", kVolumeFile); }
}

// Track keys: the steering-wheel buttons arrive on FBlock 0x15 (MFL) inst 02 (voice button fkt 0x512 and volume
// fkt 0x401 are known; the skip keys' function ids are not yet known for this car). Every other 0x15 message is logged
// (first 300) so one short drive with the button pressed shows the ids, and mfl.map in the package directory maps them:
//   <fkt hex> <first data byte hex> <Android keycode>     e.g.  "0402 01 87"  (87 NEXT, 88 PREVIOUS, 85 PLAY/PAUSE)
// A mapped media key is sent to the phone as a key tap only while Android Auto is the car's audio source (audio route
// built); otherwise the button stays with iDrive alone (the phone already gets Bluetooth AVRCP in Bluetooth mode).
// Call keys (5 CALL, 6 ENDCALL) and 84 (Assistant) are sent whenever Android Auto runs. They are copies: iDrive still
// gets the button, and its Bluetooth hands-free answers / ends the call itself, so map them only if that does not work.
struct MflKey { unsigned fkt, value, keycode; };
MflKey g_mfl[16];
int g_mflN = 0;
unsigned g_mflLogged = 0;
void loadMflMap() {
    FILE* f = fopen("/var/opt/hmi/data/rw/NbtAndroidAutoRT/mfl.map", "r");
    if (!f) { printf("[MFL] no mfl.map: steering-wheel track keys only logged\n"); return; }
    char l[96];
    while (g_mflN < 16 && fgets(l, sizeof(l), f)) {
        unsigned a, b, c;
        if (l[0] == '#' || sscanf(l, "%x %x %u", &a, &b, &c) != 3) continue;
        if (c != 85 && c != 87 && c != 88 && c != 5 && c != 6 && c != 84) {   // 126 / 127 dropped sessions
            printf("[MFL] keycode %u not allowed\n", c);
            continue;
        }
        g_mfl[g_mflN].fkt = a; g_mfl[g_mflN].value = b; g_mfl[g_mflN].keycode = c; ++g_mflN;
        printf("[MFL] fkt %03X value %02X -> Android key %u\n", a, b, c);
    }
    fclose(f);
}
void onMfl(const nbt::most::View& m, void*) {
    if (m.fkt == 0x512 || m.fkt == 0x401) return;          // voice button (ccs_input) and volume (level above)
    if (m.inst == 0x02 && m.op == 0xC && (m.fkt == 0x400 || m.fkt == 0xC30 || m.fkt == 0xC31)) {
        onWheel(m, NULL);
        return;
    }
    // Head unit's own track buttons (user 2026-11-25: they did nothing with Android Auto playing): 15/0C fkt C07, one
    // byte, a value on press and 00 on release (car 2026-11-25: "02 / 00" twice; C01 on the same instance is the volume
    // knob). 02 = next is car-seen, 01 = previous is assumed; NBT_HU_NEXT / NBT_HU_PREV = the values (0 = off).
    if (m.inst == 0x0C && m.fkt == 0xC07 && m.op == 0xC && m.len >= 1) {
        static const unsigned next = wheelKey("NBT_HU_NEXT", 2), prev = wheelKey("NBT_HU_PREV", 1);
        static unsigned lastValue = 0;
        static long long lastMs = 0;
        const unsigned v = m.data[0];
        printf("[HU keys] C07 %02x\n", v);
        const long long t = nowMs();
        if (v == lastValue && t - lastMs < 40) return;     // every message arrives once per HMI receiver
        lastValue = v; lastMs = t;
        const unsigned key = v && v == next ? 87 : v && v == prev ? 88 : 0;
        if (!key || !wheelAllowed(key == 87 ? "HU_NEXT" : "HU_PREV")) return;
        wheelKeyLine(key, 1, key == 87 ? "HU_NEXT" : "HU_PREV");
        wheelKeyLine(key, 0, key == 87 ? "HU_NEXT" : "HU_PREV");
        return;
    }
    if (g_mflLogged < 300) {
        ++g_mflLogged;
        printf("[MFL] 15/%02X fkt=%03X op=%X len=%u:", m.inst, m.fkt, m.op, (unsigned)m.len);
        for (size_t i = 0; i < m.len && i < 12; ++i) printf(" %02x", m.data[i]);
        printf("\n");
    }
    if (m.op != 0xC || !m.len) return;                      // Status only
    for (int i = 0; i < g_mflN; ++i) {
        if (g_mfl[i].fkt != m.fkt || g_mfl[i].value != m.data[0]) continue;
        const bool media = g_mfl[i].keycode != 5 && g_mfl[i].keycode != 6 && g_mfl[i].keycode != 84;
        if (media && access(kRouteBuilt, F_OK) != 0 &&
            !(g_wheelAuxOnly && g_lastSource == (int)g_auxSource && sessionRunning())) return;
        static unsigned lastFkt = 0, lastInst = 0, lastValue = 0;
        static long long lastMs = 0;
        const long long t = nowMs();
        if (m.fkt == lastFkt && m.inst == lastInst && m.data[0] == lastValue && t - lastMs < 40) return;
        lastFkt = m.fkt; lastInst = m.inst; lastValue = m.data[0]; lastMs = t;
        char line[48];
        int n = snprintf(line, sizeof(line), "K %u 1\nK %u 0\n", g_mfl[i].keycode, g_mfl[i].keycode);
        printf("[MFL->AA] key %u\n", g_mfl[i].keycode);
        forward(line, (size_t)n);
        return;
    }
}

// --trace: observe-only log of EVERY MOST message this client receives (header + first 48 payload bytes), to learn what the
// HMI sends to VideoApp's VideoConnectionMaster / VideoSink when a stock video page opens. Nothing is ever sent.
unsigned g_traced = 0;
int g_filter[8], g_filter_n = 0;          // --filter D7,D8: only these FBlocks (plus everything to/from our device)
unsigned g_mydev = 0;
void onTap(const nbt::most::View& m, nbt::most::MsgClass, void*) {
    static const size_t maxBytes = getenv("NBT_TRACE_FULL") ? 1400 : 48;   // NBT_TRACE_FULL=1: whole payload
    char line[4400]; int n;
    if (g_filter_n) {
        bool hit = g_mydev && (m.dst == g_mydev || m.src == g_mydev);
        for (int i = 0; i < g_filter_n && !hit; ++i) hit = m.fblock == g_filter[i];
        if (!hit) return;
    }
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    n = snprintf(line, sizeof(line), "%ld.%03ld %04X->%04X %02X/%02X fkt=%03X op=%X tx=%u var=%u/%u tag=%u len=%u:", (long)t.tv_sec,
                 t.tv_nsec / 1000000, m.src, m.dst, m.fblock, m.inst, m.fkt, m.op, m.txType, m.varTag, m.varVal, m.hdrTag,
                 (unsigned)m.len);
    for (size_t i = 0; i < m.len && i < maxBytes && n < (int)sizeof(line) - 4; ++i) n += snprintf(line + n, sizeof(line) - n, " %02x", m.data[i]);
    printf("%s\n", line);
    ++g_traced;
}

int probe() {
    const char* lib = getenv("NBT_DSI_LIB");
    if (!lib || !*lib) lib = "/opt/sys/lib/libsys_dsi_colibry.so.3";
    void* h = dlopen(lib, RTLD_NOW | RTLD_GLOBAL);
    printf("dlopen(%s) -> %s\n", lib, h ? "OK" : dlerror());
    if (!h) return 3;
    // each line: one symbol, or "a|b" = either the Evo name or the original-NBT name
    static const char* const syms[] = {
        "_ZN14CDSIConnectionC1Ev", "_ZN14CDSIConnection3addER10CDSIClient", "_ZN14CDSIConnection5startEv",
        "_ZN10CDSIClientC1EPKcS1_ii", "_ZN10CDSIClient15setNotificationEj",
        "_ZN11CDSIOStreamC1ER11CDSIChannelP13CDSITCPSocketiN3DSI11RequestTypeENS4_7CommandEjRK8SPartyIDS9_i|"
        "_ZN11CDSIOStreamC1ER11CDSIChannelR13CDSITCPSocketN3DSI11RequestTypeENS4_7CommandEjRK8SPartyIDS9_i",
        "_ZN11CDSIOStream5writeEPKvj|_ZN11CDSIOStream5writeIiEEvRKT_",
        "_ZN11CDSIOStream4sendEi", "_ZN11CDSIOStreamD1Ev", "_ZTV10CDSIClient", 0
    };
    int missing = 0;
    for (int i = 0; syms[i]; ++i) {
        char name[200]; snprintf(name, sizeof(name), "%s", syms[i]);
        char* alt = strchr(name, '|'); if (alt) *alt++ = 0;
        void* p = dlsym(h, name);
        const char* used = name;
        if (!p && alt) { p = dlsym(h, alt); used = alt; }
        printf("  %-100s %s\n", used, p ? "ok" : "MISSING");
        if (!p) ++missing;
    }
    printf(missing ? "NBT_KNOB_PROBE_MISSING %d\n" : "NBT_KNOB_PROBE_OK\n", missing);
    return missing ? 4 : 0;
}
}

// ---- --diag: UDS through the MOST diagnostic tunnel (no OBD cable) --------------------------------------------------
// As iDriveDeck (source/docs/MOST.md, most_link.c): FBlock 06 instance F0, FktID 050, OpType 0, to the device the registry
// names for key 06F0. Request [63][F0] 31 01 0F 0B <ecu> <len u16> <uds>; reply Status [src][tgt] 71 01 0F 0B <ecu>
// <len u16> <uds reply>. It reached only the engine computer (12) on their NBT EVO. Prints "DIAG <ecu> <reply hex>".
namespace diag {
pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
uint16_t target = 0;
std::vector<uint8_t> reply;
bool got = false, refused = false;
void onInfo(uint32_t id, const uint8_t* p, uint32_t len, void*) {   // registry: u32 count, then u16 address, u16 key
    if (id != nbt::most::kAttrRegistry || len < 4) return;
    const uint32_t n = nbt::most::rdLe32(p);
    for (uint32_t i = 0; i < n && 4 + i * 4 + 4 <= len; ++i)
        if (nbt::most::rdLe16(p + 6 + i * 4) == 0x06F0) {
            pthread_mutex_lock(&mx); target = nbt::most::rdLe16(p + 4 + i * 4); pthread_mutex_unlock(&mx);
        }
}
void onTunnel(const nbt::most::View& m, void*) {
    if (m.len < 4) return;
    pthread_mutex_lock(&mx);
    if (m.data[2] == 0x7F && m.data[3] == 0x31) refused = true;
    else if (m.len >= 9 && m.data[2] == 0x71 && m.data[3] == 0x01 && m.data[4] == 0x0F && m.data[5] == 0x0B) {
        const size_t n = (size_t)((m.data[7] << 8) | m.data[8]);
        if (9 + n <= m.len && !(n >= 3 && m.data[9] == 0x7F && m.data[11] == 0x78)) {   // 7F xx 78: still working
            reply.assign(m.data + 9, m.data + 9 + n); got = true;
        }
    }
    pthread_mutex_unlock(&mx);
}
int run(nbt::most::Client& most, const std::vector<std::pair<int, std::vector<uint8_t> > >& reqs) {
    most.setInfoTap(&onInfo, NULL);
    most.addDevCtrl(0x06F0);
    if (!most.addRoute(0x06, 0xF0, 0x050, nbt::most::kAny, &onTunnel, NULL) || !most.start("NBTPROJ_DIAG")) {
        printf("DIAG - NONE no MOST client\n");
        return 3;
    }
    for (int w = 0; w < 50 && most.state() != nbt::most::kUp; ++w) usleep(100000);
    uint16_t dst = 0;
    for (int w = 0; w < 30 && !dst; ++w) { pthread_mutex_lock(&mx); dst = target; pthread_mutex_unlock(&mx); if (!dst) usleep(100000); }
    if (!dst) { printf("DIAG - NONE no tunnel (no 06F0 in the registry)\n"); fflush(stdout); _exit(4); }
    printf("nbt_knob: diagnostic tunnel at 0x%04X\n", dst);
    for (size_t i = 0; i < reqs.size(); ++i) {
        nbt::most::Msg m;
        m.dst = dst; m.src = 0; m.fblock = 0x06; m.inst = 0xF0; m.fkt = 0x050; m.opType = 0x0;
        m.txType = 0; m.varTag = 1; m.varVal = 0; m.hdrTag = 0xFFFFu;
        const std::vector<uint8_t>& u = reqs[i].second;
        const uint8_t head[9] = { 0x63, 0xF0, 0x31, 0x01, 0x0F, 0x0B, (uint8_t)reqs[i].first, (uint8_t)(u.size() >> 8), (uint8_t)u.size() };
        m.data.assign(head, head + 9);
        m.data.insert(m.data.end(), u.begin(), u.end());
        pthread_mutex_lock(&mx); got = refused = false; reply.clear(); pthread_mutex_unlock(&mx);
        most.send(m);
        bool done = false;
        for (int w = 0; w < 100 && !done; ++w) {   // up to 5 s (responsePending included)
            usleep(50000);
            pthread_mutex_lock(&mx); done = got || refused; pthread_mutex_unlock(&mx);
        }
        pthread_mutex_lock(&mx);
        printf("DIAG %02X ", reqs[i].first);
        if (got) for (size_t k = 0; k < reply.size(); ++k) printf("%02X", reply[k]);
        else printf("NONE %s", refused ? "refused" : "timeout");
        printf("\n");
        pthread_mutex_unlock(&mx);
    }
    fflush(stdout);
    _exit(0);
}
}

// --- Car sensors for Android Auto (decoders ported from NBT-AAD car/vehicle.hpp and car/gps.hpp) ---
// Observe only: 05/00 fkt 621 speed, 626 driving direction, 228 gear, CB5 hand brake; 52/00 fkt 440 GPS fix; CD/01 C00
// GPS status (satellites, 3D fix), 203 heading. Decoded values go to kCarFile, read by the session (aa_video_capture.cpp).
// Those layouts come from an NBT EVO, so kCarLog records what this car really sends (every fkt seen with its first payload,
// bad lengths, and a summary of what is missing) to read after a drive. Off: NBT_CAR_SENSORS=0 or $R/car-sensors-off.
namespace car {
const char* const kCarFile = "/fs/ram3/nbt-aa-car";
const char* const kCarLog = "/fs/ram3/nbt-car-sensors.log";
pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
struct Seen { uint8_t fblock, inst; uint16_t fkt; uint8_t op; unsigned n; };
Seen seen[64];
int seenN = 0;
FILE* logf = NULL;
int logLines = 0;
bool dirty = false;
int cond = -1, gearRaw = -1, aaGear = -1, brake = -1, receiver = -1, sats = -1, usableLogged = -1;
bool haveSpeed = false, haveFix = false, haveCompass = false;
int32_t speedE3 = 0, lat = 0, lon = 0, fixSpeedE3 = -1, fixBearingE6 = -1, compassE6 = 0;
uint32_t speedMs = 0, speedFrameMs = 0, fixMs = 0, accE3 = 0, statusMs = 0, satsMs = 0, compassMs = 0;
uint8_t lastFix[32];
size_t lastFixLen = 0;
bool badLen[3] = { false, false, false };

uint32_t ms32() { return (uint32_t)nowMs(); }

void log(const char* fmt, ...) {
    if (!logf || logLines >= 4000) {   // RAM file, the boot.sh watcher copies it to logs/; restart it when it gets long
        if (logf) fclose(logf);
        logf = fopen(kCarLog, logLines ? "w" : "a");
        logLines = 0;
        if (!logf) return;
    }
    time_t now = time(NULL);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", localtime(&now));
    fprintf(logf, "%s ", ts);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(logf, fmt, ap);
    va_end(ap);
    fputc('\n', logf);
    fflush(logf);
    ++logLines;
}

void hex(char* out, size_t cap, const uint8_t* p, size_t n) {
    size_t o = 0;
    out[0] = 0;
    for (size_t i = 0; i < n && o + 3 < cap; ++i) o += snprintf(out + o, cap - o, "%02X", p[i]);
}

void noteSeen(const nbt::most::View& m) {
    for (int i = 0; i < seenN; ++i)
        if (seen[i].fblock == m.fblock && seen[i].inst == m.inst && seen[i].fkt == m.fkt && seen[i].op == m.op) { ++seen[i].n; return; }
    if (seenN >= 64) return;
    Seen s = { m.fblock, m.inst, m.fkt, m.op, 1 };
    seen[seenN++] = s;
    char h[100];
    hex(h, sizeof(h), m.data, m.len < 40 ? m.len : 40);
    log("first %02X/%02X fkt %03X op %X from %04X, %u bytes: %s", m.fblock, m.inst, m.fkt, m.op, m.src, (unsigned)m.len, h);
}

unsigned count(uint8_t fblock, uint8_t inst, uint16_t fkt) {
    for (int i = 0; i < seenN; ++i)
        if (seen[i].fblock == fblock && seen[i].inst == inst && seen[i].fkt == fkt && seen[i].op == 0xC) return seen[i].n;
    return 0;
}

void badLength(int k, const nbt::most::View& m, unsigned want) {
    if (badLen[k]) return;
    badLen[k] = true;
    log("bad length: %02X/%02X fkt %03X %u bytes, expected %u: not decoded", m.fblock, m.inst, m.fkt, (unsigned)m.len, want);
}

void onVehicle(const nbt::most::View& m) {
    if (m.fkt == 0x621) {
        if (m.len != 2) { badLength(0, m, 2); return; }
        const uint32_t now = ms32();
        if (speedFrameMs && now - speedFrameMs < 100) return;   // a copy per receiver
        speedFrameMs = now;
        const uint16_t raw = (uint16_t)((m.data[0] << 8) | m.data[1]);
        if (raw == 0xFFFF) return;
        const bool rev = cond == 1 ? false : cond == 2 ? true : gearRaw == 2;
        const int32_t v = (int32_t)((uint32_t)raw * 625u / 144u);
        if (!haveSpeed) log("speed: first reading raw %u = %d mm/s%s", raw, (int)v, rev ? " (reverse)" : "");
        haveSpeed = true;
        speedE3 = rev ? -v : v;
        speedMs = now;
        dirty = true;
    } else if (m.fkt == 0x626) {
        if (m.len >= 1) cond = m.data[0];
    } else if (m.fkt == 0x228) {
        if (m.len != 1) { badLength(1, m, 1); return; }
        const int raw = m.data[0];
        const int g = raw == 1 ? 0 : raw == 2 ? 102 : raw == 3 ? 101 : (raw >= 4 && raw <= 14) ? 100 : -1;
        gearRaw = raw;
        if (g < 0 || g == aaGear) return;
        log("gear: raw %d -> Android Auto %d", raw, g);
        aaGear = g;
        dirty = true;
    } else if (m.fkt == 0xCB5) {
        if (m.len != 1) { badLength(2, m, 1); return; }
        const int b = m.data[0] == 1 ? 0 : m.data[0] == 2 ? 1 : -1;
        if (b < 0 || b == brake) return;
        log("hand brake: raw %u -> %s", m.data[0], b ? "on" : "released");
        brake = b;
        dirty = true;
    }
}

// The position only goes to the phone with a recent CD/01 C00 status saying 3D fix; if this car never sends C00 at all, it
// goes ungated (logged), since the 440 payload says "no fix" itself.
void onGps(const nbt::most::View& m) {
    const size_t keep = m.len < sizeof(lastFix) ? m.len : sizeof(lastFix);
    if (m.len == lastFixLen && !memcmp(m.data, lastFix, keep)) return;   // a copy per receiver
    memcpy(lastFix, m.data, keep);
    lastFixLen = m.len;
    const uint8_t* p = m.data;
    if (m.len < 8) { log("gps: %u-byte 52/00 fkt 440, expected 23", (unsigned)m.len); return; }
    const uint32_t ulon = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    const uint32_t ulat = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) | ((uint32_t)p[6] << 8) | p[7];
    const double k = 3600000000.0 / 4294967296.0;
    const double dlon = (double)(int32_t)ulon * k, dlat = (double)(int32_t)ulat * k;
    const int32_t elon = (int32_t)(dlon < 0 ? dlon - 0.5 : dlon + 0.5), elat = (int32_t)(dlat < 0 ? dlat - 0.5 : dlat + 0.5);
    const bool ok = ulon != 0xFFFFFFFFu && ulat != 0xFFFFFFFFu && !(ulon == 0 && ulat == 0) && elat <= 900000000 &&
                    elat >= -900000000;
    static int lastOk = -1;
    static unsigned fixes = 0;
    if ((int)ok != lastOk) {
        if (ok) log("gps: fix, %u-byte payload, hdop raw %u", (unsigned)m.len, m.len >= 23 ? p[9] : 0);
        else log("gps: no fix (%u bytes)", (unsigned)m.len);
        lastOk = ok;
    }
    if (!ok) return;
    const uint32_t now = ms32();
    const bool statusFresh = statusMs && now - statusMs <= 5000;
    const bool usable = statusMs ? (statusFresh && receiver == 1) : true;
    const int u = usable ? (statusMs ? 1 : 2) : 0;
    if (u != usableLogged) {
        if (u == 1) log("gps: position goes to the phone (3D fix, %d satellites)", sats);
        else if (u == 2) log("gps: no CD/01 C00 status seen, position goes to the phone ungated");
        else log("gps: position held back: receiver %d, status %u ms old", receiver, (unsigned)(now - statusMs));
        usableLogged = u;
    }
    if (++fixes % 60 == 1) log("gps: fix #%u (%u bytes)", fixes, (unsigned)m.len);   // no position in the log
    if (!usable) return;
    lat = elat;
    lon = elon;
    const uint8_t hdop = m.len >= 23 ? p[9] : 0;
    accE3 = (hdop == 0 || hdop > 80) ? 10000 : (uint32_t)hdop * 500 < 2000 ? 2000 : (uint32_t)hdop * 500;
    fixSpeedE3 = fixBearingE6 = -1;
    if (m.len >= 23) {
        const int16_t s = (int16_t)((p[11] << 8) | p[12]);
        if (s >= 0 && s < 7000) {
            fixSpeedE3 = s * 10;
            if (s >= 200) fixBearingE6 = ((256 - (int32_t)p[13]) % 256) * 1406250;
        }
    }
    fixMs = now;
    haveFix = true;
    dirty = true;
}

void onStatus(const nbt::most::View& m) {
    if (m.fkt == 0xC00) {
        if (m.len < 10) { log("gps status: %u-byte CD/01 fkt C00, expected 10", (unsigned)m.len); return; }
        if (m.data[4] != receiver) log("gps status: receiver %d -> %u, %u satellites", receiver, m.data[4], m.data[6]);
        receiver = m.data[4];
        sats = (receiver == 3 || m.data[6] > 14) ? 0 : m.data[6];
        statusMs = satsMs = ms32();
        dirty = true;
    } else if (m.fkt == 0x203) {
        if (m.len < 7 || m.data[0] == 255) return;
        const int32_t b = ((256 - (int32_t)m.data[0]) % 256) * 1406250;
        const uint32_t now = ms32();
        if (haveCompass && b == compassE6 && now - compassMs < 500) return;   // a copy per receiver
        if (!haveCompass) log("compass: first heading raw %u", m.data[0]);
        haveCompass = true;
        compassE6 = b;
        compassMs = now;
        dirty = true;
    }
}

void onMsg(const nbt::most::View& m, void*) {
    if (m.op != 0xC) return;
    pthread_mutex_lock(&mx);
    noteSeen(m);
    if (m.fblock == 0x05) onVehicle(m);
    else if (m.fblock == 0x52 && m.fkt == 0x440) onGps(m);
    else if (m.fblock == 0xCD) onStatus(m);
    pthread_mutex_unlock(&mx);
}

bool attach(nbt::most::Client& most) {
    const char* e = getenv("NBT_CAR_SENSORS");
    if ((e && !strcmp(e, "0")) || !access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/car-sensors-off", F_OK)) {
        unlink(kCarFile);
        printf("[Knob] car sensors off\n");
        return false;
    }
    unlink(kCarFile);
    const bool ok = most.addRoute(0x05, 0x00, nbt::most::kAny, nbt::most::kOpStatus, &onMsg, NULL) &&
                    most.addRoute(0x52, 0x00, nbt::most::kAny, nbt::most::kOpStatus, &onMsg, NULL) &&
                    most.addRoute(0xCD, 0x01, nbt::most::kAny, nbt::most::kOpStatus, &onMsg, NULL);
    pthread_mutex_lock(&mx);
    log("nbt_knob start: car sensors %s (05/00 speed/gear/brake, 52/00 fkt 440 GPS, CD/01 C00/203)",
        ok ? "on" : "FAILED: no room for the MOST routes");
    pthread_mutex_unlock(&mx);
    if (!ok) printf("[Knob] no room for the car sensor routes\n");
    return ok;
}

void summary(const char* why) {
    char line[900];
    size_t o = 0;
    line[0] = 0;
    for (int i = 0; i < seenN && o + 24 < sizeof(line); ++i)
        o += snprintf(line + o, sizeof(line) - o, " %02X/%02X.%03X.%X=%u", seen[i].fblock, seen[i].inst, seen[i].fkt, seen[i].op,
                      seen[i].n);
    log("summary (%s): seen%s", why, seenN ? line : " nothing on 05/00, 52/00 or CD/01");
    static const struct { uint8_t fb, in; uint16_t fkt; const char* what; } want[] = {
        { 0x05, 0x00, 0x621, "speed" }, { 0x05, 0x00, 0x228, "gear" }, { 0x05, 0x00, 0xCB5, "hand brake" },
        { 0x52, 0x00, 0x440, "GPS fix" }, { 0xCD, 0x01, 0xC00, "GPS status" }, { 0xCD, 0x01, 0x203, "heading" } };
    o = 0;
    line[0] = 0;
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); ++i)
        if (!count(want[i].fb, want[i].in, want[i].fkt))
            o += snprintf(line + o, sizeof(line) - o, " %02X/%02X fkt %03X (%s);", want[i].fb, want[i].in, want[i].fkt,
                          want[i].what);
    if (o) log("summary (%s): MISSING%s  (gear/brake/speed only come once the car moves or shifts)", why, line);
}

// Main loop: the state file at most 4 times a second, a summary after 2 min and then every 15 min.
void writeIfNeeded() {
    static long long nextWrite = 0, nextSummary = 0;
    static int summaries = 0;
    const long long now = nowMs();
    pthread_mutex_lock(&mx);
    if (!nextSummary) nextSummary = now + 120000;
    if (now >= nextSummary) {
        summary(summaries++ ? "periodic" : "after 2 min");
        nextSummary = now + 900000;
    }
    if (!dirty || now < nextWrite) { pthread_mutex_unlock(&mx); return; }
    dirty = false;
    nextWrite = now + 250;
    char buf[512];
    int n = 0;
    if (haveSpeed) n += snprintf(buf + n, sizeof(buf) - n, "speed %d %u\n", (int)speedE3, speedMs);
    if (aaGear >= 0) n += snprintf(buf + n, sizeof(buf) - n, "gear %d\n", aaGear);
    if (brake >= 0) n += snprintf(buf + n, sizeof(buf) - n, "brake %d\n", brake);
    if (haveFix)
        n += snprintf(buf + n, sizeof(buf) - n, "fix %d %d %u %u %d %d\n", (int)lat, (int)lon, accE3, fixMs, (int)fixSpeedE3,
                      (int)fixBearingE6);
    if (sats >= 0) n += snprintf(buf + n, sizeof(buf) - n, "sats %d %u\n", sats, satsMs);
    if (haveCompass) n += snprintf(buf + n, sizeof(buf) - n, "compass %d %u\n", (int)compassE6, compassMs);
    pthread_mutex_unlock(&mx);
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s.tmp", kCarFile);
    if (FILE* f = fopen(tmp, "w")) {
        fwrite(buf, 1, (size_t)n, f);
        fclose(f);
        rename(tmp, kCarFile);
    }
}
}

int main(int argc, char** argv) {
    long seconds = 0;
    bool trace = false;
    bool oneShot = false;   // --once: send the --send messages then exit (handler experiments), no controller loop
    std::vector<std::pair<int, std::vector<uint8_t> > > diagReqs;
    // --send dst,fblock,inst,fkt,op,tx,varTag,varVal,tag[,hexbytes]   (hex, may be given several times; sent in order
    // 300 ms apart once the MOST link is up). src = our own device id.
    std::vector<nbt::most::Msg> sends;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--probe")) return probe();
        if (!strcmp(argv[i], "--trace")) trace = true;
        else if (!strcmp(argv[i], "--once")) oneShot = true;
        else if (!strcmp(argv[i], "--filter") && i + 1 < argc) {
            char* s = argv[++i];
            while (*s && g_filter_n < 8) { g_filter[g_filter_n++] = (int)strtoul(s, &s, 16); if (*s == ',') ++s; else break; }
        }
        else if (!strcmp(argv[i], "--send") && i + 1 < argc) {
            unsigned v[9]; char hex[2400] = "";
            int k = sscanf(argv[++i], "%x,%x,%x,%x,%x,%x,%x,%x,%x,%2399s", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], hex);
            if (k < 9) { fprintf(stderr, "bad --send %s\n", argv[i]); return 2; }
            nbt::most::Msg m;
            m.dst = (uint16_t)v[0]; m.src = 0; m.fblock = (uint8_t)v[1]; m.inst = (uint8_t)v[2]; m.fkt = (uint16_t)v[3];
            m.opType = (uint8_t)v[4]; m.txType = v[5]; m.varTag = v[6]; m.varVal = v[7]; m.hdrTag = v[8];
            for (size_t j = 0; k == 10 && hex[j] && hex[j + 1]; j += 2) { unsigned b; sscanf(hex + j, "%2x", &b); m.data.push_back((uint8_t)b); }
            sends.push_back(m);
        }
        else if (!strcmp(argv[i], "--diag") && i + 1 < argc) {   // --diag ECU,UDS  (hex, e.g. 12,19020C; repeatable)
            unsigned ecu; char hex[200] = "";
            if (sscanf(argv[++i], "%x,%199s", &ecu, hex) != 2) { fprintf(stderr, "bad --diag %s\n", argv[i]); return 2; }
            std::vector<uint8_t> u;
            for (size_t j = 0; hex[j] && hex[j + 1]; j += 2) { unsigned b; sscanf(hex + j, "%2x", &b); u.push_back((uint8_t)b); }
            diagReqs.push_back(std::make_pair((int)ecu, u));
        }
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atol(argv[++i]);
        else if (!strcmp(argv[i], "--fifo") && i + 1 < argc) g_fifo = argv[++i];
        else { fprintf(stderr, "usage: %s --probe | [--seconds N] [--fifo /fs/ram3/...]\n", argv[0]); return 2; }
    }
    if (strncmp(g_fifo, "/fs/ram3/", 9) || strstr(g_fifo, "..") || seconds < 0) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    signal(SIGPIPE, SIG_IGN);
    // handler experiments: send the messages under our own client name, then exit (does not touch the running controller)
    if (oneShot) {
        static nbt::most::Client sm;
        if (!sm.setTap(&onTap, NULL)) return 3;     // a consumer is needed for the link to come up; also prints replies
        if (!sm.start("NBTPROJ_KNOB")) return 3;   // a registered client name; a second one gets its own device id
        for (int w = 0; w < 50 && sm.state() != nbt::most::kUp && !g_stop; ++w) usleep(100000);
        if (sm.state() != nbt::most::kUp) { fprintf(stderr, "nbt_knob --once: MOST link not up\n"); return 3; }
        printf("nbt_knob --once: link up, own 0x%04X, sending %u message(s)\n", sm.deviceId(), (unsigned)sends.size());
        for (size_t i = 0; i < sends.size() && !g_stop; ++i) { printf("  send %u\n", (unsigned)i); sm.send(sends[i]); usleep(300000); }
        // the cluster's replies come late and bunched (seconds), so stay registered to catch them (the tap prints them)
        long waitMs = seconds > 0 ? seconds * 1000 : 4000;
        for (long e = 0; e < waitMs && !g_stop; e += 100) usleep(100000);
        return 0;
    }
    // The user's mapping: only BACK of the hard keys goes to the phone (unless overridden in the environment).
    setenv("NBT_KEY_MENU", "0", 0);
    setenv("NBT_KEY_OPTIONS", "0", 0);
    setenv("NBT_KEY_BACK", "4", 0);
    setenv("NBT_KEY_COM", "0", 0);
    setenv("NBT_KEY_MEDIA", "0", 0);
    setenv("NBT_KEY_NAV", "0", 0);
    setenv("NBT_KEY_MAP", "0", 0);

    // Steering-wheel voice button: a long press (>= 750 ms) also sends the Assistant key (84) to the phone when the
    // package folder has ptt-assistant. Off by default: iDrive's own long press already starts the phone's voice
    // assistant over Bluetooth, and both together would start it twice.
    if (!access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/ptt-assistant", F_OK)) setenv("NBT_PTT_ASSISTANT", "1", 1);
    static nbt::most::Client most;
    if (!diagReqs.empty()) return diag::run(most, diagReqs);
    static nbt::car::CcsInput ccs;
    if (!ccs.attach(most, nbt::car::readCcsConfig(), &onKnob, NULL)) return 3;
    if (!most.addRoute(0xE5, 0x01, 0xC20, 0xC, &onC20, NULL)) printf("[Knob] no room for the split-screen BACK route\n");
    g_wheelUp = wheelKey("NBT_WHEEL_UP", 87); g_wheelDown = wheelKey("NBT_WHEEL_DOWN", 88); g_wheelPush = wheelKey("NBT_WHEEL_PUSH", 85);
    if (!trace && access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/wheel-off", F_OK) != 0) {
        loadMflMap();
        if (!most.addRoute(0x15, nbt::most::kAny, nbt::most::kAny, nbt::most::kAny, &onMfl, NULL))
            printf("[Knob] no room for the steering wheel route\n");
    }
    if (!most.addRoute(0xE5, 0x0F, 0xC06, 0xC, &onE5Periodic, NULL)) printf("[Knob] no room for the HMI address route\n");
    if (!trace && !most.addRoute(0x20, nbt::most::kAny, 0xC08, nbt::most::kOpStatus, &onVolume, NULL))
        printf("[Knob] no room for the volume route\n");
    g_aaButton = wheelKey("NBT_AA_FAVORITE", 1);        // now only on (show request) / 0 = off
    if (trace) g_aaButton = 0;
    g_playAux = wheelKey("NBT_PLAY_AUX", 1) != 0 && !trace;
    g_navOpensAa = wheelKey("NBT_NAV_OPENS_AA", 1) != 0 && !trace;
    g_navAudio = wheelKey("NBT_NAV_AUDIO", 1) != 0 && !trace;
    g_navLongMs = wheelKey("NBT_NAV_LONG_MS", 700);
    g_pushLongMs = wheelKey("NBT_PUSH_LONG_MS", 700);
    g_trip = wheelKey("NBT_TRIP", 1) != 0 && !trace;
    if (g_trip && !most.addRoute(0xE0, 0x00, nbt::most::kAny, 0xC, &onTripStatus, NULL))
        printf("[Knob] no room for the trip computer route\n");
    g_callPause = wheelKey("NBT_CALL_PAUSE", 1) != 0 && !trace;
    g_backGuard = wheelKey("NBT_BACK_GUARD", 1) != 0 && !trace;
    g_tiltGuard = wheelKey("NBT_TILT_GUARD", 1) != 0 && !trace;
    {
        const char* v = getenv("NBT_AUX_SOURCE");
        if (v && *v) g_auxSource = (unsigned)strtoul(v, 0, 16) & 0xFF;
        g_auxPause = wheelKey("NBT_AUX_PAUSE", 1) != 0 && !trace;   // a --trace copy never sends keys
        g_auxResume = wheelKey("NBT_AUX_RESUME", 1) != 0;
        g_wheelAuxOnly = wheelKey("NBT_WHEEL_AUX_ONLY", 1) != 0;
    g_listHoldMs = wheelKey("NBT_LIST_HOLD_S", 4) * 1000;
    }
    if (!most.addRoute(0x03, 0x00, 0xC03, 0xC, &onSource, NULL)) printf("[Knob] no room for the audio source route\n");
    if (!most.addRoute(0x03, 0x00, 0x053, nbt::most::kAny, &onSourceResult, NULL)) printf("[Knob] no room for the switch result route\n");
    if (!most.addRoute(0x03, 0x00, 0x054, nbt::most::kAny, &onSourceResult, NULL)) printf("[Knob] no room for the remove result route\n");
    {
        const char* v = getenv("NBT_PROMPT_CONN");             // hex, 0 = no prompts over another source
        g_promptConn = trace ? 0 : (v && *v ? (unsigned)strtoul(v, 0, 16) : 0xB8u);
    }
    unlink(kPromptReady);
    unlink(kSourceFile);
    if (!trace) unlink("/fs/ram3/nbt-aa-call");
    const bool carSensors = !trace && car::attach(most);
    if (trace && !most.setTap(&onTap, NULL)) return 3;
    if (!most.start("NBTPROJ_KNOB")) return 3;
    printf("nbt_knob: observing the iDrive controller, forwarding to %s%s\n", g_fifo, seconds ? "" : " until SIGTERM");
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    long last_report = 0;
    if (!sends.empty()) {
        for (int w = 0; w < 50 && most.state() != nbt::most::kUp; ++w) usleep(100000);
        g_mydev = most.deviceId();
        printf("nbt_knob: link %s, own device 0x%04X, sending %u message(s)\n", nbt::most::linkStateName(most.state()), g_mydev,
               (unsigned)sends.size());
        for (size_t i = 0; i < sends.size() && !g_stop; ++i) { most.send(sends[i]); usleep(300000); }
    } else {
        for (int w = 0; w < 50 && most.state() != nbt::most::kUp; ++w) usleep(100000);
        g_mydev = most.deviceId();
    }
    bool subscribed = false;
    int counterAsks = 0;
    long long nextCounterAsk = 0;
    while (!g_stop) {
        usleep(20000);
        if (most.state() != nbt::most::kUp) subscribed = false;
        else if (!subscribed) subscribed = sourceNotification(most, true);   // answered with the current source
        // ask the controller for its counter (see g_selfDev): at start, again after 5 s and 30 s if no answer
        if (!trace && most.state() == nbt::most::kUp && counterAsks < 3 && nowMs() >= nextCounterAsk) {
            pthread_mutex_lock(&g_backMx);
            const bool known = g_counterKnown;
            pthread_mutex_unlock(&g_backMx);
            if (known) counterAsks = 3;
            else {
                g_selfDev = (uint16_t)most.deviceId();
                nbt::most::Msg q;
                q.txType = 0; q.varTag = 1; q.varVal = 0;
                q.dst = 0x3002; q.src = g_selfDev; q.fblock = 0xE5; q.inst = 0x01; q.fkt = 0xC20; q.opType = 0x1;
                q.hdrTag = 0xFFFFu;
                const bool ok = most.send(q);
                printf("[Knob] Get E5/01 C20 to the controller 3002 (counter): %s\n", ok ? "sent" : "FAILED");
                ++counterAsks;
                nextCounterAsk = nowMs() + (counterAsks == 1 ? 5000 : 25000);
            }
        }
        if (!trace && unlink("/fs/ram3/nbt-aa-hmi-nav") == 0) {
            pthread_mutex_lock(&g_backMx);
            g_navKeyPending = true;
            pthread_mutex_unlock(&g_backMx);
        }
        if (!trace) { sendGuardIfPending(most); sendBackIfPending(most); sendNavIfPending(most); }
        favouritesIfNeeded(most);
        playSwitchIfNeeded(most);
        navAudioIfNeeded(most);
        if (!trace) { navLongIfNeeded(); wheelLongIfNeeded(); tripIfNeeded(most); }
        if (!trace) promptRouteIfNeeded();
        voiceIfNeeded();
        callIfNeeded();
        if (carSensors) car::writeIfNeeded();
        clock_gettime(CLOCK_MONOTONIC, &t);
        long el = (long)(t.tv_sec - t0.tv_sec);
        if (seconds && el >= seconds) break;
        if (el - last_report >= 30) {
            last_report = el;
            pthread_mutex_lock(&g_mx);
            printf("[Knob] t=%lds link=%s forwarded=%u dropped=%u traced=%u\n", el, nbt::most::linkStateName(most.state()), g_sent,
                   g_dropped, g_traced);
            pthread_mutex_unlock(&g_mx);
        }
    }
    unlink(kPromptReady);
    if (g_promptChild) {
        kill(g_promptChild, SIGTERM);
        while (waitpid(g_promptChild, NULL, 0) < 0 && errno == EINTR) {}
    }
    if (subscribed) { sourceNotification(most, false); usleep(200000); }
    if (carSensors) { pthread_mutex_lock(&car::mx); car::summary("exit"); pthread_mutex_unlock(&car::mx); }
    printf("nbt_knob: end forwarded=%u dropped=%u\n", g_sent, g_dropped);
    fflush(stdout);
    _exit(0);   // the DSI library threads are not joined; leave without running their destructors
}

// nbt_knob - iDrive controller -> Android Auto key events for the original NBT (in the installed package, car-proven
// since 2026-11-07).
//
// Observe-only: it registers one DSI client on the MOST server and receives COPIES of the controller's status messages
// (FBlock 0xE5). Nothing is ever sent to the controller or any other function block; the HMI keeps receiving every event.
// The MOST/DSI client and the decoder are the NBT-AAD reference code (src/android_auto/knob/ref, PolyForm Noncommercial,
// notices kept), adapted for this NBT: libsys_dsi_colibry.so.3, MOSTSubSystemIntel.DSYSMOSTServer 4.4.
//
// Mapping wanted by the user (2026-11-06):
//   turn            -> AA rotary (keycode 65536, delta)   = focus forward / back in Android Auto
//   tilt up/down/left/right -> DPAD_UP/DOWN/LEFT/RIGHT (19..22)
//   push            -> DPAD_CENTER (23)
//   BACK key        -> BACK (4)
//   MENU, OPTION, COM, MEDIA, NAV, MAP -> NOT forwarded: they stay with iDrive (they leave the Android Auto page)
// Each event is one text line written to the FIFO the AA session reads (oneplus_native --capture-video, live mode):
//   "R <keycode> <delta>\n"   or   "K <keycode> <1 down|0 up>\n"
// While /fs/ram3/nbt-aa-hidden exists (Android Auto page not on screen) presses are not forwarded; releases always are,
// so the phone never keeps a key held down.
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
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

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

void onKnob(const nbt::car::CcsEvent& ev, void*) {
    char line[48];
    int n;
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

// Steering wheel keys (MOST FBlock 0x15, observe only; 2026-11-12). Every change of a function's first payload bytes is
// logged ("[Wheel] 15/02 fkt=513 op=C: 01"), so one drive with the skip keys pressed shows which function they are (the
// 2026-11-07 trace only has 401 = periodic and 513 = MODE key). The file mfl.map then turns them into Android Auto media
// keys without a rebuild; one line per key:  <fkt hex> <first payload byte hex> <Android key code>
//   e.g.  514 01 87     (87 = MEDIA_NEXT, 88 = MEDIA_PREVIOUS, 85 = MEDIA_PLAY_PAUSE)
// A mapped key is sent as down + up when that value appears, also while the Android Auto page is not on screen (the
// music goes on then). Nothing is sent to MOST, and iDrive still gets the key as well.
//
// Car 2026-11-13: the skip key of the radio panel is 15/0C fkt C07 (02 while pressed, 00 released; 01 presumably the
// other direction), the thumb wheel of the steering wheel is 15/02 fkt C30 (80 at rest, above / below 80 while turned).
// Both belong to the stock source ("Musiksammlung"), which then opens its next track and hangs on the amplifier input
// that nbt_a2i_play holds. So the value may also be a comparison (">80", "<80"), a rule fires once when it starts to
// match, skip keys are only taken while Android Auto plays (media.state state=2), and one second after a forwarded key
// the stock player is told to stop again. The file is read again whenever it has changed.
const char* const kWheelMap = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/mfl.map";
const char* const kMediaState = "/fs/ram3/nbt-aa-native/media.state";
struct WheelMap { unsigned fkt, value, key; char cmp; bool active; };
WheelMap g_wheel_map[16];
int g_wheel_map_n = 0;
time_t g_wheel_map_time = 0;
struct WheelSeen { unsigned fkt; unsigned char data[4]; unsigned len; unsigned logged; };
WheelSeen g_wheel_seen[24];
int g_wheel_seen_n = 0;

void loadWheelMap() {
    struct stat st;
    if (stat(kWheelMap, &st)) {
        if (g_wheel_map_n) printf("[Wheel] %s is gone: no key mappings\n", kWheelMap);
        g_wheel_map_n = 0;
        g_wheel_map_time = 0;
        return;
    }
    if (st.st_mtime == g_wheel_map_time) return;
    g_wheel_map_time = st.st_mtime;
    g_wheel_map_n = 0;
    FILE* f = fopen(kWheelMap, "r");
    char line[80];
    if (!f) return;
    while (g_wheel_map_n < 16 && fgets(line, sizeof(line), f)) {
        WheelMap m;
        char value[16];
        if (line[0] == '#' || sscanf(line, "%x %15s %u", &m.fkt, value, &m.key) != 3) continue;
        m.cmp = (value[0] == '<' || value[0] == '>') ? value[0] : '=';
        m.value = (unsigned)strtoul(value + (m.cmp == '=' ? 0 : 1), NULL, 16);
        m.active = false;
        if (m.key == 85 || m.key == 87 || m.key == 88 || m.key == 126 || m.key == 127) g_wheel_map[g_wheel_map_n++] = m;
    }
    fclose(f);
    printf("[Wheel] %d key mapping(s) from %s\n", g_wheel_map_n, kWheelMap);
}

// Android Auto is playing music right now (media.state from the session: "state=2")
bool aaPlaying() {
    char buf[400];
    int fd = open(kMediaState, O_RDONLY);
    if (fd < 0) return false;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = 0;
    return strstr(buf, "\nstate=2\n") != NULL;
}

void onWheel(const nbt::most::View& m, void*) {
    WheelSeen* s = 0;
    for (int i = 0; i < g_wheel_seen_n && !s; ++i)
        if (g_wheel_seen[i].fkt == m.fkt) s = &g_wheel_seen[i];
    if (!s) {
        if (g_wheel_seen_n >= 24) return;
        s = &g_wheel_seen[g_wheel_seen_n++];
        s->fkt = m.fkt;
        s->len = ~0u;
        s->logged = 0;
    }
    const unsigned len = m.len < 4 ? (unsigned)m.len : 4u;
    if (s->len == len && !memcmp(s->data, m.data, len)) return;   // repeated status: nothing new
    s->len = len;
    memcpy(s->data, m.data, len);
    if (s->logged < 200) {
        char text[64]; int n = 0;
        ++s->logged;
        for (size_t i = 0; i < m.len && i < 12; ++i) n += snprintf(text + n, sizeof(text) - n, " %02x", m.data[i]);
        text[n] = 0;
        printf("[Wheel] 15/%02X fkt=%03X op=%X:%s\n", m.inst, m.fkt, m.op, text);
    }
    if (!m.len) return;
    loadWheelMap();
    for (int i = 0; i < g_wheel_map_n; ++i) {
        WheelMap& r = g_wheel_map[i];
        char line[48];
        if (r.fkt != m.fkt) continue;
        const unsigned v = m.data[0];
        const bool match = r.cmp == '<' ? v < r.value : r.cmp == '>' ? v > r.value : v == r.value;
        const bool fire = match && !r.active;
        r.active = match;
        if (!fire) continue;
        if ((r.key == 87 || r.key == 88) && !aaPlaying()) {
            printf("[Wheel] key %u not taken: Android Auto is not playing\n", r.key);
            continue;
        }
        int n = snprintf(line, sizeof(line), "K %u 1\nK %u 0\n", r.key, r.key);
        printf("[Wheel->AA] media key %u\n", r.key);
        forward(line, (size_t)n);
        // the stock source got the same key and starts its own next track: stop it again (as nbt_a2i_play does at start)
        int rc = system("(sleep 1; LD_LIBRARY_PATH=/opt/mm/lib:/opt/sys/lib:/lib:/usr/lib /opt/mm/bin/mmecli -c "
                        "/dev/mme/multichannel stop >/dev/null 2>&1) &");
        (void)rc;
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

static long long nowMs() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

// ---- trip computer values for the Car Panel (read by libNbtCarPanel.so) ---------------------------------------------
namespace trip {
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
bool enabled() { const char* e = getenv("NBT_TRIP"); return !(e && e[0] == '0'); }   // NBT_TRIP=0 off
long long g_tripNextGet = 0;
static unsigned be16(const uint8_t* p) { return (unsigned)p[0] << 8 | p[1]; }
static void setTrip(int& v, int x) { if (v != x) { v = x; g_tripDirty = true; } }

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

    static nbt::most::Client most;
    if (!diagReqs.empty()) return diag::run(most, diagReqs);
    static nbt::car::CcsInput ccs;
    if (!ccs.attach(most, nbt::car::readCcsConfig(), &onKnob, NULL)) return 3;
    loadWheelMap();
    if (!most.addRoute(0x15, nbt::most::kAny, nbt::most::kAny, nbt::most::kAny, &onWheel, NULL))
        printf("[Wheel] no room on the MOST client: steering wheel keys are not observed\n");
    const bool carSensors = !trace && car::attach(most);
    trip::g_trip = trip::enabled() && !trace;
    if (trip::g_trip && !most.addRoute(0xE0, 0x00, nbt::most::kAny, 0xC, &trip::onTripStatus, NULL))
        printf("[Knob] no room for the trip computer route\n");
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
    while (!g_stop) {
        usleep(200000);
        if (carSensors) car::writeIfNeeded();
        if (!trace) trip::tripIfNeeded(most);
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
    if (carSensors) { pthread_mutex_lock(&car::mx); car::summary("exit"); pthread_mutex_unlock(&car::mx); }
    printf("nbt_knob: end forwarded=%u dropped=%u\n", g_sent, g_dropped);
    fflush(stdout);
    _exit(0);   // the DSI library threads are not joined; leave without running their destructors
}

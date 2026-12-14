// aa_media_out: Android Auto sound into one io-amp input of the NBT. See aa_media_out.hpp.
#include "aa_media_out.hpp"

#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../carplay/hq_resample.h"

namespace nbt {
namespace mediaout {
namespace {

// ---- A2I client (liba2i_client.so, layout and call order as nbt_a2i_beep, car-tested 2026-11-18) ----------------------
#pragma pack(push, 4)
struct A2ICfg {
    uint32_t magic, direction, field_08, mode, buffer_size, channels, bytes_per_sample, sample_rate, field_20;
    const char* endpoint_name;
    uint32_t channel_type, field_2c, sample_bits, field_34, timeout_ms, reserved[4];
};
#pragma pack(pop)
typedef int (*open_t)(void**, const A2ICfg*);
typedef int (*handle_t)(void*);
typedef int (*close_t)(void**);
typedef int (*getbuf_t)(void*, void**, size_t*);
typedef int (*write_t)(void*, const void*, size_t, uint32_t);
typedef const char* (*err_t)(int);

const int kNoBuffer = 0x14;        // GetBuffer: no free buffer yet
const unsigned kRate = 48000;      // the mix's rate (frames per second); a multichannel output plays kMultiRate
const unsigned kMultiRate = 44100, kMultiChannels = 8;
const char* const kOutOpen = "/fs/ram3/nbt-aa-out-open";   // the main output is open (nbt_knob asks for f3 after it)
const char* const kOutWant = "/fs/ram3/nbt-aa-out-want";   // nbt_knob asks us to open input_multich_0 before switching to f3
const char* const kAuxSourceFile = "/fs/ram3/nbt-aa-auxsource";

long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// ---- one Android Auto stream: 48 kHz stereo frames waiting to be played ----------------------------------------------
struct Stream {
    const char* name;
    unsigned rate, channels;       // what the phone sends (from the stream start, else the defaults)
    unsigned prebuffer, maxQueue, cutTo;   // frames: reserve before playing, queue limit, level after a cut
    int16_t* buf;                  // ring of stereo frames
    unsigned cap, rd, count;
    bool waiting;                  // collecting the reserve (start, or after running dry)
    bool active;                   // between the phone's stream start and stop
    double pos;                    // interpolation: position of the next output frame between prev and the next input
    int16_t prevL, prevR;
    bool havePrev;
    struct hqrs hq;                // another rate than 48 kHz: the polyphase converter (hq_resample.h)
    unsigned long long in, out, dry, cut;   // counters (frames)
    uint8_t channel;                // AA channel
    unsigned long long reported;   // frames (out + cut) already reported as consumed
    double carry;                  // fraction of a phone byte not reported yet

    void init(const char* n, unsigned r, unsigned ch, unsigned pre, unsigned maxq, unsigned cutto) {
        name = n; rate = r; channels = ch; prebuffer = pre; maxQueue = maxq; cutTo = cutto;
        cap = kRate * 2;           // 2 s
        buf = (int16_t*)calloc(cap, 4);
        rd = count = 0; waiting = true; active = false; pos = 0; havePrev = false; prevL = prevR = 0;
        memset(&hq, 0, sizeof(hq));
        in = out = dry = cut = 0;
        reported = 0; carry = 0; cutFlag = false;
    }
    void put(int16_t l, int16_t r) {
        if (count == cap) { rd = (rd + 1) % cap; --count; ++cut; }
        const unsigned w = (rd + count) % cap;
        buf[2 * w] = l; buf[2 * w + 1] = r;
        ++count;
    }
    static void emit(void* self, int l, int r) { ((Stream*)self)->put((int16_t)l, (int16_t)r); }
    // phone PCM (s16le, rate / channels of the stream) -> 48 kHz stereo frames: at 48 kHz as they came, else through the
    // polyphase converter (2026-12-13; linear interpolation, as before, only if its table could not be made)
    void push(const uint8_t* pcm, size_t len) {
        if (!buf) return;
        const unsigned ch = channels == 1 ? 1 : 2;
        const size_t frames = len / (2 * ch);
        const int16_t* s = (const int16_t*)pcm;
        in += frames;
        if (rate == kRate || rate == 0) {
            for (size_t i = 0; i < frames; ++i) put(s[i * ch], s[i * ch + ch - 1]);
        } else if (!hqrs_init(&hq, rate, kRate)) {
            for (size_t i = 0; i < frames; ++i) hqrs_push(&hq, s[i * ch], s[i * ch + ch - 1], emit, this);
        } else {
            // linear interpolation: output frames every rate/48000 input frames
            const double step = (double)rate / kRate;
            for (size_t i = 0; i < frames; ++i) {
                const int16_t l = s[i * ch], r = s[i * ch + ch - 1];
                if (!havePrev) { prevL = l; prevR = r; havePrev = true; pos = 0; }
                while (pos < 1.0) {
                    put((int16_t)(prevL + (l - prevL) * pos), (int16_t)(prevR + (r - prevR) * pos));
                    pos += step;
                }
                pos -= 1.0;
                prevL = l; prevR = r;
            }
        }
        if (count > maxQueue) {     // the phone ran ahead: keep the delay short
            const unsigned drop = count - cutTo;
            rd = (rd + drop) % cap; count -= drop; cut += drop;
            cutFlag = true;
        }
    }
    bool cutFlag;
    // one frame for the mixer; false while collecting the reserve or dry
    bool take(int& l, int& r) {
        if (waiting) {
            if (count < prebuffer) return false;
            waiting = false;
        }
        if (!count) { waiting = true; ++dry; return false; }
        l = buf[2 * rd]; r = buf[2 * rd + 1];
        rd = (rd + 1) % cap; --count; ++out;
        return true;
    }
    void reset() { cut += count; rd = count = 0; waiting = true; havePrev = false; pos = 0; if (hq.t) hqrs_reset(&hq); }
    // phone bytes behind the frames that left the queue since the last call
    size_t consumedBytes() {
        const unsigned long long gone = out + cut;
        if (gone <= reported) return 0;
        const double bytes = (double)(gone - reported) * rate / kRate * (channels == 1 ? 2 : 4) + carry;
        reported = gone;
        const size_t whole = (size_t)bytes;
        carry = bytes - whole;
        return whole;
    }
};

enum { S_MEDIA, S_GUIDE, S_SYSTEM, S_N };
Stream g_s[S_N];
pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
volatile bool g_stop = false;
bool g_running = false;
void* g_lib = 0;
open_t a_open; handle_t a_notify; close_t a_close; getbuf_t a_getbuf; write_t a_write; err_t a_err;
double g_duck = 1.0;               // media level: 1 normal, kDuck while a prompt / system sound plays
const double kDuck = 0.25;         // about -12 dB
const double kDuckStep = 1.0 / 2400;   // 50 ms ramp

ConsumedFn g_consumed = 0;
void* g_consumedUser = 0;

// ---- prompts while another source plays (2026-11-18) -------------------------------------------------------------
// The main output only plays while the car's source is Android Auto's (f3; f6 until 2026-12-06). On any other source (radio, Bluetooth,
// AUX, none) guidance and system sounds go to the second output (NBT_AA_PROMPT_OUT, input_stereo_3), which the
// amplifier plays while connection b8 (browser, interrupting: the main source is muted meanwhile) is built. nbt_knob
// owns the MOST link: it writes the current main source to kSourceFile, builds b8 while kPromptReq exists and writes
// kPromptReady once the amplifier has built it; until then the prompt waits (up to kPromptWaitMs).
const char* const kSourceFile = "/fs/ram3/nbt-aa-source";       // nbt_knob: main source (hex) or "none"
const char* const kPromptReq = "/fs/ram3/nbt-aa-prompt";         // here: a prompt waits, b8 wanted
const char* const kPromptReady = "/fs/ram3/nbt-aa-prompt-ready"; // nbt_knob: b8 is built
const char* const kPromptMuteFile = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/prompts-mute"; // Advanced: always mute via b8
const long long kPromptWaitMs = 2500, kPromptTailMs = 800;
unsigned g_aaSource = 0xf3;        // NBT_AUX_SOURCE: Android Auto's source (f6 until 2026-12-06)
bool g_elsewhere = false;          // prompts go to the prompt output (decided between prompts), under g_mx
bool g_ready = false;              // b8 built: the prompt output may take them, under g_mx
// Google Assistant while another source plays (car 2026-11-20: its reply came on the media stream, so it went to the
// main output, which the car does not play then). From the phone's VoiceSessionRequest START (session patch
// voice-session: kVoice) the media stream goes to the prompt output with the guidance; after STOP it stays there until
// no media sound has come for kVoiceQuietMs, so a reply that starts or ends after STOP is heard in full.
const char* const kVoice = "/fs/ram3/nbt-aa-voice";
const long long kVoiceQuietMs = 0;
bool g_voiceMedia = false;         // media goes to the prompt output, under g_mx

int streamFor(uint8_t ch) { return ch == 9 ? S_MEDIA : ch == 8 ? S_GUIDE : ch == 16 ? S_SYSTEM : -1; }

void clamp(int& v) { if (v > 32767) v = 32767; else if (v < -32768) v = -32768; }

// "Audio gain" (Advanced, user 2026-12-06; range -24 .. +24 dB and live scroll 2026-12-08): audio-gain in the package,
// in dB (-24 .. +24 in 3 dB steps; none = 0 dB, the level as before), plus /fs/ram3/nbt-aa-gain in RAM while turning
// the gauge (polled every 50 ms outside the audio thread for real-time feedback). Scales the mixed output (media and
// prompts, not calls, which go through the car's own call path) at once.
//
// Stereo-linked 2-band loudness maximizer (2026-12-08): below/at 0 dB pure linear scaling (20 ms click-free smoothing;
// at 0 dB every sample as it came, 2026-12-13: until then it went through the crossover's all-pass there too);
// above 0 dB an exact 250 Hz 2nd-order Linkwitz-Riley crossover (LP + (-HP) = 0.0000 dB flat all-pass) splits bass
// from mids/highs, compresses each band stereo-linked at 2:1 (instant attack / 40 ms release) into smooth per-band
// tanh saturation (20k bass / 24k highs) and a -0.34 dBFS (31500) output ceiling so every +3 dB step from 0 to +24 dB
// raises perceived loudness cleanly without bass-on-vocal intermodulation.
const char* const kGainFile = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/audio-gain";
const char* const kGainLive = "/fs/ram3/nbt-aa-gain";
const int kGainQ12[17] = {
    258, 365, 516, 728, 1029, 1453, 2053, 2900, 4096,
    5786, 8173, 11544, 16306, 23034, 32536, 45958, 64917
};   // 10^(dB/20) x 4096, -24 .. +24 dB
volatile int g_gainQ12 = 4096;
pthread_t g_gainThread;
bool g_gainThreadOn = false;
int gainOfDb(int db) { if (db < -24) db = -24; if (db > 24) db = 24; return kGainQ12[(db + 25) / 3]; }

struct GainLimiter {
    bool inited;
    int warm;   // frames the crossover has run since it was last at rest (kWarm before the gain may pass 1)
    double ll1, ll2, lh1, lh2;
    double rl1, rl2, rh1, rh2;
    double envL, envH;
    double gainSmooth;

    static double softclip(double x, double ceil, double knee) {
        const double t = knee * ceil;
        const double r = ceil - t;
        const double a = x < 0.0 ? -x : x;
        if (a <= t) return x;
        const double u = (a - t) / r;
        double y;
        if (u >= 3.0) y = ceil;
        else {
            const double u2 = u * u;
            y = t + r * (u * (27.0 + u2) / (27.0 + 9.0 * u2));
        }
        return x < 0.0 ? -y : y;
    }

    void reset(double initGain) {
        memset(this, 0, sizeof(*this));
        gainSmooth = initGain > 0.0 ? initGain : 1.0;
        inited = true;
    }

    void process(int& l, int& r, int gainQ12) {
        static const double kB0L =  0.000259224668422;
        static const double kB1L =  0.000518449336843;
        static const double kB2L =  0.000259224668422;
        static const double kB0H =  0.968058313599221;
        static const double kB1H = -1.936116627198442;
        static const double kB2H =  0.968058313599221;
        static const double kA1  = -1.935598177861599;
        static const double kA2  =  0.936635076535285;
        static const double kCeil = 31500.0;
        static const int kWarm = 960;   // 20 ms: 31 of the crossover's time constants
        const double targetG = (double)gainQ12 / 4096.0;
        if (!inited) reset(targetG);
        gainSmooth += (targetG - gainSmooth) * (1.0 / 960.0);
        if (fabs(targetG - gainSmooth) < 1e-7) gainSmooth = targetG;   // the glide ends on the setting: x1.0 at 0 dB
        const double inL = (double)l, inR = (double)r;
        double fl, fr;
        // at 1 and below only scaled, and the crossover rests (2026-12-13; it ran all the time): going above 0 dB it
        // starts from rest and runs kWarm frames with the gain held at 1, so its state is settled when the gain passes 1
        if (targetG <= 1.0 && gainSmooth <= 1.0) {
            if (warm) { ll1 = ll2 = lh1 = lh2 = rl1 = rl2 = rh1 = rh2 = 0.0; warm = 0; }
            envL *= (1.0 - 1.0 / 1920.0);
            envH *= (1.0 - 1.0 / 1920.0);
            if (gainSmooth == 1.0) return;   // x 1: as they are (no float to int: two x87 control word switches each)
            fl = inL * gainSmooth;   // no all-pass (it turned the highs over, -180 degrees towards 20 kHz)
            fr = inR * gainSmooth;
            l = (int)(fl >= 0.0 ? fl + 0.5 : fl - 0.5);
            r = (int)(fr >= 0.0 ? fr + 0.5 : fr - 0.5);
            return;
        }
        if (warm < kWarm) {
            ++warm;
            if (gainSmooth > 1.0) gainSmooth = 1.0;   // held at 1 while the crossover settles
        }
        const double lLp = kB0L * inL + ll1;
        ll1 = kB1L * inL - kA1 * lLp + ll2;
        ll2 = kB2L * inL - kA2 * lLp;
        const double lHp = -(kB0H * inL + lh1);
        lh1 = kB1H * inL + kA1 * lHp + lh2;
        lh2 = kB2H * inL + kA2 * lHp;
        const double rLp = kB0L * inR + rl1;
        rl1 = kB1L * inR - kA1 * rLp + rl2;
        rl2 = kB2L * inR - kA2 * rLp;
        const double rHp = -(kB0H * inR + rh1);
        rh1 = kB1H * inR + kA1 * rHp + rh2;
        rh2 = kB2H * inR + kA2 * rHp;
        if (gainSmooth <= 1.0) {
            envL *= (1.0 - 1.0 / 1920.0);
            envH *= (1.0 - 1.0 / 1920.0);
            fl = inL * gainSmooth;   // only scaled: no all-pass (it turned the highs over, -180 degrees towards 20 kHz)
            fr = inR * gainSmooth;
        } else {
            const double g = gainSmooth;
            const double xlL = lLp * g, xlR = rLp * g;
            const double xhL = lHp * g, xhR = rHp * g;
            const double alL = fabs(xlL), alR = fabs(xlR);
            const double ahL = fabs(xhL), ahR = fabs(xhR);
            const double al = alL > alR ? alL : alR;
            const double ah = ahL > ahR ? ahL : ahR;
            if (al > envL) envL = al;
            else envL += (al - envL) * (1.0 / 1920.0);   // 40 ms release at 48 kHz
            if (ah > envH) envH = ah;
            else envH += (ah - envH) * (1.0 / 1920.0);
            const double gl = envL > 16000.0 ? sqrt(16000.0 / envL) : 1.0;
            const double gh = envH > 16000.0 ? sqrt(16000.0 / envH) : 1.0;
            const double blL = softclip(xlL * gl, 20000.0, 0.60);
            const double blR = softclip(xlR * gl, 20000.0, 0.60);
            const double bhL = softclip(xhL * gh, 24000.0, 0.65);
            const double bhR = softclip(xhR * gh, 24000.0, 0.65);
            const double ml = softclip(blL + bhL, kCeil, 0.82);
            const double mr = softclip(blR + bhR, kCeil, 0.82);
            if (g < 1.25) {
                const double wet = (g - 1.0) * 4.0;
                const double dl = softclip(inL * g, kCeil, 0.85);   // dry: the input, as at 0 dB (crossfade in the glide)
                const double dr = softclip(inR * g, kCeil, 0.85);
                fl = dl + (ml - dl) * wet;
                fr = dr + (mr - dr) * wet;
            } else {
                fl = ml;
                fr = mr;
            }
        }
        l = (int)(fl >= 0.0 ? fl + 0.5 : fl - 0.5);
        r = (int)(fr >= 0.0 ? fr + 0.5 : fr - 0.5);
    }
};
GainLimiter g_mainLim, g_promptLim;
void* gainPoll(void*) {
    int last = 4096;
    bool wasLive = false;
    int flashTicks = 0;
    while (!g_stop) {
        char b[16] = {0};
        bool have = false, got = false;
        if (FILE* f = fopen(kGainLive, "r")) {
            got = fgets(b, sizeof(b), f) != 0;
            fclose(f);
            wasLive = true;
            have = true;
        } else if (wasLive || flashTicks <= 0) {
            wasLive = false;
            flashTicks = 20;   // 20 * 50 ms = 1 s
            if (FILE* f = fopen(kGainFile, "r")) {
                got = fgets(b, sizeof(b), f) != 0;
                fclose(f);
            }
            have = true;
        }
        if (have) {
            const int g = got ? gainOfDb(atoi(b)) : 4096;
            if (g != last) { printf("AA_MEDIA_OUT audio gain: x%.2f (%s)\n", g / 4096.0, got ? b : "0 dB"); last = g; }
            g_gainQ12 = g;
        }
        --flashTicks;
        usleep(50000);
    }
    return 0;
}

double g_mFade = 0.0, g_mLastL = 0.0, g_mLastR = 0.0, g_mTailL = 0.0, g_mTailR = 0.0;

// main output: media, plus guidance / system unless they go elsewhere
void mixMain(int16_t* o, size_t frames) {
    const int gain = g_gainQ12;
    pthread_mutex_lock(&g_mx);
    for (size_t i = 0; i < frames; ++i) {
        int ml = 0, mr = 0, gl = 0, gr = 0, sl = 0, sr = 0;
        const bool m = !(g_voiceMedia && g_elsewhere) && g_s[S_MEDIA].take(ml, mr);   // else on the prompt output
        bool g = false, s = false;
        if (!g_elsewhere) { g = g_s[S_GUIDE].take(gl, gr); s = g_s[S_SYSTEM].take(sl, sr); }
        const bool prompt = !g_elsewhere && (g || s || !g_s[S_GUIDE].waiting || !g_s[S_SYSTEM].waiting);
        if (prompt && g_duck > kDuck) g_duck -= kDuckStep;
        else if (!prompt && g_duck < 1.0) {
            g_duck += kDuckStep / 10;   // slower back up (0.5 s)
            if (g_duck > 1.0) g_duck = 1.0;   // exactly 1 (2026-12-13), whatever the rounding of the steps
        }
        if (m) {
            if (g_s[S_MEDIA].cutFlag) {
                g_s[S_MEDIA].cutFlag = false;
                g_mFade = 0.0;
                g_mTailL = g_mLastL;
                g_mTailR = g_mLastR;
            }
            if (g_mFade < 1.0) {
                g_mFade += 1.0 / 192.0;   // 4 ms click-free fade-in / crossfade on underrun or cut
                if (g_mFade > 1.0) g_mFade = 1.0;
            }
            g_mLastL = (double)ml * g_mFade + g_mTailL * (1.0 - g_mFade);
            g_mLastR = (double)mr * g_mFade + g_mTailR * (1.0 - g_mFade);
        } else {
            g_mFade = 0.0;
            g_mLastL *= 0.985;   // smooth ~1.4 ms decay on underrun instead of a step click
            g_mLastR *= 0.985;
            if (fabs(g_mLastL) < 1.0) g_mLastL = 0.0;
            if (fabs(g_mLastR) < 1.0) g_mLastR = 0.0;
            g_mTailL = g_mLastL;
            g_mTailR = g_mLastR;
        }
        int l, r;
        if (m && g_mFade == 1.0 && g_duck == 1.0) {
            l = ml + gl + sl;   // what the line below gives then (x 1.0 + tail x 0.0), without two float to int
            r = mr + gr + sr;
        } else {
            l = (int)(g_mLastL * g_duck) + gl + sl;
            r = (int)(g_mLastR * g_duck) + gr + sr;
        }
        g_mainLim.process(l, r, gain);
        clamp(l); clamp(r);
        o[2 * i] = (int16_t)l; o[2 * i + 1] = (int16_t)r;
    }
    pthread_mutex_unlock(&g_mx);
}

// prompt output: guidance + system (+ media during the Assistant) once b8 is built, else silence
void mixPrompt(int16_t* o, size_t frames) {
    pthread_mutex_lock(&g_mx);
    const bool go = g_elsewhere && g_ready;
    const int gain = g_gainQ12;
    for (size_t i = 0; i < frames; ++i) {
        int gl = 0, gr = 0, sl = 0, sr = 0, ml = 0, mr = 0;
        if (go) {
            g_s[S_GUIDE].take(gl, gr); g_s[S_SYSTEM].take(sl, sr);
            if (g_voiceMedia) g_s[S_MEDIA].take(ml, mr);
        }
        int l = gl + sl + ml, r = gr + sr + mr;
        g_promptLim.process(l, r, gain);
        clamp(l); clamp(r);
        o[2 * i] = (int16_t)l; o[2 * i + 1] = (int16_t)r;
    }
    pthread_mutex_unlock(&g_mx);
}

void reportConsumed() {
    if (!g_consumed) return;
    size_t done[S_N];
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < S_N; ++i) done[i] = g_s[i].consumedBytes();
    pthread_mutex_unlock(&g_mx);
    for (int i = 0; i < S_N; ++i)
        if (done[i]) g_consumed(g_s[i].channel, done[i], g_consumedUser);
}

// ---- one A2I output -------------------------------------------------------------------------------------------------
// F3 (user 2026-12-04/06, OrpheeGT's finding): our music plays as main source f3, iDrive's Online Entertainment 1,
// instead of f6 (GitHub issue #73: in cars with rear-seat screens f6 belongs to the rear and the car refuses it, so no
// music). f3 plays io-amp input input_multich_0, which takes 8 channels, 16-bit, 44.1 kHz: left on channel 0, right on
// 1, zeros on 2..7, in 4096-byte buffers (256 frames, 5.8 ms; 11 in flight = about 64 ms of reserve as before, 3 if the
// input refuses 11). Only the first program to open that input is heard: it is opened at the session start and kept
// open, and nbt_knob asks for f3 only once /fs/ram3/nbt-aa-out-open says so. The mix stays 48 kHz stereo (the phone
// sends music only at 48 kHz); one 48 -> 44.1 kHz conversion at this output (fillMulti). The car accepted f3 on
// 2026-11-18 (no OE coding).
// Package size (2026-11-18): 1024-byte packages (5.3 ms) meant ~190 packages a second, and the writer polled
// GetNotification every millisecond in between: about 1000 wakeups a second per output, competing with the session
// and the decoder for the CPU (knob input on the Android Auto picture became slow). Now 4096-byte packages (21 ms), and
// the writer sleeps until shortly before the next
// package is due. NBT_A2I_BUF / NBT_A2I_PACKAGES override; if the input refuses the size, the car-tested 1024 x 2.
struct Out {
    const char* name;
    char endpoint[48];
    void* h;
    unsigned primed;
    bool multich;                  // input_multich_0 (f3): 8 channels at 44.1 kHz, else 2 at 48 kHz
    unsigned rate, frameBytes;     // what the input was opened with
    unsigned pkgBytes, pkgs;
    long long pkgMs;               // play time of one package
    long long lastWrite;           // ms of the last Out_Write
    unsigned long long polls, writes;   // GetNotification calls / packages written (stats)
};
Out g_main = {"main", "", 0, 0, false, 0, 0, 0, 0, 0, 0, 0, 0}, g_prompt = {"prompt", "", 0, 0, false, 0, 0, 0, 0, 0, 0, 0, 0};
// Car 2026-11-18 with the decoder mode: our queue never ran dry and the phone was paced by the acks, yet the sound was
// choppy at times while the CPU peaked (94 % over 0.1 s): with 2 packages io-amp has only one package (21 ms) of slack,
// so a writer thread that runs late leaves a gap. Now 3 packages (one more in reserve, 64 ms in all) and the writer
// threads run above the normal application priorities (NBT_A2I_PRIO, default 21, SCHED_RR; 0 = leave as is).
unsigned g_pkgBytes = 4096, g_pkgs = 3;
int g_prio = 21;

void raisePriority(const char* who) {
    if (g_prio <= 0) return;
    struct sched_param sp;
    int policy = 0;
    pthread_getschedparam(pthread_self(), &policy, &sp);
    const int was = sp.sched_priority;
    sp.sched_priority = g_prio;
    const int rc = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
    printf("AA_MEDIA_OUT %s writer priority %d -> %d%s\n", who, was, g_prio, rc ? " FAILED" : "");
}
pthread_t g_mainThread, g_promptThread;
bool g_promptThreadOn = false;

bool openWith(Out& o, unsigned bytes, unsigned pkgs) {
    A2ICfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    o.multich = strstr(o.endpoint, "multich") != 0;
    o.rate = o.multich ? kMultiRate : kRate;
    o.frameBytes = (o.multich ? kMultiChannels : 2) * 2;
    cfg.magic = 0x02000000; cfg.direction = 0; cfg.field_08 = 1; cfg.mode = pkgs; cfg.buffer_size = bytes;
    cfg.channels = o.multich ? kMultiChannels : 2; cfg.bytes_per_sample = 2; cfg.sample_rate = o.rate;
    cfg.endpoint_name = o.endpoint;
    cfg.channel_type = 1; cfg.sample_bits = 0; cfg.field_34 = 0x05555555; cfg.timeout_ms = 2000;
    o.h = 0; o.primed = 0; o.lastWrite = 0;
    const int rc = a_open(&o.h, &cfg);
    printf("AA_MEDIA_OUT %s: A2I_Client_Open('%s', %u bytes x%u, %u ch %u Hz) rc=%d %s\n", o.name, o.endpoint, bytes,
           pkgs, o.frameBytes / 2, o.rate, rc, rc && a_err ? a_err(rc) : "");
    if (rc || !o.h) { o.h = 0; return false; }
    o.pkgBytes = bytes; o.pkgs = pkgs;
    o.pkgMs = (long long)bytes / o.frameBytes * 1000 / o.rate;
    if (o.pkgMs < 1) o.pkgMs = 1;
    return true;
}

bool openOut(Out& o) {
    if (strstr(o.endpoint, "multich")) return openWith(o, 4096, 11) || openWith(o, 4096, 3);   // f3, see above
    if (openWith(o, g_pkgBytes, g_pkgs)) return true;
    if (g_pkgBytes == 1024 && g_pkgs == 2) return false;
    return openWith(o, 1024, 2);   // car-tested 2026-11-18
}

void closeOut(Out& o) {
    if (o.h) { a_close(&o.h); o.h = 0; printf("AA_MEDIA_OUT %s: closed\n", o.name); }
}

// one buffer: wait for the input to ask, fill, hand back. false = nothing done (caller loops). The first buffers are
// filled at once (2, as before; with more than 3 in flight, all but one: f3's 11), then one per package time.
unsigned primeCount(const Out& o) { return o.pkgs > 3 ? o.pkgs - 1 : 2; }
bool pump(Out& o, void (*fill)(int16_t*, size_t)) {
    void* buf = 0;
    size_t size = 0;
    if (o.primed >= primeCount(o)) {
        // the next package is due about one package time after the last write; sleep until 2 ms before, then poll
        const long long due = o.lastWrite + o.pkgMs - 2, now = nowMs();
        if (due - now > 1) { usleep((useconds_t)(due - now) * 1000); return false; }
        ++o.polls;
        if (a_notify(o.h) != 0) { usleep(1000); return false; }
    }
    int rc = a_getbuf(o.h, &buf, &size);
    if (rc == kNoBuffer && o.primed < primeCount(o)) { usleep(2000); return false; }
    if (rc || !buf || !size) { usleep(2000); return false; }
    fill((int16_t*)buf, size / o.frameBytes);
    reportConsumed();
    rc = a_write(o.h, buf, size, 0);
    if (rc) {
        printf("AA_MEDIA_OUT %s: Out_Write rc=%d %s\n", o.name, rc, a_err ? a_err(rc) : "");
        usleep(20000);
        return false;
    }
    ++o.primed;
    ++o.writes;
    o.lastWrite = nowMs();
    return true;
}

void logStats() {
    static unsigned long long lastPolls = 0, lastWrites = 0;
    static long long lastAt = 0;
    const long long now = nowMs();
    if (lastAt && now > lastAt)
        printf("AA_MEDIA_OUT main: %u bytes x%u (%u ch), %llu polls / %llu packages in %lld s\n", g_main.pkgBytes, g_main.pkgs,
               g_main.frameBytes / 2,
               g_main.polls - lastPolls, g_main.writes - lastWrites, (now - lastAt) / 1000);
    lastPolls = g_main.polls; lastWrites = g_main.writes; lastAt = now;
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < S_N; ++i) {
        const Stream& t = g_s[i];
        if (t.in || t.out)
            printf("AA_MEDIA_OUT %s: in=%llu out=%llu queued=%u dry=%llu cut=%llu frames (%u Hz %u ch)\n", t.name,
                   t.in, t.out, t.count, t.dry, t.cut, t.rate, t.channels);
    }
    pthread_mutex_unlock(&g_mx);
}

// the main output on input_multich_0 (f3): the 48 kHz stereo mix to 44.1 kHz through the polyphase converter
// (hq_resample.h, 2026-12-13: flat to 20 kHz, images and aliases 100 dB down; until then a straight line between two
// samples, -5.3 dB at 20 kHz and a 10 kHz tone with an alias at 6.1 kHz 24 dB below it), as 8 channels (L, R, 6 zeros);
// the mix is taken 64 frames ahead. Linear as before only if the filter's table could not be made.
struct Resample { double pos; int pl, pr, cl, cr; int16_t blk[2 * 64]; unsigned n, i; bool started; struct hqrs hq; };
Resample g_rs;
void rsNext(int& l, int& r) {
    if (g_rs.i >= g_rs.n) { mixMain(g_rs.blk, 64); g_rs.n = 64; g_rs.i = 0; }
    l = g_rs.blk[2 * g_rs.i]; r = g_rs.blk[2 * g_rs.i + 1];
    ++g_rs.i;
}
void rsPull(void*, int* l, int* r) { rsNext(*l, *r); }
void fillMulti(int16_t* o, size_t frames) {
    if (!hqrs_init(&g_rs.hq, kRate, kMultiRate)) {
        for (size_t k = 0; k < frames; ++k) {
            int16_t* f = o + kMultiChannels * k;
            int l, r;
            hqrs_pull(&g_rs.hq, rsPull, 0, &l, &r);
            f[0] = (int16_t)l; f[1] = (int16_t)r;
            for (unsigned c = 2; c < kMultiChannels; ++c) f[c] = 0;
        }
        return;
    }
    const double step = (double)kRate / kMultiRate;
    if (!g_rs.started) { rsNext(g_rs.pl, g_rs.pr); rsNext(g_rs.cl, g_rs.cr); g_rs.pos = 0; g_rs.started = true; }
    for (size_t k = 0; k < frames; ++k) {
        while (g_rs.pos >= 1.0) { g_rs.pl = g_rs.cl; g_rs.pr = g_rs.cr; rsNext(g_rs.cl, g_rs.cr); g_rs.pos -= 1.0; }
        int16_t* f = o + kMultiChannels * k;
        f[0] = (int16_t)(g_rs.pl + (int)((g_rs.cl - g_rs.pl) * g_rs.pos));
        f[1] = (int16_t)(g_rs.pr + (int)((g_rs.cr - g_rs.pr) * g_rs.pos));
        for (unsigned c = 2; c < kMultiChannels; ++c) f[c] = 0;
        g_rs.pos += step;
    }
}

int carSource();

// input_multich_0 is shared with Music Collection (HDD) / CD / USB and io-amp only plays the first client to open it.
// Keep it open only while f3 is active or nbt_knob is switching to f3 (kOutWant), so HDD playback is never muted.
bool mainWanted() {
    if (!g_main.multich) return true;
    if (access(kOutWant, F_OK) == 0) return true;
    const int src = carSource();
    if (src == (int)g_aaSource) return true;
    if (src == -1 && access(kAuxSourceFile, F_OK) != 0) return true;   // standalone run without nbt_knob
    return false;
}

void* mainWriter(void*) {
    raisePriority("main");
    unsigned long long writes = 0;
    long long nextLog = nowMs() + 10000, nextWant = 0, retryOpen = 0;
    void (*fill)(int16_t*, size_t) = g_main.multich ? fillMulti : mixMain;
    static int16_t discard[2 * 960];
    while (!g_stop) {
        const long long now = nowMs();
        if (g_main.multich && now >= nextWant) {
            const bool want = mainWanted();
            nextWant = now + 20;
            if (want && !g_main.h && now >= retryOpen) {
                memset(&g_rs, 0, sizeof(g_rs));
                g_mainLim.reset((double)g_gainQ12 / 4096.0);
                g_mFade = g_mLastL = g_mLastR = g_mTailL = g_mTailR = 0.0;
                if (openOut(g_main)) {
                    if (FILE* f = fopen(kOutOpen, "w")) { fprintf(f, "%s\n", g_main.endpoint); fclose(f); }
                    printf("AA_MEDIA_OUT main: opened on demand (f3 active/requested)\n");
                } else {
                    retryOpen = now + 250;
                }
            } else if (!want && g_main.h) {
                unlink(kOutOpen);
                closeOut(g_main);
                memset(&g_rs, 0, sizeof(g_rs));
                g_mainLim.reset((double)g_gainQ12 / 4096.0);
                g_mFade = g_mLastL = g_mLastR = g_mTailL = g_mTailR = 0.0;
                printf("AA_MEDIA_OUT main: closed (another car source active)\n");
            }
        }
        if (g_main.h) {
            if (pump(g_main, fill)) ++writes;
        } else {
            mixMain(discard, 960);   // 20 ms at 48 kHz: drain streams and keep Android Auto audio acks flowing
            reportConsumed();
            usleep(20000);
        }
        if (nowMs() >= nextLog) { nextLog = nowMs() + 30000; logStats(); }
    }
    printf("AA_MEDIA_OUT main writer ended after %llu buffers\n", writes);
    return 0;
}

// the car's main source from nbt_knob: -1 unknown (no file yet), -2 none
int carSource() {
    FILE* f = fopen(kSourceFile, "r");
    if (!f) return -1;
    char b[16] = {0};
    const bool ok = fgets(b, sizeof(b), f) != 0;
    fclose(f);
    if (!ok) return -1;
    if (!strncmp(b, "none", 4)) return -2;
    return (int)strtoul(b, 0, 16);
}

// prompt control + prompt output (opened only while a prompt goes over b8)
void* promptWriter(void*) {
    raisePriority("prompt");
    bool requested = false, gaveUp = false, muteOnPrompt = false;
    long long requestedAt = 0, lastPrompt = 0, nextCheck = 0, nextMuteCheck = 0, lastVoiceMedia = 0;
    while (!g_stop) {
        const long long now = nowMs();
        if (now >= nextCheck) {
            nextCheck = now + 50;
            if (now >= nextMuteCheck) {
                nextMuteCheck = now + 1000;
                muteOnPrompt = access(kPromptMuteFile, F_OK) == 0;
            }
            const int src = carSource();
            // Default: when listening to Android Auto (f3), mix prompts over music and duck music to 25% (matching
            // CarPlay). When "Always mute audio when announcing navigation" (prompts-mute) is ticked, always route
            // prompts over b8 so music is muted instead.
            const bool onAa = !muteOnPrompt && (src == -1 || src == (int)g_aaSource);
            const bool voice = access(kVoice, F_OK) == 0;
            pthread_mutex_lock(&g_mx);
            const Stream& g = g_s[S_GUIDE];
            const Stream& s = g_s[S_SYSTEM];
            const Stream& m = g_s[S_MEDIA];
            if (voice || m.count) lastVoiceMedia = now;   // sound queued, not just a started stream
            if (voice && !onAa && !g_voiceMedia) {
                g_voiceMedia = true;
                printf("AA_MEDIA_OUT Google Assistant while source %04x plays: media over b8 too\n", src < 0 ? 0xffff : src);
            } else if (g_voiceMedia && (onAa || now - lastVoiceMedia >= kVoiceQuietMs)) {
                g_voiceMedia = false;     // back to the main output
                printf("AA_MEDIA_OUT Google Assistant over: media back on the main output\n");
            }
            const bool pending = g.count || g.active || s.count || s.active || g_voiceMedia;
            if (pending) lastPrompt = now;
            if (!pending && !requested && now - lastPrompt >= kPromptTailMs) {
                g_elsewhere = !onAa;      // only between prompts, never in the middle of one
                gaveUp = false;
            }
            const bool want = g_elsewhere && !gaveUp && (pending || now - lastPrompt < kPromptTailMs);
            pthread_mutex_unlock(&g_mx);
            if (want && !requested) {
                // kPromptReady is not removed here (car 2026-11-20): nbt_knob may already have built b8 for the
                // Assistant and then never writes it again; nbt_knob removes it itself whenever b8 goes
                if (FILE* f = fopen(kPromptReq, "w")) fclose(f);
                requested = true;
                requestedAt = now;
                printf("AA_MEDIA_OUT prompt while source %04x plays: b8 requested\n", src < 0 ? 0xffff : src);
                if (!g_prompt.h) openOut(g_prompt);
            }
            if (requested) {
                const bool ready = access(kPromptReady, F_OK) == 0;
                pthread_mutex_lock(&g_mx);
                if (ready && !g_ready) printf("AA_MEDIA_OUT b8 built after %lld ms: prompt plays\n", now - requestedAt);
                g_ready = ready && g_prompt.h;
                if (!ready && now - requestedAt > kPromptWaitMs && !gaveUp) {
                    gaveUp = true;            // no b8: let the main output take the prompt (inaudible, but no stall)
                    g_elsewhere = false;
                    printf("AA_MEDIA_OUT b8 not built within %lld ms: prompt dropped\n", kPromptWaitMs);
                }
                pthread_mutex_unlock(&g_mx);
            }
            if (requested && !want) {
                unlink(kPromptReq);
                requested = false;
                pthread_mutex_lock(&g_mx);
                g_ready = false;
                pthread_mutex_unlock(&g_mx);
                printf("AA_MEDIA_OUT prompt over: b8 released\n");
                closeOut(g_prompt);
            }
        }
        if (g_prompt.h) pump(g_prompt, mixPrompt);
        else usleep(20000);
    }
    if (requested) unlink(kPromptReq);
    closeOut(g_prompt);
    return 0;
}

} // namespace

void setConsumedCallback(ConsumedFn fn, void* user) { g_consumed = fn; g_consumedUser = user; }

bool start(const char* endpoint) {
    if (g_running) return true;
    g_lib = dlopen("/opt/sys/lib/liba2i_client.so", RTLD_NOW);
    if (!g_lib) g_lib = dlopen("liba2i_client.so", RTLD_NOW);
    if (!g_lib) { printf("AA_MEDIA_OUT no liba2i_client.so: %s\n", dlerror()); return false; }
    a_open = (open_t)dlsym(g_lib, "A2I_Client_Open");
    a_notify = (handle_t)dlsym(g_lib, "A2I_Client_GetNotification");
    a_close = (close_t)dlsym(g_lib, "A2I_Client_Close");
    a_getbuf = (getbuf_t)dlsym(g_lib, "A2I_Client_GetBuffer");
    a_write = (write_t)dlsym(g_lib, "A2I_Client_Out_Write");
    a_err = (err_t)dlsym(g_lib, "A2I_Client_GetErrorDescription");
    if (!a_open || !a_notify || !a_close || !a_getbuf || !a_write) {
        printf("AA_MEDIA_OUT A2I symbols missing\n");
        return false;
    }
    if (const char* b = getenv("NBT_A2I_BUF")) if (*b) g_pkgBytes = (unsigned)strtoul(b, 0, 0);
    if (const char* n = getenv("NBT_A2I_PACKAGES")) if (*n) g_pkgs = (unsigned)strtoul(n, 0, 0);
    if (g_pkgBytes < 256 || g_pkgBytes > 65536 || (g_pkgBytes & 3)) g_pkgBytes = 4096;
    if (g_pkgs < 2 || g_pkgs > 16) g_pkgs = 3;
    if (const char* q = getenv("NBT_A2I_PRIO")) if (*q) g_prio = atoi(q);
    if (g_prio > 60) g_prio = 60;
    snprintf(g_main.endpoint, sizeof(g_main.endpoint), "%s", endpoint);
    g_main.multich = strstr(g_main.endpoint, "multich") != 0;
    if (g_main.multich) {
        unlink(kOutOpen);   // mainWriter opens input_multich_0 on demand for f3
    } else {
        if (!openOut(g_main)) return false;
        if (FILE* f = fopen(kOutOpen, "w")) { fprintf(f, "%s\n", g_main.endpoint); fclose(f); }
    }
    // reserve before playing / queue limit / level after a cut (frames at 48 kHz). Prompts may wait up to ~2 s for b8.
    g_s[S_MEDIA].init("media", 48000, 2, 4800, 24000, 9600);     // 100 ms / 500 ms / 200 ms
    g_s[S_GUIDE].init("guidance", 48000, 1, 2400, 92000, 48000); // 50 ms / ~1.9 s
    g_s[S_SYSTEM].init("system", 16000, 1, 2400, 92000, 48000);
    g_s[S_MEDIA].channel = 9; g_s[S_GUIDE].channel = 8; g_s[S_SYSTEM].channel = 16;
    // the filter tables, made now rather than in the first buffer (a few ms each); kept for the life of the program
    g_hqrs_off = access(HQRS_OFF_FILE, F_OK) == 0;
    if (g_main.multich && !hqrs_table(kRate, kMultiRate))
        printf("AA_MEDIA_OUT 48 -> 44.1 kHz by a straight line (%s)\n", g_hqrs_off ? "audio-linear" : "no filter table");
    hqrs_table(16000, kRate);
    if (const char* a = getenv("NBT_AUX_SOURCE")) if (*a) g_aaSource = (unsigned)strtoul(a, 0, 16);
    g_stop = false;
    if (pthread_create(&g_mainThread, 0, mainWriter, 0)) {
        printf("AA_MEDIA_OUT no writer thread\n");
        closeOut(g_main);
        return false;
    }
    const char* p = getenv("NBT_AA_PROMPT_OUT");
    if (p && *p) {
        snprintf(g_prompt.endpoint, sizeof(g_prompt.endpoint), "%s", p);
        unlink(kPromptReq);
        g_promptThreadOn = pthread_create(&g_promptThread, 0, promptWriter, 0) == 0;
        printf("AA_MEDIA_OUT prompts while another source plays -> %s over b8: %s\n", p, g_promptThreadOn ? "on" : "FAILED");
    }
    g_gainThreadOn = pthread_create(&g_gainThread, 0, gainPoll, 0) == 0;   // "Audio gain"
    g_running = true;
    return true;
}

void stop() {
    if (!g_running) return;
    g_stop = true;
    pthread_join(g_mainThread, 0);
    if (g_promptThreadOn) pthread_join(g_promptThread, 0);
    g_promptThreadOn = false;
    if (g_gainThreadOn) pthread_join(g_gainThread, 0);
    g_gainThreadOn = false;
    unlink(kOutOpen);
    closeOut(g_main);
    g_running = false;
    printf("AA_MEDIA_OUT closed\n");
}

void onAudio(uint8_t channel, const uint8_t* pcm, size_t len) {
    const int i = streamFor(channel);
    if (i < 0 || !g_running) return;
    pthread_mutex_lock(&g_mx);
    g_s[i].push(pcm, len);
    pthread_mutex_unlock(&g_mx);
}

void onState(uint8_t channel, bool started, uint32_t rate, uint32_t channels) {
    const int i = streamFor(channel);
    if (i < 0 || !g_running) return;
    pthread_mutex_lock(&g_mx);
    Stream& t = g_s[i];
    t.active = started;
    if (started) {
        if (rate) t.rate = rate;
        if (channels) t.channels = channels;
        t.havePrev = false; t.pos = 0;
        if (t.hq.t) hqrs_reset(&t.hq);
    } else if (t.count) {
        t.waiting = false;           // the stream ended: play the rest even if it is shorter than the reserve
    }
    pthread_mutex_unlock(&g_mx);
    printf("AA_MEDIA_OUT %s stream %s (%u Hz, %u ch)\n", t.name, started ? "started" : "stopped", t.rate, t.channels);
}

} // namespace mediaout
} // namespace nbt

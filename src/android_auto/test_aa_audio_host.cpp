// Host test: Android Auto's sound through aa_media_out.cpp to f3 (input_multich_0, 44.1 kHz), sample by sample.
// SPDX-License-Identifier: GPL-3.0-only
//
//   g++ -std=gnu++0x -O1 -Wall -Isrc/android_auto src/android_auto/test_aa_audio_host.cpp -lpthread -ldl -lm -o test_aa
//   ./test_aa        (exit 0 = every check passed)
//
// The phone's music (48 kHz) goes stream -> queue -> mix -> gain -> 48 -> 44.1 kHz (fillMulti). At the level setting's
// 0 dB what f3 gets must be the music through the converter of hq_resample.h and nothing else, bit for bit: from the
// start (after the 4 ms fade-in), after a guidance prompt (once the duck is back) and after the level went to +3 dB and
// back. Tones keep their level with the rest at the 16-bit floor; 16 kHz guidance is converted as cleanly; the phone's
// bytes are reported played exactly (flow control).
#include "aa_media_out.cpp"
#include "../carplay/hq_resample.h"   // (aa_media_out.cpp has it since 2026-12-13; here for the ideal output)

#include <vector>

using namespace nbt::mediaout;

static int g_failed, g_checks;
static void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) ++g_failed;
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
}

static unsigned g_seed = 12345;
static int noise() {
    g_seed = g_seed * 1103515245u + 12345u;
    return (int)((g_seed >> 8) & 0xffff) - 32768;
}

static size_t g_acked[32];
static void acked(uint8_t ch, size_t bytes, void*) { g_acked[ch & 31] += bytes; }

// as start() leaves it, without the A2I library and threads
static void fresh() {
    for (int i = 0; i < S_N; ++i) { free(g_s[i].buf); memset(&g_s[i], 0, sizeof(g_s[i])); }
    g_s[S_MEDIA].init("media", 48000, 2, 4800, 24000, 9600);
    g_s[S_GUIDE].init("guidance", 48000, 1, 2400, 92000, 48000);
    g_s[S_SYSTEM].init("system", 16000, 1, 2400, 92000, 48000);
    g_s[S_MEDIA].channel = 9; g_s[S_GUIDE].channel = 8; g_s[S_SYSTEM].channel = 16;
    memset(&g_rs, 0, sizeof(g_rs));
    g_mainLim.reset(1.0);
    g_promptLim.reset(1.0);
    g_mFade = g_mLastL = g_mLastR = g_mTailL = g_mTailR = 0.0;
    g_duck = 1.0;
    g_elsewhere = g_ready = g_voiceMedia = false;
    g_gainQ12 = 4096;
    g_main.multich = true;
    g_running = true;
    memset(g_acked, 0, sizeof(g_acked));
    setConsumedCallback(acked, 0);
}

// least squares: the tone of `hz` in x (one channel of `stride`), its level against amp (dB) and the rest (dB)
static void tone(const int16_t* x, unsigned n, unsigned stride, double rate, double hz, double amp, double* level,
                 double* rest) {
    const double w = 2.0 * M_PI * hz / rate;
    double ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, e = 0;
    for (unsigned i = 0; i < n; ++i) {
        const double s = sin(w * i), c = cos(w * i), v = x[i * stride];
        ss += s * s; cc += c * c; sc += s * c; xs += v * s; xc += v * c;
    }
    const double det = ss * cc - sc * sc, a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det;
    for (unsigned i = 0; i < n; ++i) {
        const double d = x[i * stride] - a * sin(w * i) - b * cos(w * i);
        e += d * d;
    }
    *level = 20.0 * log10(sqrt(a * a + b * b) / amp);
    *rest = 10.0 * log10((e / n) / ((a * a + b * b) / 2.0) + 1e-30);
}

// `frames` stereo 48 kHz frames of `in` to the phone's media channel in 20 ms packets, f3's output pulled in step
// (0.2 s ahead first, as the reserve); `hook` before each packet with the output frame number. Returns the frames made.
static unsigned play(const std::vector<int16_t>& in, unsigned frames, std::vector<int16_t>& out,
                     void (*hook)(unsigned)) {
    const unsigned pkt = 960;
    unsigned at = 0, made = 0;
    out.assign((size_t)frames * kMultiChannels, 0);
    while (at < 9600) { onAudio(9, (const uint8_t*)&in[2 * at], pkt * 4); at += pkt; }
    while (at + pkt <= frames) {
        if (hook) hook(made);
        onAudio(9, (const uint8_t*)&in[2 * at], pkt * 4);
        at += pkt;
        const unsigned want = (unsigned)((unsigned long long)(at - 9600) * kMultiRate / kRate) - made;
        fillMulti(&out[(size_t)made * kMultiChannels], want);
        made += want;
        reportConsumed();
    }
    return made;
}

// what f3 must get: the music with mixMain's fade-in (4 ms from 0) through the converter, nothing else
struct Collect { std::vector<int16_t>* v; };
static void collect(void* c, int l, int r) { ((Collect*)c)->v->push_back((int16_t)l); ((Collect*)c)->v->push_back((int16_t)r); }
static std::vector<int16_t> ideal(const std::vector<int16_t>& in, unsigned frames) {
    std::vector<int16_t> v;
    Collect c = {&v};
    struct hqrs h;
    memset(&h, 0, sizeof(h));
    hqrs_init(&h, 48000, 44100);
    double fade = 0.0;
    for (unsigned i = 0; i < frames; ++i) {
        int l = in[2 * i], r = in[2 * i + 1];
        if (fade < 1.0) {
            fade += 1.0 / 192.0;
            if (fade > 1.0) fade = 1.0;
            l = (int)((double)l * fade);
            r = (int)((double)r * fade);
        }
        hqrs_push(&h, l, r, collect, &c);
    }
    return v;
}

static unsigned firstOff(const std::vector<int16_t>& out, const std::vector<int16_t>& want, unsigned from,
                         unsigned to) {
    for (unsigned k = from; k < to; ++k)
        if (out[(size_t)k * kMultiChannels] != want[2 * k] || out[(size_t)k * kMultiChannels + 1] != want[2 * k + 1]) {
            printf("      frame %u: %d / %d, wanted %d / %d\n", k, out[(size_t)k * kMultiChannels],
                   out[(size_t)k * kMultiChannels + 1], want[2 * k], want[2 * k + 1]);
            return k;
        }
    return to;
}

static void guidanceAtHalfSecond(unsigned k) {   // a 16 kHz mono prompt of 0.25 s at 0.5 s
    static bool sent;
    if (k == 0) sent = false;
    if (sent || k < 22050) return;
    sent = true;
    onState(8, true, 16000, 1);
    std::vector<int16_t> p(4000);
    for (unsigned i = 0; i < p.size(); ++i) p[i] = (int16_t)lrint(8000.0 * sin(2.0 * M_PI * 1000.0 * i / 16000.0));
    onAudio(8, (const uint8_t*)&p[0], p.size() * 2);
    onState(8, false, 0, 0);
}

static void gainUpAndBack(unsigned k) {   // +3 dB from 0.5 s to 1 s
    if (k >= 22050 && k < 44100) g_gainQ12 = 5786;
    else g_gainQ12 = 4096;
}

int main() {
    const unsigned frames = 48000 * 3;
    std::vector<int16_t> in(2 * frames), out;
    char what[200];

    // 1. noise at 0 dB: f3 gets the converter's frames, bit for bit (until 2026-12-13: the crossover's all-pass at 0 dB
    // and a straight line from 48 to 44.1 kHz)
    g_seed = 4242;
    for (unsigned i = 0; i < 2 * frames; ++i) in[i] = (int16_t)noise();
    std::vector<int16_t> want = ideal(in, frames);
    fresh();
    unsigned made = play(in, frames, out, 0);
    unsigned k = firstOff(out, want, 0, made);
    snprintf(what, sizeof(what), "AA music at 0 dB: f3 gets the music through the converter, bit for bit, from the "
             "first frame (%u of %u)", k, made);
    check(k == made && made > 120000, what);

    // 2. a guidance prompt (16 kHz) over the music: ducked, then bit for bit again once the duck is back up
    fresh();
    made = play(in, frames, out, guidanceAtHalfSecond);
    k = firstOff(out, want, 88200, made);
    snprintf(what, sizeof(what), "after a guidance prompt: bit for bit again from 2 s on, the duck exactly 1 (%.17g)",
             g_duck);
    check(k == made && g_duck == 1.0, what);
    check(firstOff(out, want, 23000, 25000) < 25000, "during the prompt the music is ducked / mixed (not bit for bit)");
    {   // the prompt ends near 0.72 s; the duck takes 0.41 s back up from x0.25: 0.82-0.91 s is the music alone, lower
        double eOut = 0.0, eIn = 0.0;
        for (unsigned j = 36000; j < 40000; ++j) {
            const double ol = out[(size_t)j * kMultiChannels], orr = out[(size_t)j * kMultiChannels + 1];
            eOut += ol * ol + orr * orr;
            eIn += (double)want[2 * j] * want[2 * j] + (double)want[2 * j + 1] * want[2 * j + 1];
        }
        snprintf(what, sizeof(what), "the duck coming back up after the prompt (0.82-0.91 s): the music %.1f dB down",
                 10.0 * log10(eOut / eIn));
        check(eOut < 0.5 * eIn && eOut > 0.01 * eIn, what);
    }

    // 3. the level to +3 dB and back to 0 dB: bit for bit again (the glide ends on 1.0 exactly)
    fresh();
    made = play(in, frames, out, gainUpAndBack);
    k = firstOff(out, want, 88200, made);
    snprintf(what, sizeof(what), "level +3 dB and back to 0 dB: bit for bit again from 2 s on (gain %.17g)",
             g_mainLim.gainSmooth);
    check(k == made && g_mainLim.gainSmooth == 1.0, what);

    // 4. tones: level and the rest at f3 (the straight line: -1.3 dB and -22 dB at 10 kHz, -5.3 dB at 20 kHz)
    static const double hz[] = {1000.0, 10000.0, 18000.0, 20000.0};
    for (unsigned q = 0; q < 4; ++q) {
        for (unsigned i = 0; i < frames; ++i)
            in[2 * i] = in[2 * i + 1] = (int16_t)lrint(20000.0 * sin(2.0 * M_PI * hz[q] * i / 48000.0));
        fresh();
        made = play(in, frames, out, 0);
        double level, rest;
        tone(&out[8192 * kMultiChannels], made - 8192, kMultiChannels, 44100.0, hz[q], 20000.0, &level, &rest);
        snprintf(what, sizeof(what), "AA %.0f Hz at f3: %+.4f dB, rest %.1f dB (16-bit floor -91)", hz[q], level, rest);
        check(fabs(level) < 0.01 && rest < -88.0, what);
    }

    // 5. guidance at 16 kHz alone: 16 -> 48 -> 44.1 kHz, clean; and every byte of it reported played
    for (unsigned q = 0; q < 2; ++q) {
        const double f = q ? 6000.0 : 1000.0;
        fresh();
        onState(8, true, 16000, 1);
        std::vector<int16_t> p(16000);   // 1 s (the queue holds up to 92000 frames at 48 kHz)
        for (unsigned i = 0; i < p.size(); ++i) p[i] = (int16_t)lrint(16000.0 * sin(2.0 * M_PI * f * i / 16000.0));
        onAudio(8, (const uint8_t*)&p[0], p.size() * 2);
        onState(8, false, 0, 0);
        std::vector<int16_t> o((size_t)48000 * kMultiChannels);
        fillMulti(&o[0], 48000);
        reportConsumed();
        double level, rest;
        tone(&o[4096 * kMultiChannels], 36000, kMultiChannels, 44100.0, f, 16000.0, &level, &rest);
        snprintf(what, sizeof(what), "AA guidance 16 kHz, %.0f Hz at f3: %+.4f dB, rest %.1f dB; %zu of %zu bytes acked",
                 f, level, rest, g_acked[8], p.size() * 2);
        check(fabs(level) < 0.01 && rest < -85.0 && g_acked[8] + 6 >= p.size() * 2 && g_acked[8] <= p.size() * 2, what);
    }

    // 6. the limiter's crossover only where it is used (2026-12-13; it ran all the time): at 0 dB it rests and every
    // sample passes; to +3 dB the gain holds at 1 for its 960 frames from rest, then rises
    {
        GainLimiter lim;
        lim.reset(1.0);
        bool rest = true, held = true;
        g_seed = 31;
        for (unsigned i = 0; i < 24000 + 960 + 10; ++i) {
            const int x = noise() / 4;
            int l = x, r = x;
            lim.process(l, r, i < 24000 ? 4096 : 5786);
            if (i < 24000) rest = rest && lim.ll1 == 0.0 && lim.lh1 == 0.0 && lim.warm == 0 && l == x && r == x;
            else if (i < 24000 + 960) held = held && lim.gainSmooth == 1.0;
            else if (i == 24000 + 961) held = held && lim.gainSmooth > 1.0;
        }
        check(rest, "AA limiter at 0 dB: the crossover rests (no work, state 0), every sample as it came");
        check(held, "AA limiter to +3 dB: the gain held at 1 for the crossover's 960 frames from rest, then rising");

        // below 0 dB (-6 dB: x 2053 / 4096): after the glide each sample times the gain, rounded
        GainLimiter low;
        low.reset(1.0);
        bool scaled = true;
        g_seed = 77;
        for (unsigned i = 0; i < 24000; ++i) {
            const int x = noise();
            int l = x, r = -x;
            low.process(l, r, 2053);
            const double v = x * (2053.0 / 4096.0);
            const int w = (int)(v >= 0.0 ? v + 0.5 : v - 0.5);
            if (i >= 16000) scaled = scaled && l == w && r == -w;
        }
        check(scaled && low.gainSmooth == 2053.0 / 4096.0, "AA limiter at -6 dB: every sample x 0.50122, rounded (after "
              "the glide)");
    }

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

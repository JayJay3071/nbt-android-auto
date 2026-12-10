/* nbt_carplay host test: the mix rate of cp_audio.c (g_rate) and what it does to the sound on the way to the output.
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Kammelleon
 *
 *   gcc -std=gnu99 -O1 -Wall -Wextra -Isrc/carplay src/carplay/test_audio_rate_host.c -lpthread -lrt -ldl -lm -o test_rate
 *   ./test_rate        (exit 0 = every check passed)
 *
 * With the mix at the main output's 44.1 kHz: resample() hands a 44.1 kHz stream's frames on unchanged, the output
 * step hands the mix on unchanged, and a tone through the whole way (stream -> queue -> mix -> gain at 0 dB -> output)
 * keeps its level with nothing else added. The same tone with the mix at 48 kHz, as it was, is printed next to it.
 * The call ring gets the same samples at either mix rate, and the prompt output still gets 48 kHz.
 */
#include "cp_audio.c"

struct cp_options g_opt;
volatile int g_stop;
static long long g_clock = 1000000;
static int g_failed, g_checks;

void say(const char* fmt, ...) { (void)fmt; }
long long ms_now(void) { return g_clock; }
void sleep_ms(unsigned ms) { g_clock += ms; }
int file_read(const char* path, void* buf, unsigned size) { (void)path; (void)buf; (void)size; return -1; }
void flag_clear(const char* path) { (void)path; }
void flag_set(const char* path, const char* text) { (void)path; (void)text; }
unsigned get16(const unsigned char* p) { return (unsigned)(p[0] << 8 | p[1]); }
unsigned get32(const unsigned char* p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
void put16le(unsigned char* p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
void put32le(unsigned char* p, unsigned v) { put16le(p, v); put16le(p + 2, v >> 16); }
void input_media_key(unsigned code) { (void)code; }
void net_close(int s) { (void)s; }
int net_recvfrom(int s, void* b, int n, int t, struct net_addr* from) { (void)s; (void)b; (void)n; (void)t; (void)from; return -1; }
int net_udp(unsigned short port, unsigned short* bound) { (void)port; (void)bound; return -1; }
int aead_open(const unsigned char key[32], const unsigned char nonce[12], const unsigned char* aad, unsigned aadn,
              const unsigned char* in, unsigned n, unsigned char* out)
{
    (void)key; (void)nonce; (void)aad; (void)aadn; (void)in; (void)n; (void)out;
    return -1;
}
int audio_format(unsigned long long format, int* codec, int* rate, int* channels) { (void)format; (void)codec; (void)rate; (void)channels; return -1; }
struct bp* bp_add(struct bp* array, struct bp* v) { (void)array; return v; }
struct bp* bp_dict(void) { return 0; }
struct bp* bp_int(long long v) { (void)v; return 0; }
struct bp* bp_set(struct bp* dict, const char* key, struct bp* v) { (void)dict; (void)key; return v; }
struct bp* bp_uint(unsigned long long v) { (void)v; return 0; }
const char* codec_name(int codec) { (void)codec; return "?"; }
int decoder_channels(const struct decoder* d) { (void)d; return 2; }
void decoder_close(struct decoder* d) { (void)d; }
struct decoder* decoder_open(int codec, int rate, int channels) { (void)codec; (void)rate; (void)channels; return 0; }
int decoder_rate(const struct decoder* d) { (void)d; return 0; }
int decoder_run(struct decoder* d, const unsigned char* in, unsigned n, short* out, unsigned max) { (void)d; (void)in; (void)n; (void)out; (void)max; return 0; }
void tel_call_pcm(const short* pcm, unsigned frames, unsigned channels, unsigned rate) { (void)pcm; (void)frames; (void)channels; (void)rate; }
void tel_ring_pcm(const short* pcm, unsigned frames, unsigned channels, unsigned rate) { (void)pcm; (void)frames; (void)channels; (void)rate; }
int tel_route(const char* audio_type) { (void)audio_type; return 0; }
void tel_stream(const char* audio_type, int open) { (void)audio_type; (void)open; }

static void check(int ok, const char* what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        printf("FAIL  %s\n", what);
    } else
        printf("ok    %s\n", what);
}

/* everything cp_audio.c keeps between frames, as at the start of a session with the mix at `rate` */
static void fresh(int rate)
{
    int i;
    g_rate = rate;
    for (i = 0; i < Q_N; ++i) {
        free(g_q[i].buf);
        memset(&g_q[i], 0, sizeof(g_q[i]));
        q_init(&g_q[i], i == Q_MEDIA ? "media" : "prompts", (unsigned)RATE * 4, 0);
    }
    memset(&g_rs, 0, sizeof(g_rs));
    memset(&g_prompt_rs, 0, sizeof(g_prompt_rs));
    lim_reset(&g_main_lim, 1.0);
    lim_reset(&g_prompt_lim, 1.0);
    g_m_fade = g_m_last_l = g_m_last_r = g_m_tail_l = g_m_tail_r = 0.0;
    g_media_cut = 0;
    g_duck = 1.0;
    g_elsewhere = g_ready = 0;
    g_gain_q12 = 4096;
}

static unsigned g_seed = 12345;
static int noise(void)
{
    g_seed = g_seed * 1103515245u + 12345u;
    return (int)((g_seed >> 8) & 0xffff) - 32768;
}

/* the tone of `hz` in x (n frames at `rate`, one channel of stride `stride`): its level against `amp` in dB, and
 * everything that is not that tone against it in dB (least-squares fit of a sine and a cosine) */
static void tone(const short* x, unsigned n, unsigned stride, int rate, double hz, double amp, double* level, double* rest)
{
    const double w = 2.0 * M_PI * hz / rate;
    double ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, a, b, det, e = 0;
    unsigned i;
    for (i = 0; i < n; ++i) {
        const double s = sin(w * i), c = cos(w * i), v = x[i * stride];
        ss += s * s; cc += c * c; sc += s * c; xs += v * s; xc += v * c;
    }
    det = ss * cc - sc * sc;
    a = (xs * cc - xc * sc) / det;
    b = (xc * ss - xs * sc) / det;
    for (i = 0; i < n; ++i) {
        const double d = x[i * stride] - a * sin(w * i) - b * cos(w * i);
        e += d * d;
    }
    *level = 20.0 * log10(sqrt(a * a + b * b) / amp);
    *rest = 10.0 * log10((e / n) / ((a * a + b * b) / 2.0) + 1e-30);
}

#define N 44100u   /* one second of a 44.1 kHz stream */
static short g_out[MULTI_CHANNELS * N];

/* a 44.1 kHz stereo tone through the media stream, the queue, the mix and the main output's step, as f3 gets it */
static void whole_way(int mix_rate, double hz, double* level, double* rest)
{
    struct stream s;
    unsigned i;
    fresh(mix_rate);
    memset(&s, 0, sizeof(s));
    s.rate = 44100;
    s.channels = 2;
    for (i = 0; i < N; ++i) {
        const int v = (int)lrint(10000.0 * sin(2.0 * M_PI * hz * i / 44100.0));
        resample(&s, &g_q[Q_MEDIA], v, v);
    }
    fill_multi(g_out, N - 256);   /* less than was queued: the queue never runs dry */
    tone(g_out + MULTI_CHANNELS * 8192, N - 256 - 8192, MULTI_CHANNELS, 44100, hz, 10000.0, level, rest);
}

static short g_fake[2 * 4096];
static unsigned g_fake_at;
static void fake_mix(short* o, unsigned frames)
{
    unsigned i;
    for (i = 0; i < 2 * frames; ++i)
        o[i] = g_fake[(g_fake_at++) % (2 * 4096)];
}

int main(void)
{
    static const double tones[] = {1000, 5000, 10000, 15000, 18000};
    static short in[2 * N];
    struct stream s;
    unsigned i, same;
    int l, r;

    /* 1. a 44.1 kHz stream into a 44.1 kHz mix: every frame as it came, one frame later */
    fresh(MULTI_RATE);
    memset(&s, 0, sizeof(s));
    s.rate = 44100;
    s.channels = 2;
    for (i = 0; i < 2 * N; ++i)
        in[i] = (short)noise();
    for (i = 0; i < N; ++i)
        resample(&s, &g_q[Q_MEDIA], in[2 * i], in[2 * i + 1]);
    check(g_q[Q_MEDIA].count == N, "44.1 kHz stream, 44.1 kHz mix: one frame queued for each frame");
    same = q_take(&g_q[Q_MEDIA], &l, &r) && l == 0 && r == 0;
    for (i = 0; i + 1 < N && same; ++i)
        same = q_take(&g_q[Q_MEDIA], &l, &r) && l == in[2 * i] && r == in[2 * i + 1];
    check(same, "44.1 kHz stream, 44.1 kHz mix: every frame unchanged (noise, both channels)");

    /* 2. the output's step at the mix's own rate: the mix as it is, on channels 0 and 1 of 8 */
    fresh(MULTI_RATE);
    for (i = 0; i < 2 * 4096; ++i)
        g_fake[i] = (short)noise();
    g_fake_at = 0;
    rs_fill(&g_rs, fake_mix, MULTI_RATE, MULTI_CHANNELS, g_out, 4000);
    same = 1;
    for (i = 0; i < 4000 && same; ++i) {
        unsigned ch;
        same = g_out[MULTI_CHANNELS * i] == g_fake[2 * i] && g_out[MULTI_CHANNELS * i + 1] == g_fake[2 * i + 1];
        for (ch = 2; ch < MULTI_CHANNELS; ++ch)
            same = same && g_out[MULTI_CHANNELS * i + ch] == 0;
    }
    check(same, "output step at the mix's rate: every frame unchanged, channels 2..7 silent");

    /* 3. a tone the whole way, at both mix rates */
    printf("      tone      mix 44.1 kHz: level, rest      mix 48 kHz (as it was): level, rest\n");
    for (i = 0; i < sizeof(tones) / sizeof(tones[0]); ++i) {
        double l441, r441, l48, r48;
        char what[96];
        whole_way(MULTI_RATE, tones[i], &l441, &r441);
        whole_way(STEREO_RATE, tones[i], &l48, &r48);
        printf("      %5.0f Hz   %+6.2f dB, %6.1f dB           %+6.2f dB, %6.1f dB\n", tones[i], l441, r441, l48, r48);
        snprintf(what, sizeof(what), "%.0f Hz, mix 44.1 kHz: level within 0.01 dB, the rest below -75 dB", tones[i]);
        check(fabs(l441) < 0.01 && r441 < -75.0, what);
        if (tones[i] >= 10000) {
            snprintf(what, sizeof(what), "%.0f Hz, mix 48 kHz: at least 20 dB more beside the tone", tones[i]);
            check(r48 > r441 + 20.0, what);
        }
    }

    /* 4. the call ring: the same samples whatever the mix rate (the shim reads it at CALLSHM_RATE) */
    {
        static struct callshm ring[2];
        int mode;
        for (mode = 0; mode < 2; ++mode) {
            fresh(mode ? MULTI_RATE : STEREO_RATE);
            memset(&s, 0, sizeof(s));
            s.rate = 16000;
            s.channels = 1;
            s.call = 1;
            g_cs = &ring[mode];
            g_seed = 777;
            for (i = 0; i < 4000; ++i) {
                const int v = noise();
                resample(&s, &g_q[Q_PROMPT], v, v);
            }
        }
        g_cs = 0;
        check(ring[0].wpos == 12000 && ring[1].wpos == 12000, "call ring: 3 frames for each 16 kHz frame at both mix rates");
        check(!memcmp(ring[0].ring, ring[1].ring, sizeof(ring[0].ring)), "call ring: the same samples at both mix rates");
    }

    /* 5. the prompt output with the mix at 44.1 kHz: 48 kHz frames, the tone at its level */
    {
        static short out[2 * 47000];
        double level, rest;
        fresh(MULTI_RATE);
        memset(&s, 0, sizeof(s));
        s.rate = 44100;
        s.channels = 2;
        g_elsewhere = g_ready = 1;
        for (i = 0; i < N; ++i) {
            const int v = (int)lrint(10000.0 * sin(2.0 * M_PI * 1000.0 * i / 44100.0));
            resample(&s, &g_q[Q_PROMPT], v, v);
        }
        fill_prompt(out, 47000);
        check(g_q[Q_PROMPT].dry == 0 && g_q[Q_PROMPT].out > 43000 && g_q[Q_PROMPT].out < 43400,
              "prompt output: 47000 frames at 48 kHz take 43181 +- 64 of the mix's 44.1 kHz frames");
        tone(out + 2 * 8192, 47000 - 8192, 2, 48000, 1000.0, 10000.0, &level, &rest);
        printf("      prompt output, 1000 Hz: %+.2f dB, rest %.1f dB\n", level, rest);
        check(fabs(level) < 0.05, "prompt output: a 1 kHz tone at its level at 48 kHz");
    }

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

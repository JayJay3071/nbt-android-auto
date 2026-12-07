// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
//
// Host tests for the opt-in passive diagnostics of most::Client (setDiag). This file is not built into the package.
// It includes the most::Client source of src/android_auto/knob/ref/, which is NBT-AAD-based and licensed under
// PolyForm-Noncommercial-1.0.0 (see NOTICE.md); this test file does not change that code.
//
// Build and run from the repository root (WSL or any Linux host with g++; no vendor headers, no DSI library):
//   mkdir -p build
//   g++ -std=gnu++11 -Wall -Wextra -I src/android_auto/knob/ref src/android_auto/knob/tests/test_most_diag.cpp -o build/test_most_diag -lpthread
//   ./build/test_most_diag
// The same command with -m32 (32-bit time_t) is checked too; the fake clock keeps tv_sec within 32 bits.
// Prints PASS or FAIL per test with the failed checks. Exit status 0 when all tests pass, 1 otherwise.
//
// How it works:
//   - client.cpp is included directly (the library is one translation unit with its headers). The real dsi_client.cpp is
//     not linked: the DsiClient members that client.cpp uses are defined here. sendRequest() and setNotification() record
//     every call (request or notification, id, payload); open() returns true. The DSI callbacks are driven by calling the
//     public static trampolines DsiClient::onAttachedTramp / onDetachedTramp / onDataTramp, which invoke the callbacks the
//     client registered in start().
//   - CLOCK_MONOTONIC is served by fake_clock_gettime(), so the diagnostic timestamps are exact (g_nowMs, 64-bit ms).
//   - stdout is redirected to a temporary file around each scenario and read back.
//
// Tests (names as printed):
//   diag_off_default_output_identical  diag off: output is exactly the stock output, no "diag" text, stock MOST commands
//   diag_on_same_commands              diag on: the same MOST commands and the other lines identical to diag off, for the
//                                      standard run and for a run with floods on both budgets
//   timestamp_64bit                    diag timestamps are 64-bit: 4320000.123 s (above 2^32 ms) is printed, no 32-bit wrap
//   cleanup_event_id_and_timestamp     cleanup event lines: id, t, decimal u16 a/b; len < 4 gives a=- b=-; infoTap once each
//   comm_transitions                   comm ?->1, 1->0; a repeated value gives no new diag line
//   link_transitions                   diag link lines mirror the "[MOST] link X" lines, in order
//   bounded_cap                        comm/link budget: 64 diag lines, one cap line, nothing diag after it; per-Client budget
//   cleanup_reserved_after_flood       CleanUp lines still printed after the comm/link cap (separate budget)
//   cleanup_cap                        CleanUp budget: 16 diag lines, one cleanup cap line, nothing after it; infoTap per event
//   setDiag_after_start_ignored        setDiag(true) after start() prints nothing

#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <string>
#include <vector>

// Fake CLOCK_MONOTONIC for the client. Defined after the system headers above, so their declarations are not rewritten.
static unsigned long long g_nowMs = 0;

static int fake_clock_gettime(clockid_t clk, struct timespec* ts) {
    if (clk != CLOCK_MONOTONIC) return -1;
    // Up to 4,320,000,123 ms in the tests: tv_sec is 4,320,000 s, which fits a 32-bit time_t (the -m32 build).
    ts->tv_sec = (time_t)(g_nowMs / 1000ULL);
    ts->tv_nsec = (long)((g_nowMs % 1000ULL) * 1000000ULL);
    return 0;
}
#define clock_gettime(clk, ts) fake_clock_gettime(clk, ts)

// The library under test. Its quoted includes ("most/client.hpp", "dsi_client.hpp") resolve through -I ref.
#include "../ref/most/client.cpp"

// ---------------------------------------------------------------------------------------------------------------------
// Recording and failure state
// ---------------------------------------------------------------------------------------------------------------------
struct Sent {
    bool request;                 // true: sendRequest, false: setNotification
    uint32_t id;
    std::vector<uint8_t> payload; // empty for setNotification
};

static std::vector<Sent> g_sent;
static std::vector<uint32_t> g_infoIds;   // ids seen by the info tap, in order
static nbt::DsiClient* g_dsi = NULL;      // the client's DSI object, set by open()
static std::vector<std::string> g_failures;

#define CHECK(cond) \
    do { if (!(cond)) g_failures.push_back(std::string("line ") + std::to_string(__LINE__) + ": " #cond); } while (0)

struct Frame { uint32_t type, id, seq; const uint8_t* p; uint32_t len; };

// The two diagnostic budgets, as printed. Cap lines start with "[MOST] diag cap" or "[MOST] diag cleanup cap".
static const char* const kDiagPrefix = "[MOST] diag t=";
static const char* const kCommCap =
    "[MOST] diag cap reached (64 lines): further comm/link diag lines dropped";
static const char* const kCleanupCap =
    "[MOST] diag cleanup cap reached (16 lines): further cleanup diag lines dropped";

// ---------------------------------------------------------------------------------------------------------------------
// Fake DsiClient members used by client.cpp (the real dsi_client.cpp is not linked)
// ---------------------------------------------------------------------------------------------------------------------
namespace nbt {
DsiClient::DsiClient()
    : lib_(NULL), conn_(NULL), cli_(NULL), attached_(false), quiet_(false),
      attachedCb_(NULL), dataCb_(NULL), detachedCb_(NULL), user_(NULL) {}

void DsiClient::setCallbacks(AttachedCb a, DataCb d, void* user) {
    attachedCb_ = a;
    dataCb_ = d;
    user_ = user;
}

bool DsiClient::open(const char*, const char*, int, int) {
    g_dsi = this;
    return true;
}

void DsiClient::putU32(std::vector<uint8_t>& v, uint32_t x) {
    while (v.size() % 4) v.push_back(0);
    most::putLe32(v, x);
}

void DsiClient::putString(std::vector<uint8_t>& v, const char* s) {
    size_t n = strlen(s) + 1;
    putU32(v, static_cast<uint32_t>(n));
    v.insert(v.end(), s, s + n);
    while (v.size() % 4) v.push_back(0);
}

bool DsiClient::setNotification(uint32_t attr) {
    Sent s;
    s.request = false;
    s.id = attr;
    g_sent.push_back(s);
    return true;
}

bool DsiClient::sendRequest(uint32_t requestId, const std::vector<uint8_t>& payload) {
    Sent s;
    s.request = true;
    s.id = requestId;
    s.payload = payload;
    g_sent.push_back(s);
    return true;
}

void DsiClient::onAttachedTramp(void* self) {
    DsiClient* c = static_cast<DsiClient*>(self);
    c->attached_ = true;
    if (c->attachedCb_) c->attachedCb_(c, c->user_);
}

void DsiClient::onDetachedTramp(void* self) {
    DsiClient* c = static_cast<DsiClient*>(self);
    c->attached_ = false;
    if (c->detachedCb_) c->detachedCb_(c, c->user_);
}

void DsiClient::onDataTramp(void* self, void* input) {
    DsiClient* c = static_cast<DsiClient*>(self);
    Frame* f = static_cast<Frame*>(input);
    if (c->dataCb_) c->dataCb_(c, f->type, f->id, f->seq, f->p, f->len, c->user_);
}
} // namespace nbt

// ---------------------------------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------------------------------

// Runs body() with stdout redirected to a temporary file; returns what it printed.
template <class F>
static std::string captureStdout(F body) {
    fflush(stdout);
    char path[] = "/tmp/nbt-most-diag-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        perror("mkstemp");
        exit(2);
    }
    int saved = dup(1);
    dup2(fd, 1);
    body();
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    close(fd);
    std::string out;
    FILE* f = fopen(path, "rb");
    if (f) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
        fclose(f);
    }
    unlink(path);
    return out;
}

static void resetFakes() {
    g_sent.clear();
    g_infoIds.clear();
    g_nowMs = 0;
    g_dsi = NULL;
}

static std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) nl = text.size();
        out.push_back(text.substr(start, nl - start));
        start = nl + 1;
    }
    return out;
}

static bool startsWith(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }
static bool contains(const std::string& s, const std::string& p) { return s.find(p) != std::string::npos; }

static size_t countStartingWith(const std::vector<std::string>& ls, const std::string& p) {
    size_t n = 0;
    for (size_t i = 0; i < ls.size(); ++i)
        if (startsWith(ls[i], p)) ++n;
    return n;
}

static size_t countEqual(const std::vector<std::string>& ls, const std::string& s) {
    size_t n = 0;
    for (size_t i = 0; i < ls.size(); ++i)
        if (ls[i] == s) ++n;
    return n;
}

// Index of the first line equal to s, or -1.
static long indexOf(const std::vector<std::string>& ls, const std::string& s) {
    for (size_t i = 0; i < ls.size(); ++i)
        if (ls[i] == s) return (long)i;
    return -1;
}

// Diagnostic line classes. A comm/link line is a diag line with " comm " or " link "; a cleanup line has " cleanup id=".
static bool isCommLinkDiag(const std::string& l) {
    return startsWith(l, kDiagPrefix) && (contains(l, " comm ") || contains(l, " link "));
}
static bool isCleanupDiag(const std::string& l) {
    return startsWith(l, kDiagPrefix) && contains(l, " cleanup id=");
}

static std::vector<std::string> commLinkLines(const std::vector<std::string>& ls) {
    std::vector<std::string> out;
    for (size_t i = 0; i < ls.size(); ++i)
        if (isCommLinkDiag(ls[i])) out.push_back(ls[i]);
    return out;
}

static std::vector<std::string> cleanupLines(const std::vector<std::string>& ls) {
    std::vector<std::string> out;
    for (size_t i = 0; i < ls.size(); ++i)
        if (isCleanupDiag(ls[i])) out.push_back(ls[i]);
    return out;
}

// The output without the diagnostic lines (every line that contains "[MOST] diag "), each line kept with its newline.
static std::string withoutDiag(const std::string& text) {
    std::string out;
    std::vector<std::string> ls = lines(text);
    for (size_t i = 0; i < ls.size(); ++i)
        if (!contains(ls[i], "[MOST] diag ")) out += ls[i] + "\n";
    return out;
}

static bool sameSent(const std::vector<Sent>& a, const std::vector<Sent>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].request != b[i].request || a[i].id != b[i].id || a[i].payload != b[i].payload) return false;
    }
    return true;
}

// Driving the DSI side.
static void deliver(uint32_t id, const std::vector<uint8_t>& payload) {
    Frame f;
    f.type = 0;
    f.id = id;
    f.seq = 0;
    f.p = payload.empty() ? NULL : &payload[0];
    f.len = (uint32_t)payload.size();
    nbt::DsiClient::onDataTramp(g_dsi, &f);
}

static void attach() { nbt::DsiClient::onAttachedTramp(g_dsi); }
static void detach() { nbt::DsiClient::onDetachedTramp(g_dsi); }

static void registration(uint32_t clientId) {
    std::vector<uint8_t> p;
    nbt::most::putLe32(p, clientId);
    nbt::most::putLe16(p, 0x1234);
    deliver(nbt::most::kInfoClientResponse, p);
}

static void comm(uint32_t value) {
    std::vector<uint8_t> p;
    nbt::most::putLe32(p, value);
    deliver(nbt::most::kAttrCommState, p);
}

// CleanUpRequest payload: two u16 values, cut to len bytes (len may be 0..4).
static std::vector<uint8_t> cleanupPayload(uint16_t a, uint16_t b, size_t len) {
    std::vector<uint8_t> p;
    nbt::most::putLe16(p, a);
    nbt::most::putLe16(p, b);
    p.resize(len);
    return p;
}

// n comm changes at 1 ms steps from startMs. The values alternate 0 and 1, so every one differs from the one before.
static void commFlood(int n, unsigned long long startMs) {
    for (int i = 0; i < n; ++i) {
        g_nowMs = startMs + (unsigned long long)i;
        comm((uint32_t)(i % 2));
    }
}

// n CleanUp events with a 4-byte payload (a=0x1234 b=0xBEEF) at 1 ms steps from startMs.
static void cleanupFlood(int n, unsigned long long startMs) {
    for (int i = 0; i < n; ++i) {
        g_nowMs = startMs + (unsigned long long)i;
        deliver(nbt::most::kInfoCleanUp, cleanupPayload(0x1234, 0xBEEF, 4));
    }
}

// The expected line for a 4-byte CleanUp event (a=4660, b=48879) at ms. Milliseconds are zero-padded to 3 digits.
static std::string cleanupLine(unsigned long long ms) {
    char buf[160];
    snprintf(buf, sizeof(buf), "[MOST] diag t=%llu.%03llu cleanup id=0x80000007 len=4 a=4660 b=48879",
             ms / 1000ULL, ms % 1000ULL);
    return std::string(buf);
}

static void tap(const nbt::most::View&, nbt::most::MsgClass, void*) {}
static void infoTap(uint32_t id, const uint8_t*, uint32_t, void*) { g_infoIds.push_back(id); }

// Client set-up: tap (a consumer, so start() opens), optional info tap, optional diagnostics. Must run before start().
static void startClient(nbt::most::Client& c, bool diag, bool withInfoTap) {
    c.setTap(&tap, NULL);
    if (withInfoTap) c.setInfoTap(&infoTap, NULL);
    if (diag) c.setDiag(true);
    CHECK(c.start("test"));
}

// Scripted run: attach, registration (client 42), comm 1, comm 0, a 4-byte cleanup event, detach.
static void standardBody(bool diag) {
    nbt::most::Client c;
    startClient(c, diag, true);
    attach();
    registration(42);
    comm(1);
    comm(0);
    g_nowMs = 12345;
    deliver(nbt::most::kInfoCleanUp, cleanupPayload(0x0102, 0x0304, 4));
    detach();
}

// Flood on both budgets: 80 comm changes (the comm/link budget is exhausted) and 25 CleanUp events (its budget too).
static void floodBody(bool diag) {
    nbt::most::Client c;
    startClient(c, diag, true);
    attach();
    registration(42);
    commFlood(80, 1000);
    cleanupFlood(25, 5000);
    detach();
}

// Stock output of standardBody with diagnostics off. Derived from client.cpp as it is without the diagnostics.
static const char* const kStandardOff =
    "[MOST] opening MOSTSubSystemIntel.DSYSMOSTServer 4.4\n"
    "[MOST] attached to MOSTSubSystem.DSYSMOSTServer: registering client test\n"
    "[MOST] link registering\n"
    "[MOST] registered: clientId=42 deviceId=0x1234\n"
    "[MOST] link up\n"
    "[MOST] comm state 1\n"
    "[MOST] comm state 0\n"
    "[MOST] detached from the server\n"
    "[MOST] link detached\n";

// ---------------------------------------------------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------------------------------------------------

// 1. Diag off (the default): the output is the stock output and the MOST commands are the stock ones.
static void test_diag_off_default_output_identical() {
    resetFakes();
    std::string out = captureStdout([] { standardBody(false); });
    CHECK(out.find("diag") == std::string::npos);
    CHECK(out == kStandardOff);

    // Stock commands: registerClient (0xF), the 10 subscriptions in order, then the comm state notification.
    const size_t subs = (size_t)nbt::most::kClientSubscriptionCount;
    CHECK(g_sent.size() == 1 + subs + 1);
    if (g_sent.size() == 1 + subs + 1) {
        CHECK(g_sent[0].request && g_sent[0].id == nbt::most::kReqRegisterClient);
        for (size_t i = 0; i < subs; ++i) {
            CHECK(!g_sent[1 + i].request && g_sent[1 + i].id == nbt::most::kClientSubscriptions[i]);
        }
        CHECK(!g_sent[1 + subs].request && g_sent[1 + subs].id == nbt::most::kAttrCommState);
    }
}

// 2. Diag on: the same MOST commands; apart from the "[MOST] diag " lines the output is identical to diag off. Run for
//    the standard script and for the flood script, so the caps are reached with diag on as well.
typedef void (*Body)(bool diag);

static void checkDiagTransparent(Body body) {
    resetFakes();
    std::string outOff = captureStdout([body] { body(false); });
    std::vector<Sent> sentOff = g_sent;

    resetFakes();
    std::string outOn = captureStdout([body] { body(true); });

    CHECK(sameSent(g_sent, sentOff));
    CHECK(withoutDiag(outOn) == outOff);
    CHECK(countStartingWith(lines(outOn), kDiagPrefix) >= 5);
}

static void test_diag_on_same_commands() {
    checkDiagTransparent(standardBody);
    checkDiagTransparent(floodBody);
}

// 3. 64-bit timestamps: 12,345 ms prints as 12.345; 4,320,000,123 ms (above 2^32 ms) prints as 4320000.123, not as the
//    32-bit wrapped value 25032.827.
static void test_timestamp_64bit() {
    resetFakes();
    std::string out = captureStdout([] {
        nbt::most::Client c;
        startClient(c, true, false);
        g_nowMs = 12345ULL;
        attach();                                  // diag: link registering at 12.345
        g_nowMs = 4320000123ULL;
        deliver(nbt::most::kInfoCleanUp, cleanupPayload(0x1234, 0xBEEF, 4));   // diag: cleanup at 4320000.123
        detach();                                  // diag: link detached at 4320000.123
    });

    std::vector<std::string> ls = lines(out);
    CHECK(indexOf(ls, "[MOST] diag t=12.345 link registering") >= 0);
    CHECK(indexOf(ls, cleanupLine(4320000123ULL)) >= 0);
    CHECK(indexOf(ls, "[MOST] diag t=4320000.123 link detached") >= 0);
    CHECK(!contains(out, "t=25032.827"));          // 4,320,000,123 - 2^32 ms: what a 32-bit timestamp would print
    CHECK(countStartingWith(ls, kDiagPrefix) == 3);
}

// 4. Cleanup event: id, timestamp, a and b as u16 from bytes 0 and 2 (decimal); len < 4 gives "a=- b=-"; infoTap once each.
static void test_cleanup_event_id_and_timestamp() {
    resetFakes();
    std::string out = captureStdout([] {
        nbt::most::Client c;
        startClient(c, true, true);
        g_nowMs = 12345;
        deliver(nbt::most::kInfoCleanUp, cleanupPayload(0x1234, 0xBEEF, 4));
        deliver(nbt::most::kInfoCleanUp, cleanupPayload(0x1234, 0xBEEF, 2));
        deliver(nbt::most::kInfoCleanUp, cleanupPayload(0x1234, 0xBEEF, 3));
        deliver(nbt::most::kInfoCleanUp, cleanupPayload(0x1234, 0xBEEF, 0));
    });

    std::vector<std::string> diag = cleanupLines(lines(out));
    CHECK(diag.size() == 4);
    if (diag.size() == 4) {
        CHECK(diag[0] == "[MOST] diag t=12.345 cleanup id=0x80000007 len=4 a=4660 b=48879");
        CHECK(diag[1] == "[MOST] diag t=12.345 cleanup id=0x80000007 len=2 a=- b=-");
        CHECK(diag[2] == "[MOST] diag t=12.345 cleanup id=0x80000007 len=3 a=- b=-");
        CHECK(diag[3] == "[MOST] diag t=12.345 cleanup id=0x80000007 len=0 a=- b=-");
    }
    // Every event still reaches the info tap, once each, with its id.
    CHECK(g_infoIds.size() == 4);
    for (size_t i = 0; i < g_infoIds.size(); ++i) CHECK(g_infoIds[i] == nbt::most::kInfoCleanUp);
}

// 5. Comm state: the first value is "?->1", a change is "1->0", a repeated value gives no diag line. The stock
//    "[MOST] comm state" line is printed on change only, as before.
static void test_comm_transitions() {
    resetFakes();
    std::string out = captureStdout([] {
        nbt::most::Client c;
        startClient(c, true, false);
        attach();
        registration(42);
        g_nowMs = 1000;
        comm(1);
        g_nowMs = 2500;
        comm(0);
        g_nowMs = 3000;
        comm(0);
    });

    std::vector<std::string> ls = lines(out);
    std::vector<std::string> comms;
    for (size_t i = 0; i < ls.size(); ++i)
        if (startsWith(ls[i], kDiagPrefix) && contains(ls[i], " comm ")) comms.push_back(ls[i]);
    CHECK(comms.size() == 2);
    if (comms.size() == 2) {
        CHECK(comms[0] == "[MOST] diag t=1.000 comm ?->1");
        CHECK(comms[1] == "[MOST] diag t=2.500 comm 1->0");
    }
    CHECK(countStartingWith(ls, "[MOST] comm state ") == 2);
    CHECK(contains(out, "[MOST] comm state 1\n"));
    CHECK(contains(out, "[MOST] comm state 0\n"));
}

// 6. Link state: the diag link lines name the same states, in the same order, as the "[MOST] link X" lines.
static void test_link_transitions() {
    resetFakes();
    std::string out = captureStdout([] {
        nbt::most::Client c;
        startClient(c, true, false);
        attach();                 // registering
        registration(42);         // up
        comm(nbt::most::kCommStateOk);
        comm(0);                  // comm-not-ok (OK was seen)
        comm(nbt::most::kCommStateOk);   // up again
        detach();                 // detached
        attach();                 // registering
        registration(nbt::most::kClientRefused);   // refused
    });

    const char* const expectArr[] = {"registering", "up", "comm-not-ok", "up", "detached", "registering", "refused"};
    std::vector<std::string> expect(expectArr, expectArr + sizeof(expectArr) / sizeof(expectArr[0]));

    std::vector<std::string> ls = lines(out);
    std::vector<std::string> stock, diag;
    const std::string stockPrefix = "[MOST] link ";
    for (size_t i = 0; i < ls.size(); ++i) {
        if (startsWith(ls[i], stockPrefix)) stock.push_back(ls[i].substr(stockPrefix.size()));
        if (startsWith(ls[i], kDiagPrefix) && contains(ls[i], " link ")) {
            size_t pos = ls[i].find(" link ");
            diag.push_back(ls[i].substr(pos + 6));
        }
    }
    CHECK(stock == expect);
    CHECK(diag == expect);
}

// 7. Comm/link budget: 80 comm changes plus the two registration lines give 82 comm/link events. Exactly 64 comm/link diag
//    lines are printed, then exactly one cap line, then no diag line at all. The stock comm lines continue. A second
//    Client has its own budget.
static void test_bounded_cap() {
    resetFakes();
    std::string out = captureStdout([] {
        nbt::most::Client c;
        startClient(c, true, false);
        attach();                 // diag: link registering
        registration(42);         // diag: link up
        commFlood(80, 1000);      // diag: 62 of these fit, the rest is dropped
        detach();                 // diag: dropped
    });

    std::vector<std::string> ls = lines(out);
    CHECK(commLinkLines(ls).size() == 64);
    CHECK(countEqual(ls, kCommCap) == 1);
    CHECK(countStartingWith(ls, "[MOST] diag cap reached") == 1);
    CHECK(countStartingWith(ls, "[MOST] diag cleanup") == 0);
    CHECK(countStartingWith(ls, "[MOST] comm state ") == 80);
    CHECK(contains(out, "[MOST] link detached\n"));     // the stock line is not affected

    long capIndex = indexOf(ls, kCommCap);
    CHECK(capIndex >= 0);
    if (capIndex >= 0) {
        size_t before = 0;
        for (long i = 0; i < capIndex; ++i)
            if (isCommLinkDiag(ls[(size_t)i])) ++before;
        CHECK(before == 64);
        for (size_t i = (size_t)capIndex + 1; i < ls.size(); ++i) CHECK(!contains(ls[i], "diag"));
    }

    // A second Client in the same process gets its own budget: three diag events, no cap line.
    resetFakes();
    std::string second = captureStdout([] {
        nbt::most::Client c;
        startClient(c, true, false);
        attach();
        registration(7);
        comm(1);
    });
    CHECK(countStartingWith(lines(second), kDiagPrefix) == 3);
    CHECK(second.find("cap reached") == std::string::npos);
}

// 8. Key regression: once the comm/link budget is exhausted (its cap line printed), CleanUp events still produce cleanup
//    diag lines, because the cleanup budget is separate. The comm/link budget stays closed.
static void test_cleanup_reserved_after_flood() {
    resetFakes();
    std::string out = captureStdout([] {
        nbt::most::Client c;
        startClient(c, true, true);
        attach();
        registration(42);
        commFlood(80, 1000);               // exhausts the comm/link budget
        cleanupFlood(3, 50000);            // reserved budget: 50.000, 50.001, 50.002
    });

    std::vector<std::string> ls = lines(out);
    CHECK(commLinkLines(ls).size() == 64);
    CHECK(countEqual(ls, kCommCap) == 1);

    long capIndex = indexOf(ls, kCommCap);
    CHECK(capIndex >= 0);
    if (capIndex >= 0) {
        size_t cleanupAfterCap = 0;
        for (size_t i = (size_t)capIndex + 1; i < ls.size(); ++i) {
            if (isCommLinkDiag(ls[i])) CHECK(false);     // no comm/link diag after the cap
            if (isCleanupDiag(ls[i])) ++cleanupAfterCap;
        }
        CHECK(cleanupAfterCap == 3);
    }

    std::vector<std::string> cl = cleanupLines(ls);
    CHECK(cl.size() == 3);
    if (cl.size() == 3) {
        CHECK(cl[0] == cleanupLine(50000));
        CHECK(cl[1] == cleanupLine(50001));
        CHECK(cl[2] == cleanupLine(50002));
    }
    // infoTap sees every non-message DSI event: the registration response (1), the comm state events (80) and the
    // CleanUp events (3). Count only the CleanUp ones here, and check the total as well.
    size_t cleanupInfo = 0;
    for (size_t i = 0; i < g_infoIds.size(); ++i)
        if (g_infoIds[i] == nbt::most::kInfoCleanUp) ++cleanupInfo;
    CHECK(cleanupInfo == 3);
    CHECK(g_infoIds.size() == 1 + 80 + 3);
}

// 9. Cleanup budget: 25 CleanUp events give exactly 16 cleanup diag lines, one cleanup cap line, then nothing diag.
//    infoTap is still called for every event.
static void test_cleanup_cap() {
    resetFakes();
    std::string out = captureStdout([] {
        nbt::most::Client c;
        startClient(c, true, true);
        cleanupFlood(25, 20000);
    });

    std::vector<std::string> ls = lines(out);
    std::vector<std::string> cl = cleanupLines(ls);
    CHECK(cl.size() == 16);
    if (cl.size() == 16) {
        for (size_t i = 0; i < 16; ++i) CHECK(cl[i] == cleanupLine(20000 + i));
    }
    CHECK(countEqual(ls, kCleanupCap) == 1);
    CHECK(countStartingWith(ls, "[MOST] diag cleanup cap") == 1);

    long capIndex = indexOf(ls, kCleanupCap);
    CHECK(capIndex >= 0);
    if (capIndex >= 0) {
        for (size_t i = (size_t)capIndex + 1; i < ls.size(); ++i) CHECK(!contains(ls[i], "diag"));
    }

    CHECK(g_infoIds.size() == 25);
    for (size_t i = 0; i < g_infoIds.size(); ++i) CHECK(g_infoIds[i] == nbt::most::kInfoCleanUp);
}

// 10. setDiag() after start() is ignored: no diagnostic line at all.
static void test_setDiag_after_start_ignored() {
    resetFakes();
    std::string out = captureStdout([] {
        nbt::most::Client c;
        startClient(c, false, false);
        c.setDiag(true);
        attach();
        registration(42);
        comm(1);
        comm(0);
        detach();
    });
    CHECK(out.find("[MOST] diag ") == std::string::npos);
    CHECK(withoutDiag(out) == out);
}

// ---------------------------------------------------------------------------------------------------------------------
// Runner
// ---------------------------------------------------------------------------------------------------------------------
struct TestCase {
    const char* name;
    void (*run)();
};

int main() {
    // The client reads these at start(); the expected output assumes the defaults.
    unsetenv("NBT_MOST_ROLE");
    unsetenv("NBT_MOST_MAJOR");
    unsetenv("NBT_MOST_MINOR");

    const TestCase tests[] = {
        {"diag_off_default_output_identical", test_diag_off_default_output_identical},
        {"diag_on_same_commands", test_diag_on_same_commands},
        {"timestamp_64bit", test_timestamp_64bit},
        {"cleanup_event_id_and_timestamp", test_cleanup_event_id_and_timestamp},
        {"comm_transitions", test_comm_transitions},
        {"link_transitions", test_link_transitions},
        {"bounded_cap", test_bounded_cap},
        {"cleanup_reserved_after_flood", test_cleanup_reserved_after_flood},
        {"cleanup_cap", test_cleanup_cap},
        {"setDiag_after_start_ignored", test_setDiag_after_start_ignored},
    };
    const size_t count = sizeof(tests) / sizeof(tests[0]);
    size_t failed = 0;
    for (size_t i = 0; i < count; ++i) {
        g_failures.clear();
        resetFakes();
        tests[i].run();
        if (g_failures.empty()) {
            printf("PASS %s\n", tests[i].name);
        } else {
            ++failed;
            printf("FAIL %s\n", tests[i].name);
            for (size_t j = 0; j < g_failures.size(); ++j) printf("    %s\n", g_failures[j].c_str());
        }
    }
    printf("%zu of %zu tests passed\n", count - failed, count);
    return failed ? 1 : 0;
}

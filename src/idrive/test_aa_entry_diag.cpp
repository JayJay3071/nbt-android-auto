// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
// Host regression harness for the passive lifecycle diagnostics in src/idrive/aa_entry_plugin.cpp (opt-in by the file
// diag.extra) and for the unchanged automatic start of the Android Auto service (boot.sh). Not built into the package;
// runs on a Linux/WSL host.
//
// The plugin targets QNX and the bmw HMI ABI, so it does not link on a host as is. This translation unit includes the
// plugin source itself (the plugin is not changed) and supplies what it needs:
//   - <spawn.h>: src/idrive/test_stubs/spawn.h (QNX spawn() declaration). The host glibc has its own <spawn.h>
//     (posix_spawn); -I src/idrive/test_stubs comes before the system directories, so the plugin's #include <spawn.h>
//     gets the stub. The stub has its own include guard (NBT_TEST_STUB_SPAWN_H).
//   - the bmw ABI members the plugin calls (PluginApp, BasicString<char>, TextID, Parcel::readBool). addHandler and
//     post record their arguments; nothing is run by the fake HMI.
//   - file, clock, time, sleep and pthread_create calls, redirected by function-like macros to fakes. The fakes map
//     "/fs/ram3" and "/var/opt/hmi/data/rw" onto a temporary directory; other paths (e.g. "/dev/null") pass through.
//   - spawn() records its calls and starts nothing; pthread_create() records the start routine and does not run it.
//     A test runs the recorded routine by hand (the autostart thread: sleep(15), then launchService()).
// The macros are defined after every system header and before the plugin include, so the plugin's own includes are
// no-ops. The plugin is included as "aa_entry_plugin.cpp" (same directory as this file).
//
// Build from the repository root. The plugin (PluginAppInfo size) and nbt_image_abi.hpp (NbtImageSize) assert 32-bit
// pointer sizes at compile time, so on a 64-bit host -m32 with the 32-bit runtime is required (g++-multilib on Linux):
//   g++ -m32 -std=gnu++11 -Wall -Wextra -I src/idrive/test_stubs -I src/idrive src/idrive/test_aa_entry_diag.cpp -o build/test_aa_entry_diag -lpthread
//   ./build/test_aa_entry_diag
// Prints PASS or FAIL per test. Exit status 0 when all tests pass, 1 otherwise. Command-line arguments are ignored.
//
// Tests (names as printed):
//   diag_absent_no_lines             no diag.extra: no "diag" line in the plugin log; one autostart thread, as before
//   diag_create_destroy_lines        diag.extra: one "diag create" and one "diag destroy" line with the uptime; the
//                                    autostart thread is unchanged and destroy() starts nothing
//   diag_autostart_unchanged         diag.extra: the autostart routine still starts boot.sh once after 15 s, and a focus
//                                    10 s later is still rate-limited
//   diag_flag_read_at_create_only    the flag is read in create(): removing the file before destroy() still logs the
//                                    destroy line; the next create() without the file logs nothing diag

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <ftw.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <new>
#include <string>
#include <vector>
#include <spawn.h>               // src/idrive/test_stubs/spawn.h (the -I order makes it win over glibc's)
#include "nbt_image_abi.hpp"     // bmw::BasicString, bmw::Runnable, size checks (32-bit)

// ---------------------------------------------------------------------------------------------------------------------
// Fake world: state used by the fakes and by the tests. Defined before the macros below.
// ---------------------------------------------------------------------------------------------------------------------
static std::string th_root;                // temporary directory that stands for "/"
static long th_mono = 100;                 // fake CLOCK_MONOTONIC, seconds
static time_t th_wall = 1700000000;        // fake time(), seconds since the epoch
static std::vector<unsigned> th_sleeps;    // arguments of sleep()
struct ThreadRec { void* (*fn)(void*); void* arg; };
static std::vector<ThreadRec> th_threads;  // pthread_create() calls; the routines are NOT run
struct SpawnRec { std::string path, argv0, argv1; bool requestExisted; };
static std::vector<SpawnRec> th_spawns;    // spawn() calls, with the state of the request file at that moment
static pid_t th_spawnResult = 4242;        // returned by spawn(); -1 simulates a failed spawn
static bool th_parcelBool = false;         // returned by Parcel::readBool()
static std::vector<std::string> th_failures;

// Logical plugin path -> path inside the temporary directory. Everything else is passed through unchanged.
static std::string th_translate(const char* path) {
    static const char* const prefixes[] = {"/fs/ram3", "/var/opt/hmi/data/rw"};
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) {
        const size_t n = strlen(prefixes[i]);
        if (strncmp(path, prefixes[i], n) == 0 && (path[n] == '/' || path[n] == 0))
            return th_root + path;
    }
    return std::string(path);
}

static bool th_real_exists(const char* logical) {
    return ::access(th_translate(logical).c_str(), F_OK) == 0;
}

static void th_write_file(const char* logical, const std::string& data) {
    const std::string real = th_translate(logical);
    int fd = ::open(real.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    if (!data.empty()) {
        ssize_t written = write(fd, data.data(), data.size());
        (void)written;
    }
    close(fd);
}

static void th_remove_file(const char* logical) {
    ::unlink(th_translate(logical).c_str());
}

static std::string th_read_file(const char* logical) {
    std::string out;
    FILE* f = fopen(th_translate(logical).c_str(), "rb");
    if (!f) return out;
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

static void th_new_root() {
    const char* base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    std::string tmpl = std::string(base) + "/nbt-diag-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back(0);
    char* made = mkdtemp(&buf[0]);
    if (!made) {
        fprintf(stderr, "mkdtemp failed\n");
        exit(1);
    }
    th_root = made;
    static const char* const dirs[] = {
        "/fs", "/fs/ram3", "/var", "/var/opt", "/var/opt/hmi", "/var/opt/hmi/data", "/var/opt/hmi/data/rw",
        "/var/opt/hmi/data/rw/NbtAndroidAutoRT"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i)
        ::mkdir((th_root + dirs[i]).c_str(), 0755);
}

// nftw() callback: removes one entry; FTW_DEPTH visits a directory's contents before the directory itself.
extern "C" {
static int th_remove_entry(const char* path, const struct stat* sb, int flag, struct FTW* ftw) {
    (void)sb; (void)flag; (void)ftw;
    return ::remove(path);
}
}

static void th_remove_root() {
    if (th_root.empty()) return;
    (void)nftw(th_root.c_str(), th_remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    th_root.clear();
}

// ---------------------------------------------------------------------------------------------------------------------
// Fakes. Defined before the macros, so their bodies call the real functions.
// ---------------------------------------------------------------------------------------------------------------------
static int fake_access(const char* path, int mode) {
    return ::access(th_translate(path).c_str(), mode);
}

static int fake_open(const char* path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    return ::open(th_translate(path).c_str(), flags, mode);
}

static int fake_stat(const char* path, struct stat* buf) {
    return ::stat(th_translate(path).c_str(), buf);
}

static int fake_unlink(const char* path) {
    return ::unlink(th_translate(path).c_str());
}

static int fake_clock_gettime(clockid_t clk, struct timespec* ts) {
    if (clk == CLOCK_MONOTONIC) {
        ts->tv_sec = th_mono;
        ts->tv_nsec = 0;
        return 0;
    }
    return ::clock_gettime(clk, ts);
}

static time_t fake_time(time_t* out) {
    if (out) *out = th_wall;
    return th_wall;
}

static unsigned fake_sleep(unsigned seconds) {
    th_sleeps.push_back(seconds);
    return 0;
}

static int fake_pthread_create(pthread_t* th, const pthread_attr_t* attr, void* (*fn)(void*), void* arg) {
    (void)attr;
    ThreadRec r;
    r.fn = fn;
    r.arg = arg;
    th_threads.push_back(r);
    if (th) *th = 0;
    return 0;
}

// The plugin's spawn() (declared in test_stubs/spawn.h). Records the call; starts nothing.
pid_t spawn(const char* path, int, const int[], const struct inheritance*, char* const argv[], char* const[]) {
    SpawnRec r;
    r.path = path ? path : "";
    r.argv0 = (argv && argv[0]) ? argv[0] : "";
    r.argv1 = (argv && argv[0] && argv[1]) ? argv[1] : "";
    r.requestExisted = th_real_exists("/fs/ram3/nbt-aa-request");
    th_spawns.push_back(r);
    return th_spawnResult;
}

// ---------------------------------------------------------------------------------------------------------------------
// Redirection. Function-like macros, so "struct stat" and the like are not touched. Defined after all system headers
// and before the plugin include.
// ---------------------------------------------------------------------------------------------------------------------
#define access(path, mode) fake_access(path, mode)
#define open(...) fake_open(__VA_ARGS__)
#define stat(path, buf) fake_stat(path, buf)
#define unlink(path) fake_unlink(path)
#define clock_gettime(clk, ts) fake_clock_gettime(clk, ts)
#define time(out) fake_time(out)
#define sleep(seconds) fake_sleep(seconds)
#define pthread_create(th, attr, fn, arg) fake_pthread_create(th, attr, fn, arg)

// The plugin under test. Its own #includes are already satisfied above.
#include "aa_entry_plugin.cpp"

// ---------------------------------------------------------------------------------------------------------------------
// bmw ABI members used by the plugin (declared in aa_entry_plugin.cpp and nbt_image_abi.hpp).
// ---------------------------------------------------------------------------------------------------------------------
struct HandlerRec { unsigned state, type; bmw::ActionDelegate d; };
struct PostRec { bmw::Runnable* r; unsigned delay; };
static std::vector<HandlerRec> th_handlers;   // addHandler() calls of the current plugin instance
static std::vector<PostRec> th_posts;         // post() calls; the runnables are NOT run
static std::vector<unsigned> th_events;       // triggerEvent() calls
static bmw::IPluginApp* th_app = 0;           // the instance returned by create()

namespace bmw {
template<class T> BasicString<T>::BasicString(const T*) : data_(0) {}
template<class T> BasicString<T>::BasicString(const BasicString&) : data_(0) {}
template<class T> BasicString<T>::~BasicString() {}

PluginApp::PluginApp(IDispatcher&, BasicString<char>, const Bundle&, const Bundle&) {}
PluginApp::~PluginApp() {}
void PluginApp::post(Runnable* r, unsigned delay) {
    PostRec p;
    p.r = r;
    p.delay = delay;
    th_posts.push_back(p);
}
void PluginApp::triggerEvent(unsigned ev) { th_events.push_back(ev); }
void PluginApp::updateModel(unsigned, const TextID&) {}
void PluginApp::addHandler(unsigned state, unsigned type, const ActionDelegate& d) {
    HandlerRec h;
    h.state = state;
    h.type = type;
    h.d = d;
    th_handlers.push_back(h);
}

TextID::TextID(unsigned id) {
    storage_[0] = id;
    storage_[1] = 0x28;
}

bool Parcel::readBool(bool& v) const {
    v = th_parcelBool;
    return true;
}
}  // namespace bmw

// ---------------------------------------------------------------------------------------------------------------------
// Test helpers
// ---------------------------------------------------------------------------------------------------------------------
#define TH_CHECK(cond) \
    do { if (!(cond)) th_failures.push_back(std::string("line ") + std::to_string(__LINE__) + ": " #cond); } while (0)

static const char* const kStatePath = "/fs/ram3/nbt-aa-state";
static const char* const kDiagPath = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/diag.extra";
static const char* const kLogPath = "/fs/ram3/nbt-aa-plugin.log";

static void th_set_diag(bool present) {
    if (present) th_write_file(kDiagPath, "");
    else th_remove_file(kDiagPath);
}

static void th_install_boot() {
    th_write_file(kBoot, "#!/bin/sh\n");
}

static bmw::IPluginApp* th_create() {
    th_handlers.clear();
    static char dispatcherStorage[16];
    static char bundleStorage[16];   // the plugin only passes these references on; the ctor here ignores them
    bmw::IDispatcher& dispatcher = *reinterpret_cast<bmw::IDispatcher*>(dispatcherStorage);
    const bmw::Bundle& bundle = *reinterpret_cast<const bmw::Bundle*>(bundleStorage);
    th_app = create(dispatcher, "NbtAndroidAuto", bundle, bundle);
    return th_app;
}

static void th_destroy() {
    if (th_app) {
        destroy(th_app);
        th_app = 0;
    }
}

// Clean slate for the next test. Does not clear th_failures (the runner does, once per test).
static void th_reset() {
    th_destroy();
    g_lastLaunch = 0;
    g_lastMode = 0;
    th_remove_root();
    th_new_root();
    th_mono = 100;
    th_wall = 1700000000;
    th_sleeps.clear();
    th_threads.clear();
    th_spawns.clear();
    th_spawnResult = 4242;
    th_parcelBool = false;
    th_handlers.clear();
    th_posts.clear();
    th_events.clear();
}

static size_t th_count(const std::string& text, const char* needle) {
    size_t n = 0, pos = 0;
    const size_t len = strlen(needle);
    while ((pos = text.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += len;
    }
    return n;
}

static const HandlerRec* th_find(unsigned state, unsigned type) {
    for (size_t i = 0; i < th_handlers.size(); ++i)
        if (th_handlers[i].state == state && th_handlers[i].type == type) return &th_handlers[i];
    return 0;
}

// Fires a focus event at a registered page handler, as the HMI does (the Parcel carries the focus flag).
static void th_focus(unsigned state, bool focused) {
    const HandlerRec* h = th_find(state, kFocus);
    TH_CHECK(h != 0);
    if (!h) return;
    th_parcelBool = focused;
    bmw::Parcel p;
    h->d.stub(h->d.object, p);
}

// ---------------------------------------------------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------------------------------------------------

// a. No diag.extra: no diag line in the plugin log; create() starts one detached autostart thread, as before.
static void test_diag_absent_no_lines() {
    th_set_diag(false);
    th_install_boot();
    th_create();
    TH_CHECK(th_threads.size() == 1);
    th_destroy();
    TH_CHECK(th_read_file(kLogPath).find("diag") == std::string::npos);
}

// b. diag.extra present: "diag create" at create() and "diag destroy" at destroy(), each with the uptime. The autostart
// thread is created as before, and destroy() starts nothing and creates no thread.
static void test_diag_create_destroy_lines() {
    th_set_diag(true);
    th_install_boot();
    th_mono = 345;
    th_create();
    const size_t threadsAfterCreate = th_threads.size();
    TH_CHECK(threadsAfterCreate == 1);
    TH_CHECK(th_count(th_read_file(kLogPath), "diag create, uptime s 345") == 1);

    th_mono = 400;
    th_destroy();
    TH_CHECK(th_threads.size() == threadsAfterCreate);
    TH_CHECK(th_spawns.empty());
    const std::string log = th_read_file(kLogPath);
    TH_CHECK(th_count(log, "diag destroy, uptime s 400") == 1);
    TH_CHECK(log.find("diag create, uptime s 345") < log.find("diag destroy, uptime s 400"));
}

// c. diag.extra present: the autostart routine still starts boot.sh once after 15 s, and a focus 10 s later is still
// rate-limited (the same timing as without diag.extra).
static void test_diag_autostart_unchanged() {
    th_set_diag(true);
    th_install_boot();
    th_mono = 100;
    th_create();
    TH_CHECK(th_threads.size() == 1);
    if (th_threads.size() != 1) return;
    TH_CHECK(th_threads[0].fn == autostartThread);
    th_threads[0].fn(th_threads[0].arg);   // the detached thread's body, run by hand
    TH_CHECK(th_sleeps.size() == 1 && th_sleeps[0] == 15);
    TH_CHECK(th_spawns.size() == 1);
    if (th_spawns.size() == 1) {
        TH_CHECK(th_spawns[0].path == "/bin/sh");
        TH_CHECK(th_spawns[0].argv0 == "/bin/sh");
        TH_CHECK(th_spawns[0].argv1 == kBoot);
    }

    th_mono = 110;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);   // within 30 s of the autostart: rate-limited
}

// d. The flag is read at create(): removing diag.extra before destroy() still logs the destroy line (cached flag);
// the next create() reads the flag again and, with the file gone, logs nothing diag.
static void test_diag_flag_read_at_create_only() {
    th_set_diag(true);
    th_install_boot();
    th_mono = 200;
    th_create();
    th_set_diag(false);
    th_mono = 210;
    th_destroy();
    TH_CHECK(th_count(th_read_file(kLogPath), "diag destroy, uptime s 210") == 1);

    th_mono = 220;
    th_create();                 // flag absent: no create line
    th_mono = 230;
    th_destroy();                // and no destroy line
    const std::string log = th_read_file(kLogPath);
    TH_CHECK(th_count(log, "diag create") == 1);
    TH_CHECK(th_count(log, "diag destroy") == 1);

    th_set_diag(true);
    th_mono = 240;
    th_create();                 // flag back: create line again
    TH_CHECK(th_count(th_read_file(kLogPath), "diag create, uptime s 240") == 1);
    th_destroy();
}

// ---------------------------------------------------------------------------------------------------------------------
// Runner
// ---------------------------------------------------------------------------------------------------------------------
struct TestCase {
    const char* name;
    void (*run)();
};

int main(int, char**) {
    const TestCase tests[] = {
        {"diag_absent_no_lines", test_diag_absent_no_lines},
        {"diag_create_destroy_lines", test_diag_create_destroy_lines},
        {"diag_autostart_unchanged", test_diag_autostart_unchanged},
        {"diag_flag_read_at_create_only", test_diag_flag_read_at_create_only},
    };
    const size_t count = sizeof(tests) / sizeof(tests[0]);
    size_t failed = 0;
    for (size_t i = 0; i < count; ++i) {
        th_reset();
        th_failures.clear();
        tests[i].run();
        if (th_failures.empty()) {
            printf("PASS %s\n", tests[i].name);
        } else {
            ++failed;
            printf("FAIL %s\n", tests[i].name);
            for (size_t j = 0; j < th_failures.size(); ++j)
                printf("    %s\n", th_failures[j].c_str());
        }
    }
    th_reset();
    th_remove_root();
    printf("%zu of %zu tests passed\n", count - failed, count);
    return failed ? 1 : 0;
}

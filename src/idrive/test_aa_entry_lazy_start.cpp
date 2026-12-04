// SPDX-License-Identifier: GPL-3.0-only
// Host regression harness for src/idrive/aa_entry_plugin.cpp: the lazy.start marker and the automatic start of the
// Android Auto service (boot.sh). Not built into the package; runs on a Linux/WSL host.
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
//   mkdir -p build && g++ -m32 -std=gnu++11 -Wall -Wextra -I src/idrive/test_stubs -I src/idrive src/idrive/test_aa_entry_lazy_start.cpp -o build/test_aa_entry_lazy_start -lpthread
//   ./build/test_aa_entry_lazy_start
// Prints PASS or FAIL per test. Exit status 0 when all tests pass, 1 otherwise. Command-line arguments are ignored.
//
// Tests (names as printed):
//   marker_absent_autostart          no marker: one detached thread; its routine sleeps 15 s and starts boot.sh once
//   marker_present_no_thread         marker: no thread, no spawn, plugin log says "autostart skipped (lazy.start)"
//   marker_present_entry_focus_starts marker + service down: entryFocus starts boot.sh at once (first start is not rate-limited)
//   repeated_focus_no_extra_spawns   repeated focus within 30 s: still one start; a fresh state file suppresses starts
//   startup_failure_and_retry        boot.sh missing / spawn() failing: the attempt is rate-limited, retried after 30 s
//   stale_state_at_start             marker + stale state file (phone=1, older than 8 s) at start: request file
//                                    exists before the start, one start
//   marker_absent_then_focus_rate_limit  original behaviour (no marker): autostart, then focus is rate-limited
//   destroy_recreate                 the marker is read at every create(), not once
//   restart_button_unaffected        the restart page still reaches restartService with and without the marker

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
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

static void th_set_mtime(const char* logical, time_t when) {
    struct timespec ts[2];
    ts[0].tv_sec = when;
    ts[0].tv_nsec = 0;
    ts[1] = ts[0];
    ::utimensat(AT_FDCWD, th_translate(logical).c_str(), ts, 0);
}

// writes a state file whose mtime is `ageSeconds` before the fake wall clock (fresh when age <= 8)
static void th_write_state(const std::string& text, time_t ageSeconds) {
    th_write_file("/fs/ram3/nbt-aa-state", text);
    th_set_mtime("/fs/ram3/nbt-aa-state", th_wall - ageSeconds);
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
    std::string tmpl = std::string(base) + "/nbt-lazy-XXXXXX";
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

static void th_remove_root() {
    if (th_root.empty()) return;
    const std::string cmd = "rm -rf '" + th_root + "'";
    int rc = system(cmd.c_str());
    (void)rc;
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

static const char* const kMarkerPath = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/lazy.start";
static const char* const kStatePath = "/fs/ram3/nbt-aa-state";

static void th_set_marker(bool present) {
    if (present) th_write_file(kMarkerPath, "");
    else th_remove_file(kMarkerPath);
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

// a. No marker: create() starts one detached thread; its routine sleeps 15 s and starts boot.sh once.
static void test_marker_absent_autostart() {
    th_set_marker(false);
    th_install_boot();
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
}

// b. Marker present: no autostart thread, no spawn, and the plugin logs that it skipped the autostart.
static void test_marker_present_no_thread() {
    th_set_marker(true);
    th_install_boot();
    th_create();
    TH_CHECK(th_threads.empty());
    TH_CHECK(th_spawns.empty());
    TH_CHECK(th_read_file("/fs/ram3/nbt-aa-plugin.log").find("autostart skipped (lazy.start)") != std::string::npos);
}

// c. Marker present, service down: the first focus starts boot.sh at once (launch time 100 is not rate-limited).
static void test_marker_present_entry_focus_starts() {
    th_set_marker(true);
    th_install_boot();
    th_create();
    th_mono = 100;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);
    if (th_spawns.size() == 1) {
        TH_CHECK(th_spawns[0].path == "/bin/sh");
        TH_CHECK(th_spawns[0].argv0 == "/bin/sh");
        TH_CHECK(th_spawns[0].argv1 == kBoot);
        TH_CHECK(th_spawns[0].requestExisted);   // the request file is written before the start
    }
    TH_CHECK(th_real_exists("/fs/ram3/nbt-aa-request"));
    TH_CHECK(th_threads.empty());
}

// d. Repeated focus: the 30 s rate limit and the state file keep the number of starts at one, until the service has
// been down for 30 s and no fresh state file exists. boot.sh's own service.lock guard handles any duplicate start.
static void test_repeated_focus_no_extra_spawns() {
    th_set_marker(true);
    th_install_boot();
    th_create();
    th_mono = 100;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);

    th_mono = 105;  th_focus(kEntryState, false);
    th_mono = 110;  th_focus(kEntryState, true);
    th_mono = 115;  th_focus(kEntryState, false);
    th_mono = 120;  th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);   // service still down, but within 30 s of the first start

    // service is up and waiting for a phone (fresh state file): no start, whatever the time
    th_mono = 125;
    th_write_state("state=waiting_for_phone phone=0\n", 1);
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);
    th_mono = 400;
    th_write_state("state=waiting_for_phone phone=0\n", 1);
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);

    // service gone (state file removed) and more than 30 s since the last start: a new start is allowed
    th_mono = 401;
    th_remove_file(kStatePath);
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 2);
}

// e. Startup failures: a missing boot.sh and a failing spawn() are both retried only after the 30 s rate limit.
static void test_startup_failure_and_retry() {
    // (i) boot.sh missing: the attempt is made (and rate-limited) but nothing is spawned
    th_set_marker(true);
    th_create();
    th_mono = 100;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.empty());
    th_mono = 110;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.empty());
    th_install_boot();
    th_mono = 131;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);

    // (ii) spawn() returns -1: no crash, next attempt only after 30 s
    th_reset();
    th_set_marker(true);
    th_install_boot();
    th_spawnResult = -1;
    th_create();
    th_mono = 100;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);
    th_mono = 110;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);
    th_mono = 131;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 2);
}

// f. Stale state file at head unit start: the state file says phone=1 but is older than 8 s, so the plugin sees the
// service as down. Detecting an attached phone is native_service behaviour and is outside this harness.
// The request file must exist before the start, and exactly one start must happen.
static void test_stale_state_at_start() {
    th_set_marker(true);
    th_install_boot();
    th_write_state("state=running phone=1\n", 60);
    th_create();
    th_mono = 100;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);
    if (th_spawns.size() == 1) {
        TH_CHECK(th_spawns[0].requestExisted);
        TH_CHECK(th_spawns[0].argv1 == kBoot);
    }
}

// g. Original behaviour, unchanged: no marker, autostart starts boot.sh once; a focus 10 s later is rate-limited;
// a focus 31 s after the autostart is allowed to start again.
static void test_marker_absent_then_focus_rate_limit() {
    th_set_marker(false);
    th_install_boot();
    th_create();
    TH_CHECK(th_threads.size() == 1);
    if (th_threads.size() != 1) return;
    th_mono = 100;
    th_threads[0].fn(th_threads[0].arg);
    TH_CHECK(th_spawns.size() == 1);

    th_mono = 110;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 1);

    th_mono = 131;
    th_focus(kEntryState, true);
    TH_CHECK(th_spawns.size() == 2);
}

// h. The marker is read at every create(), not once: destroy() and create() again keeps the decision of the marker.
static void test_destroy_recreate() {
    th_set_marker(true);
    th_install_boot();
    th_create();
    th_destroy();
    th_create();
    TH_CHECK(th_threads.empty());
    th_destroy();

    th_set_marker(false);
    th_create();
    TH_CHECK(th_threads.size() == 1);
}

// i. The restart page is unaffected: restartService still tries a start (argv[0] is /bin/sh), after the first 60 s
// of the head unit, with the marker present or absent. Before 60 s nothing is started.
static void test_restart_button_unaffected() {
    for (int variant = 0; variant < 2; ++variant) {
        th_reset();
        th_set_marker(variant == 0);
        th_install_boot();
        th_create();
        th_mono = 59;
        th_focus(kRestartState, true);
        TH_CHECK(th_spawns.empty());
        th_mono = 60;
        th_focus(kRestartState, true);
        TH_CHECK(th_spawns.size() == 1);
        if (th_spawns.size() == 1) TH_CHECK(th_spawns[0].argv0 == "/bin/sh");
    }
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
        {"marker_absent_autostart", test_marker_absent_autostart},
        {"marker_present_no_thread", test_marker_present_no_thread},
        {"marker_present_entry_focus_starts", test_marker_present_entry_focus_starts},
        {"repeated_focus_no_extra_spawns", test_repeated_focus_no_extra_spawns},
        {"startup_failure_and_retry", test_startup_failure_and_retry},
        {"stale_state_at_start", test_stale_state_at_start},
        {"marker_absent_then_focus_rate_limit", test_marker_absent_then_focus_rate_limit},
        {"destroy_recreate", test_destroy_recreate},
        {"restart_button_unaffected", test_restart_button_unaffected},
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

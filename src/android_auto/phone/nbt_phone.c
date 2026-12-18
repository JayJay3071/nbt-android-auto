/* nbt_phone: "Install update from phone" on iDrive's Advanced page. Started by the HMI plugin from the running slot as
 *   <slot>/nbt_phone update
 * One run at a time. /fs/ram3/nbt-phone-claim holds its pid: native_service then ends its session and leaves the
 * phone alone (state phone_claimed). It starts the slot's accessory_window --owned-window (it keeps the head unit's own
 * AOA tools and MTP module off the phone while it lives, and ends with this process), switches the phone to the NBT
 * Updater accessory identity, lets nbt_phone_usb --update install the release the app downloaded (phone_update.c) and
 * resets the phone afterwards. Then it keeps the claim until the phone is unplugged (at most 10 min), so the result
 * stays on iDrive's page and Android Auto does not take the phone back at once. One try per request.
 * Progress: /fs/ram3/nbt-phone.log, its last line on iDrive's page while the state is phone_claimed.
 * First written by biofotis (2026-12-05), for a signed package; here a release of this repository.
 * SPDX-License-Identifier: GPL-3.0-only */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CLAIM_FILE "/fs/ram3/nbt-phone-claim"
#define STATUS_FILE "/fs/ram3/nbt-phone.log"
#define WINDOW_LOG "/fs/ram3/nbt-phone-window.log"
#define USB_VENDOR_PEIKER 0x2239
#define USB_VENDOR_APPLE 0x05ac
#define USB_VENDOR_GOOGLE 0x18d1
#define PHONE_NONE 0
#define PHONE_NORMAL 1
#define PHONE_ACCESSORY 2

static unsigned found_v, found_p, found_aoa;
static int g_several;
static char g_dir[200] = "/fs/ram3/nbt-aa-slot";   /* this program's folder (the slot): nbt_phone_usb, accessory_window */

static long long ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* one line for iDrive's page (and stdout, the log of this run) */
static void status(const char* format, ...)
{
    char text[200];
    FILE* f;
    va_list a;
    va_start(a, format);
    vsnprintf(text, sizeof(text), format, a);
    va_end(a);
    printf("nbt_phone: %s\n", text);
    if ((f = fopen(STATUS_FILE, "a"))) {
        fprintf(f, "%s\n", text);
        fclose(f);
    }
}

static int write_file(const char* path, const char* text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644), ok;
    if (fd < 0)
        return 0;
    ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
    return close(fd) == 0 && ok;
}

/* The output of the QNX "usb" tool: PHONE_NORMAL / PHONE_ACCESSORY with *bus / *device when exactly one candidate is
 * there (as nbt-android-auto's native_service found it: no hubs, audio, HID, storage, video, Peiker or Apple devices) */
static int find_phone(int* bus, int* device)
{
    FILE* f = popen("PATH=$PATH:/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin LD_LIBRARY_PATH=/lib:/usr/lib:/opt/sys/lib usb", "r");
    char line[256];
    int b = -1, cur = 0, have = 0, d = 0, matches = 0, result = PHONE_NONE, have_cls = 0;
    unsigned v = 0, p = 0, cls = 0, x;
    if (!f)
        return PHONE_NONE;
    for (;;) {
        char* got = fgets(line, sizeof(line), f);
        int next_dev = got && sscanf(line, "Device Address : %d", &cur) == 1;
        int next_bus = got && !next_dev && sscanf(line, "USB %d", &x) == 1;
        if ((!got || next_dev || next_bus) && have) {   /* the device before is complete */
            int type = PHONE_NONE;
            if (v && p && v != USB_VENDOR_PEIKER && v != USB_VENDOR_APPLE &&
                !(cls == 0x01 || cls == 0x02 || cls == 0x03 || cls == 0x08 || cls == 0x09 || cls == 0x0e))
                type = v == USB_VENDOR_GOOGLE && (p == 0x2d00 || p == 0x2d01) ? PHONE_ACCESSORY : PHONE_NORMAL;
            if (type) {
                ++matches;
                *bus = b;
                *device = d;
                result = type;
                if (type == PHONE_NORMAL) {
                    found_v = v;
                    found_p = p;
                } else
                    found_aoa = p;
            }
            have = 0;
        }
        if (!got)
            break;
        if (next_bus) {
            b = (int)x;
            continue;
        }
        if (next_dev) {
            if (b >= 0 && cur > 0) {
                have = 1;
                d = cur;
                v = p = cls = 0;
                have_cls = 0;
            }
            continue;
        }
        if (!have)
            continue;
        if (sscanf(line, "Vendor : 0x%x", &x) == 1)
            v = x;
        else if (sscanf(line, "Product : 0x%x", &x) == 1)
            p = x;
        else if (!have_cls && sscanf(line, "Class : 0x%x", &x) == 1) {
            cls = x;   /* the first Class line is the device class */
            have_cls = 1;
        }
    }
    pclose(f);
    g_several = matches > 1;
    return matches == 1 ? result : PHONE_NONE;
}

/* nbt_phone_usb <mode> <bus> <device>, its output to /fs/ram3/nbt-phone-<log>.log; its exit code, -1 if killed */
static int usb_step(const char* mode, int bus, int device, const char* log, int seconds)
{
    char b[16], d[16], path[96], tool[240];
    pid_t pid;
    int st = 0;
    long long limit = ms() + seconds * 1000LL;
    snprintf(b, sizeof(b), "%d", bus);
    snprintf(d, sizeof(d), "%d", device);
    snprintf(path, sizeof(path), "/fs/ram3/nbt-phone-%s.log", log);
    snprintf(tool, sizeof(tool), "%s/nbt_phone_usb", g_dir);
    pid = fork();
    if (pid == 0) {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        }
        setenv("LD_LIBRARY_PATH", "/opt/sys/lib:/lib:/usr/lib", 1);
        execl(tool, "nbt_phone_usb", mode, b, d, (char*)0);
        _exit(127);
    }
    if (pid < 0)
        return -1;
    while (waitpid(pid, &st, WNOHANG) == 0) {
        if (ms() > limit) {
            kill(pid, SIGKILL);
            waitpid(pid, &st, 0);
            return -1;
        }
        usleep(100000);
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int log_has(const char* log, const char* token)
{
    char path[96], l[256];
    FILE* f;
    int hit = 0;
    snprintf(path, sizeof(path), "/fs/ram3/nbt-phone-%s.log", log);
    if (!(f = fopen(path, "r")))
        return 0;
    while (!hit && fgets(l, sizeof(l), f))
        hit = strstr(l, token) != 0;
    fclose(f);
    return hit;
}

static void set_ids(int type)
{
    char id[16];
    snprintf(id, sizeof(id), "%04x:%04x", found_v, found_p);
    setenv("NBT_PHONE_ID", id, 1);
    if (found_aoa == 0x2d01)
        setenv("NBT_AOA_PRODUCT", "2d01", 1);
    else
        unsetenv("NBT_AOA_PRODUCT");
    if (type == PHONE_ACCESSORY)
        setenv("NBT_RESET_AOA", "1", 1);
    else
        unsetenv("NBT_RESET_AOA");
}

/* waits up to ms_limit for exactly one phone of the given type */
static int wait_for(int want, int* bus, int* device, long long ms_limit)
{
    long long limit = ms() + ms_limit;
    while (ms() < limit) {
        if (find_phone(bus, device) == want)
            return 1;
        usleep(want == PHONE_ACCESSORY ? 100000 : 500000);
    }
    return 0;
}

static int other_running(void)
{
    char text[32] = "";
    FILE* f = fopen(CLAIM_FILE, "r");
    int pid;
    if (!f)
        return 0;
    if (!fgets(text, sizeof(text), f))
        text[0] = 0;
    fclose(f);
    pid = atoi(text);
    return pid > 0 && pid != getpid() && (kill(pid, 0) == 0 || errno == EPERM);
}

/* accessory_window is up: the paths it covers refuse to open (EACCES), as nbt_phone_usb checks before it switches */
static int window_up(void)
{
    static const char* const paths[] = {"/opt/mm/bin/aoap-switch", "/fs/sda0/opt/mm/bin/aoap-switch",
                                        "/opt/mm/bin/devc-serusb-aoap", "/fs/sda0/opt/mm/bin/devc-serusb-aoap"};
    unsigned i, covered = 0;
    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        int fd = open(paths[i], O_RDONLY);
        if (fd >= 0) {
            close(fd);
            return 0;
        }
        if (errno == EACCES)
            ++covered;
        else if (errno != ENOENT)
            return 0;
    }
    return covered > 0;
}

/* accessory_window --owned-window as our child: it ends by itself when this process does (it checks its parent) */
static pid_t start_window(void)
{
    long long limit = ms() + 5000;
    char tool[240];
    pid_t pid;
    snprintf(tool, sizeof(tool), "%s/accessory_window", g_dir);
    pid = fork();
    if (pid == 0) {
        int fd = open(WINDOW_LOG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        }
        setenv("LD_LIBRARY_PATH", "/opt/sys/lib:/lib:/usr/lib", 1);
        execl(tool, "accessory_window", "--owned-window", (char*)0);
        _exit(127);
    }
    if (pid < 0)
        return -1;
    while (ms() < limit) {
        int st;
        if (window_up())
            return pid;
        if (waitpid(pid, &st, WNOHANG) == pid)
            return -1;   /* it ended: see WINDOW_LOG */
        usleep(100000);
    }
    kill(pid, SIGTERM);
    waitpid(pid, 0, 0);
    return -1;
}

static void stop_window(pid_t pid)
{
    long long limit = ms() + 3000;
    int st;
    if (pid <= 0)
        return;
    kill(pid, SIGTERM);
    while (ms() < limit && waitpid(pid, &st, WNOHANG) == 0)
        usleep(100000);
    if (waitpid(pid, &st, WNOHANG) == 0) {
        kill(pid, SIGKILL);
        waitpid(pid, &st, 0);
    }
}

static int run(void)
{
    int bus = 0, device = 0, type, result;
    long long limit = ms() + 120000;
    status("Update: open NBT Updater, plug the phone in");
    while ((type = find_phone(&bus, &device)) == PHONE_NONE) {
        if (ms() > limit) {
            status(g_several ? "More than one USB device: leave only the phone plugged in" : "No phone found");
            return 2;
        }
        sleep(1);
    }
    if (type == PHONE_ACCESSORY) {   /* still in an accessory mode (another app's): back to its normal mode first */
        status("Phone: leaving its accessory mode");
        set_ids(PHONE_ACCESSORY);
        usb_step("--reset", bus, device, "reset", 10);
        if (!wait_for(PHONE_NORMAL, &bus, &device, 15000)) {
            status("The phone did not come back: unplug it and plug it in again");
            return 3;
        }
    }
    set_ids(PHONE_NORMAL);
    status("Phone found (%04x:%04x): switching it to NBT Updater", found_v, found_p);
    usb_step("--switch-update", bus, device, "switch", 20);
    if (!log_has("switch", "AOA_PROTOCOL_OK")) {
        status("This phone did not switch to the updater: unplug it and try again");
        return 4;
    }
    if (!wait_for(PHONE_ACCESSORY, &bus, &device, 5000)) {
        status("The phone did not come back as NBT Updater: unplug it and try again");
        return 5;
    }
    set_ids(PHONE_ACCESSORY);
    result = usb_step("--update", bus, device, "update", 900);
    printf("nbt_phone: nbt_phone_usb --update ended with %d\n", result);
    /* out of the updater's accessory mode, so the phone is a normal USB device again */
    if (find_phone(&bus, &device) == PHONE_ACCESSORY) {
        set_ids(PHONE_ACCESSORY);
        usb_step("--reset", bus, device, "reset", 10);
    }
    return result == 0 ? 0 : 6;
}

/* the result stays on iDrive's page, and Android Auto off the phone, until it is unplugged (at most 10 min) */
static void wait_unplugged(void)
{
    long long limit = ms() + 600000;
    int bus, device;
    while (ms() < limit && find_phone(&bus, &device) != PHONE_NONE)
        sleep(2);
}

int main(int argc, char** argv)
{
    char pid_text[24];
    int result;
    pid_t window;
    const char* slash = strrchr(argv[0], '/');
    if (argc != 2 || strcmp(argv[1], "update")) {
        fputs("Usage: nbt_phone update\n", stderr);
        return 2;
    }
    if (slash && slash > argv[0] && (size_t)(slash - argv[0]) < sizeof(g_dir))
        snprintf(g_dir, sizeof(g_dir), "%.*s", (int)(slash - argv[0]), argv[0]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (other_running()) {
        puts("nbt_phone: already running");
        return 1;
    }
    write_file(STATUS_FILE, "");
    snprintf(pid_text, sizeof(pid_text), "%d\n", (int)getpid());
    if (!write_file(CLAIM_FILE, pid_text)) {
        status("Cannot write to /fs/ram3");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    status("Keeping the head unit's own phone tools away ...");
    window = start_window();
    if (window < 0) {
        status("Could not keep the head unit's phone tools away (" WINDOW_LOG ")");
        result = 7;
    } else {
        result = run();
        stop_window(window);
    }
    if (result)
        status("Not installed (%d): unplug the phone", result);
    wait_unplugged();
    unlink(CLAIM_FILE);
    printf("nbt_phone: done %d\n", result);
    return result;
}

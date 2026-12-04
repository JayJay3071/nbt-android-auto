/* nbt_hmi_peek: watches values in the running HMI (HmiMain3D) through /proc/<pid>/as, read only.
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * Why (2026-12-04, the parking screen that is not left over CarPlay / Android Auto): HmiMain3D's
 * CHmiApplicationManager::activateMacroApplication (0x80b64a8 in the analysed build) keeps the application to return
 * to when the parking / side view / night vision screen goes, in a global (0x98bf47c): set from the active
 * application when the parking screen opens (unless that is a macro application itself: 10 parking, 11 side view,
 * 12 night vision), used when it closes. For 1 and 2 (radio, multimedia: the entertainment applications) the return
 * goes to the screen of the current audio source (CHmiBestStateService), for 0 / 14 to state 0x35a, for any other
 * application to that application itself. Our plugin is applicationType "Multimedia", and our source (f6) has no
 * screen of its own in the front HMI: the expected value while it hangs is 2. This tool shows the value as it
 * changes, with the parking state (/fs/ram3/nbt-aa-pdc, the plugin's CDS copy) and whether our picture is hidden.
 *
 * It reads only, nothing is written to the HMI. It first checks that the running HmiMain3D is the analysed build
 * (the bytes of the instructions that use the global) and does nothing otherwise.
 *
 * usage: nbt_hmi_peek [seconds (default 120)] [address ...]   (addresses in hex: more u32 values to watch)
 */
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define RETURN_APP 0x98bf47cu

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* the pid of HmiMain3D: /proc/<pid>/exefile ends in it */
static int hmi_pid(void)
{
    DIR* d = opendir("/proc");
    struct dirent* e;
    int pid = -1;
    if (!d)
        return -1;
    while ((e = readdir(d)) != 0 && pid < 0) {
        char path[64], exe[256];
        int fd, n;
        if (e->d_name[0] < '1' || e->d_name[0] > '9')
            continue;
        snprintf(path, sizeof(path), "/proc/%s/exefile", e->d_name);
        if ((fd = open(path, O_RDONLY)) < 0)
            continue;
        n = (int)read(fd, exe, sizeof(exe) - 1);
        close(fd);
        if (n <= 0)
            continue;
        exe[n] = 0;
        if (strstr(exe, "HmiMain3D"))
            pid = atoi(e->d_name);
    }
    closedir(d);
    return pid;
}

static int peek(int fd, unsigned addr, void* out, unsigned n)
{
    return pread(fd, out, n, (off_t)addr) == (ssize_t)n ? 0 : -1;
}

static void small_file(const char* path, char* out, unsigned size)
{
    int fd = open(path, O_RDONLY), n;
    out[0] = 0;
    if (fd < 0) {
        snprintf(out, size, "-");
        return;
    }
    n = (int)read(fd, out, size - 1);
    close(fd);
    out[n > 0 ? n : 0] = 0;
    out[strcspn(out, "\r\n")] = 0;
}

int main(int argc, char** argv)
{
    static const struct {
        unsigned addr;
        unsigned char bytes[10];
        unsigned n;
    } check[] = {
        {0x80b6524u, {0xa3, 0x7c, 0xf4, 0x8b, 0x09}, 5},                         /* mov %eax,0x98bf47c */
        {0x80b6550u, {0xa1, 0x7c, 0xf4, 0x8b, 0x09}, 5},                         /* mov 0x98bf47c,%eax */
        {0x80b65b4u, {0xc7, 0x05, 0x7c, 0xf4, 0x8b, 0x09, 0x02, 0, 0, 0}, 10},   /* movl $2,0x98bf47c */
    };
    unsigned watch[9], last[9];
    int nwatch = 1, i, have = 0, fd, pid;
    long seconds = argc > 1 ? atol(argv[1]) : 120;
    char path[64], pdc[64] = "", lastpdc[64] = "?", hidden = '?', lasthidden = '?';
    long long t0, end;
    watch[0] = RETURN_APP;
    for (i = 2; i < argc && nwatch < 9; ++i)
        watch[nwatch++] = (unsigned)strtoul(argv[i], 0, 16);
    if ((pid = hmi_pid()) < 0) {
        printf("nbt_hmi_peek: HmiMain3D not found\n");
        return 2;
    }
    snprintf(path, sizeof(path), "/proc/%d/as", pid);
    if ((fd = open(path, O_RDONLY)) < 0) {
        printf("nbt_hmi_peek: %s: cannot open\n", path);
        return 2;
    }
    for (i = 0; i < (int)(sizeof(check) / sizeof(check[0])); ++i) {
        unsigned char b[10];
        if (peek(fd, check[i].addr, b, check[i].n) || memcmp(b, check[i].bytes, check[i].n)) {
            printf("nbt_hmi_peek: HmiMain3D (pid %d) is not the analysed build (bytes at 0x%x differ): nothing read\n",
                   pid, check[i].addr);
            return 3;
        }
    }
    printf("nbt_hmi_peek: HmiMain3D pid %d, the analysed build; watching for %ld s\n", pid, seconds);
    printf("  0x%08x = the application to return to after the parking screen (1 radio, 2 multimedia, 10 parking ...)\n",
           RETURN_APP);
    setvbuf(stdout, 0, _IOLBF, 0);
    t0 = now_ms();
    end = t0 + seconds * 1000;
    while (now_ms() < end) {
        unsigned v[9];
        int changed = !have;
        for (i = 0; i < nwatch; ++i) {
            if (peek(fd, watch[i], &v[i], 4))
                v[i] = 0xdeadbeefu;
            if (have && v[i] != last[i])
                changed = 1;
        }
        small_file("/fs/ram3/nbt-aa-pdc", pdc, sizeof(pdc));
        hidden = access("/fs/ram3/nbt-aa-hidden", F_OK) == 0 ? 'y' : 'n';
        if (strcmp(pdc, lastpdc) || hidden != lasthidden)
            changed = 1;
        if (changed) {
            printf("%7.1f s", (now_ms() - t0) / 1000.0);
            for (i = 0; i < nwatch; ++i)
                printf("  [0x%x]=%u", watch[i], v[i]);
            printf("  pdc=%s  picture hidden=%c\n", pdc, hidden);
            memcpy(last, v, sizeof(v));
            snprintf(lastpdc, sizeof(lastpdc), "%s", pdc);
            lasthidden = hidden;
            have = 1;
        }
        usleep(100000);
    }
    close(fd);
    return 0;
}

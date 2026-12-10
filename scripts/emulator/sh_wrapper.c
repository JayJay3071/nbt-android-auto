/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * sh_wrapper.c - emulator only: /bin/sh there. The plugin starts nbt_reset through /bin/sh with iDrive's own
 * environment (on the car its LD_LIBRARY_PATH finds libsocket.so.3). In the emulator that environment also has
 * LD_PRELOAD with the emulator's libraries for HmiMain3D, which need HmiMain3D's symbols: any program started with it
 * stops at once ("ldd:FATAL: Could not resolve all symbols", emulator 2026-12-07). The car's HmiMain3D has no
 * LD_PRELOAD. So this, linked statically (LD_PRELOAD does not touch it), removes LD_PRELOAD and runs the image's shell
 * with the same arguments; each command goes to the serial log first (SH_WRAPPER lines). scripts/emulator.py builds it
 * and links /bin/sh to it.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv)
{
    char line[512];
    int i, n, fd = open("/dev/ser1", O_WRONLY);
    if (fd >= 0) {
        n = snprintf(line, sizeof(line), "SH_WRAPPER pid %d:", (int)getpid());
        for (i = 1; i < argc && n < (int)sizeof(line) - 1; ++i)
            n += snprintf(line + n, sizeof(line) - (size_t)n, " [%s]", argv[i]);
        if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
        line[n++] = '\n';
        if (write(fd, line, (size_t)n) < 0) { /* the log only */ }
        close(fd);
    }
    unsetenv("LD_PRELOAD");
    argv[0] = "sh";
    execv("/boot/bin/sh", argv);
    return 127;
}

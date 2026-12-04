// SPDX-License-Identifier: GPL-3.0-only
// Host stand-in for the QNX <spawn.h>, used only by the host regression harness
// (src/idrive/test_aa_entry_lazy_start.cpp). It declares what aa_entry_plugin.cpp uses and nothing more.
//
// The host glibc has its own <spawn.h> (posix_spawn). The harness is built with this directory first on the include
// path (-I src/idrive/test_stubs), so the plugin's #include <spawn.h> resolves here. The guard below is deliberately
// different from glibc's, so the two headers never mix. The flag values are arbitrary; the harness only checks calls.
#ifndef NBT_TEST_STUB_SPAWN_H
#define NBT_TEST_STUB_SPAWN_H

#include <signal.h>
#include <sys/types.h>

#define SPAWN_SETGROUP   0x0001UL
#define SPAWN_SETSIGDEF  0x0002UL
#define SPAWN_SETSIGMASK 0x0004UL
#define SPAWN_NOZOMBIE   0x0008UL
#define SPAWN_NEWPGROUP  0

struct inheritance {
    unsigned long flags;
    pid_t pgroup;
    sigset_t sigmask;
    sigset_t sigdefault;
};

// Defined by the harness (fake that records the call and returns a configurable result).
pid_t spawn(const char* path, int fd_count, const int fd_map[], const struct inheritance* inherit,
            char* const argv[], char* const envp[]);

#endif

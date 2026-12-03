/* nbt_carplay: the CarPlay-only call mode ("Maintain Bluetooth" unticked in iDrive's Advanced settings).
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 *
 * boot.sh decides the mode once per boot (/fs/ram3/nbt-cp-bt-mode "on" / "off", from maintain-bt-off in the package).
 * "on": everything as before. "off": the iPhone is not the car's Bluetooth telephone during CarPlay (nbt_knob,
 * selection 00), and its calls are played the car's own way (the knowledge base shared with us, car-proven there, not
 * here): the ring through the ring connection 093, the call through natp's NAD links and the call connection 090.
 *
 * Telephony rate: the car's NAD links run at 8000 Hz mono, 16 bit; in the "off" mode the iPhone is offered telephony
 * (and its microphone) at that rate only, so the voice needs no resampling. CAR-INPUT(nad-16k): whether the NAD links
 * also take 16000 Hz is not known (NOT PROVEN in the knowledge base); NBT_NAD_16K=1 or the package file nad-16k runs
 * them at 16000 and offers 16 kHz instead, to try it.
 * Not car-tested.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cp.h"
#include "cp_tel.h"

#define MODE_FILE "/fs/ram3/nbt-cp-bt-mode"
#define NAD16_FILE "/var/opt/hmi/data/rw/NbtAndroidAutoRT/nad-16k"

static int g_mode;
static unsigned g_nad_rate = 8000;

void tel_init(void)
{
    char b[8];
    const int n = file_read(MODE_FILE, b, sizeof(b) - 1);
    const char* e = getenv("NBT_NAD_16K");
    if (n > 0) {
        b[n] = 0;
        g_mode = !strncmp(b, "off", 3);
    }
    if ((e && !strcmp(e, "1")) || access(NAD16_FILE, F_OK) == 0)
        g_nad_rate = 16000;
    if (g_mode)
        say("tel: Maintain Bluetooth off: CarPlay-only calls, telephony at %u Hz (NAD links)", g_nad_rate);
}

int tel_mode(void)
{
    return g_mode;
}

unsigned tel_nad_rate(void)
{
    return g_nad_rate;
}

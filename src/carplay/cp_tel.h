/* nbt_carplay: the CarPlay-only call mode ("Maintain Bluetooth" unticked, docs/CARPLAY.md).
 * SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Valentin Radu
 */
#ifndef NBT_CARPLAY_CP_TEL_H
#define NBT_CARPLAY_CP_TEL_H

void tel_init(void);         /* once at the start: the mode of this boot, the NAD rate */
int tel_mode(void);          /* 1: the CarPlay-only call mode (/fs/ram3/nbt-cp-bt-mode "off") */
unsigned tel_nad_rate(void); /* the rate of the car's NAD links and of the telephony offered: 8000 (16000: nad-16k) */

#endif

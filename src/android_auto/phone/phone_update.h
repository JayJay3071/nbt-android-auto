/* Update from the phone over USB (nbt_phone_usb --update): see phone_update.c.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef NBT_PHONE_UPDATE_H
#define NBT_PHONE_UPDATE_H

/* One bulk transfer: input=1 reads up to *size bytes, input=0 writes *size bytes; *size = bytes moved.
 * Returns 1 on success, 0 on a failed/timed-out transfer, -1 when the phone is gone. */
typedef int (*nbt_update_io)(void* context, int input, unsigned char* data, unsigned* size);

/* Receives a release from the NBT Updater app and installs it into the slot not running. 0 = installed. */
int nbt_update_run(nbt_update_io io, void* context);

#endif

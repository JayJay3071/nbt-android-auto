# Head unit safety

**NEVER run `/sbin/shutdown` on the BMW NBT head unit.** This applies to humans and agents, whether working over
SSH, on the serial console, or through scripts or automation. The command causes a boot lock that can only be cleared
by disconnecting the vehicle battery.

To reset the head unit, send the diagnostic reset with `nbt_reset` (the head unit's own diagnostic port 127.0.0.1,
car-tested 2026-11-24, or the vehicle's ZGW, the central gateway).
Follow the [documented NBT reset procedure](src/idrive/reboot/README.md).

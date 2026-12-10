#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Valentin Radu
#
# Before nbt-bridge: makes sure the AIC8800's Bluetooth controller is there. Radxa's boot-time UART reset
# (rsetup-aic8800-reset@ttyS1) sometimes fails, or systemd-rfkill shuts off bt_default after aic8800_bsp
# loaded the firmware; unblock Bluetooth rfkill, kill any hung hciattach before resetting/attaching, and
# if the controller still does not come up, reboot so aic8800_bsp reloads fresh.
# --force: reset even when the controller is there (nbt-bridge.py, when pairing keeps failing).
ok() { timeout 5 bluetoothctl show 2>/dev/null | grep -q '^Controller'; }
unblock() {
    for r in /sys/class/rfkill/rfkill*; do
        [ -f "$r/type" ] && [ "$(cat "$r/type" 2>/dev/null)" = bluetooth ] && echo 1 > "$r/state" 2>/dev/null
    done
    for f in /var/lib/systemd/rfkill/*bluetooth*; do
        [ -f "$f" ] && echo 0 > "$f" 2>/dev/null
    done
}
force=$([ "$1" = --force ] && echo 1)
unblock
for i in 1 2 3; do
    [ -z "$force" ] && ok && exit 0
    force=""
    echo "nbt-bt-up: resetting the AIC8800 (attempt $i)"
    unblock
    pkill -9 -x hciattach 2>/dev/null
    systemctl stop rsetup-hciattach@ttyS1 2>/dev/null
    systemctl restart rsetup-aic8800-reset@ttyS1 || echo "nbt-bt-up: the reset service failed"
    systemctl is-active -q rsetup-hciattach@ttyS1 || systemctl start rsetup-hciattach@ttyS1 2>/dev/null || hciattach -s 1500000 /dev/ttyS1 any 1500000 flow nosleep
    sleep 3
done
ok && exit 0
unblock
sync
echo "nbt-bt-up: still no Bluetooth controller; rebooting"
systemctl --force --force reboot
exit 1

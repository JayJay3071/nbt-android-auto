#!/bin/sh
# nbt-plugin-type.sh TYPE - sets the applicationType of the installed plugin description (test, docs/PARKING-RETURN.md)
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Valentin Radu
#
# The parking screen over our page (2026-12-04): as applicationType "Multimedia" our page counts as iDrive's multimedia
# application, whose return after the parking screen is the screen of the current audio source (none for ours, f6).
# Another type may let iDrive return to our page by itself. This changes the attribute in the installed
# NbtAndroidAuto.xml; the HMI reads it at its start, so it applies after a reboot. The first run keeps the installed
# file as NbtAndroidAuto.xml.orig; every run starts from that copy. "restore" puts it back (as installed).
# A reinstall overwrites both.
#   plugin-type.sh TerminalUI | plugin-type.sh Multimedia | plugin-type.sh restore | plugin-type.sh   (shows it)
X=/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/NbtAndroidAuto.xml
if [ ! -f "$X" ]; then
    echo "$X not found"
    exit 2
fi
if [ -z "$1" ]; then
    grep applicationType "$X"
    exit 0
fi
[ -f "$X.orig" ] || cp "$X" "$X.orig" || exit 2
if [ "$1" = "restore" ]; then
    cp "$X.orig" "$X" && rm "$X.orig"
    grep applicationType "$X"
    echo "restored as installed: reboot to apply"
    exit 0
fi
case "$1" in
    *[!A-Za-z0-9_]*)
        echo "usage: $0 TYPE (letters, digits, _), e.g. TerminalUI or Multimedia; $0 restore"
        exit 2 ;;
esac
sed "s/applicationType=\"[A-Za-z0-9_]*\"/applicationType=\"$1\"/" "$X.orig" > "$X.new" && mv "$X.new" "$X" || exit 2
grep applicationType "$X"
echo "reboot to apply"

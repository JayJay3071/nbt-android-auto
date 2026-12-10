#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
#
# Prints the decoder-spawn code of an nbt_native_service.c (argv_text() up to the end of decoder_ready()) for the host
# test test_decoder_spawn.c. Works on the file of this revision and on older ones, which have no BEGIN / END markers.
# usage: extract_spawn_block.sh <nbt_native_service.c>
awk '
/^static void argv_text\(/ { on = 1 }
on { print }
on && /^static int decoder_ready\(/ { inready = 1 }
inready && /^}/ { exit }
' "$1"

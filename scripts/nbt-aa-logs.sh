#!/bin/sh
# "Show logs ..." on iDrive's Android Auto page, run every 2 s while the page is open: new lines of the logs, only the
# events a driver understands (phone, PDC, buttons, crashes, ...) in plain words, into a rolling buffer (RAM); the view
# is a status line and the buffer newest first. Installed as logs.sh.
P=/var/opt/hmi/data/rw/NbtAndroidAutoRT
R=/fs/ram3/nbt-aa-native
O=/fs/ram3/nbt-aa-logview.txt
B=/fs/ram3/nbt-aa-logroll.txt
S=/fs/ram3/nbt-aa-logroll.pos
touch $B $S
mv $S $S.old
: > $S
# name file sed-rules: the lines added since the last run (the last 20 the first time), translated, at most 10 per run
roll() {
  test -n "$2" && test -f "$2" || return 0
  n=`wc -l < "$2"`; n=`echo $n`
  prev=`grep "^$1 " $S.old | sed 1q`
  on=`echo "$prev" | cut -d' ' -f2`; of=`echo "$prev" | cut -d' ' -f3`
  if test "$of" = "$2" && test "$on" -le "$n"; then from=`expr $on + 1`; else from=`expr $n - 19`; fi
  test "$from" -lt 1 && from=1
  sed -n "$from,\$p" "$2" | sed -n "$3" | tail -10 >> $B
  echo "$1 $n $2" >> $S
}
{
  roll boot /fs/ram3/nbt-aa-boot.log '
    s/^=== boot.sh.*/Head unit started/p'
  roll events $P/events.log '
    s/^.* CRASH \(.*\)/CRASH: \1/p
    s/^.* FREEZE .*/Picture froze (no video for 15 s)/p
    s/^.* session running (phone=\([^ ]*\).*/Phone connected (\1)/p
    s/^.* session end: [^ ]* ended after \([0-9]*\)s.*/Phone disconnected after \1 s/p
    s/^.* session end: video recovery failed.*/Phone disconnected: picture recovery failed/p
    s/^.* nbt_hwvideo ended.*/Picture decoder restarted/p
    s/^.* service start.*/Android Auto service started/p
    s/^.* service stop.*/Android Auto service stopped/p'
  roll hmi /fs/ram3/nbt-aa-plugin.log '
    /^[0-9.]* parking assistant on, over our page/d
    s/^[0-9.]* parking assistant off over our page.*/PDC off: MENU pressed to leave the parking screen/p
    s/^[0-9.]* parking assistant on.*/PDC on: iDrive shows the parking screen/p
    s/^[0-9.]* parking assistant off.*/PDC off: back to Android Auto/p
    s/^[0-9.]* parking assistant reported on, the driver.*/PDC still on: Android Auto opened anyway/p
    s/^[0-9.]* HMI restarted.*/iDrive restarted/p
    s/^[0-9.]* Android Auto stopped by the driver.*/Android Auto stopped (menu)/p
    s/^[0-9.]* Open Android Auto: starting.*/Android Auto started again (menu)/p
    s/^[0-9.]* decoder hardware now.*/Decoder switched, head unit restarts/p
    s/^[0-9.]* start at boot now \([01]\).*/Start at boot: \1/p
    s/^[0-9.]* system restart requested.*/Head unit restart requested/p
    s/^[0-9.]* system restart failed.*/Head unit restart failed/p
    s/^[0-9.]* call screen: the driver chose iDrive.*/Phone call: shown in iDrive/p'
  roll aa "`ls -t $R/capture-*.log | sed 1q`" '
    s/.*TLS Handshake Complete.*/Android Auto: phone paired/p
    s/.*now playing: \(.*\)/Playing: \1/p
    s/.*AA_STALL.*/Android Auto: picture stalled/p
    s/.*AA_USB_IN_FAILED.*/Android Auto: phone USB lost/p'
  roll dec "`ls -t $R/nbt_decoder-*.log | sed 1q`" '
    s/.*terminated \(SIG[A-Z]*\).*/CRASH: decoder (\1)/p
    s/.*the picture needs a reboot.*/Picture stuck (reverse camera?): restart the head unit/p'
  roll knob $R/knob.log '
    /ROTARY/d
    s/^\[Knob->AA\] \([A-Z_]*\) K [0-9]* 1$/Button: \1/p
    s/^\[Wheel->AA\] \([A-Z_]*\) K [0-9]* 1$/Steering wheel: \1/p
    s/^\[MFL->AA\] key \([0-9]*\)/Steering wheel key \1/p
    s/^\[Knob\] NAV: Android Auto to the front.*/NAV: Android Auto to the front/p
    s/^\[Knob\] \([A-Z_]*\): leave Android Auto.*/\1: back to iDrive/p
    s/^\[Knob\] start at boot: Android Auto to the front.*/Android Auto opened at boot/p
    s/^\[Volume\] car level .* -> Android Auto \([0-9]*%\)/Volume \1/p
    s/^\[Call\] call (connection.*/Phone call started/p
    s/^\[Call\] call over.*/Phone call over/p
    s/^\[Voice\] short press: BMW voice.*/Voice button: BMW voice control/p
    s/^\[Source\] Android Auto source .* left.*/Audio: another source/p
    s/^\[Source\] back on the Android Auto source.*/Audio: back to Android Auto/p'
  roll hud /fs/ram3/nbt-cluster.log '
    s/^\[hudwake\] route started.*/HUD: waking it up (short iDrive route)/p
    s/^\[hudwake\] layout found.*/HUD ready/p
    s/^\[cluster\] HUD layout (learned.*/HUD layout learned from iDrive/p'
} 2>/dev/null
rm -f $S.old
tail -60 $B > $B.tmp && mv $B.tmp $B
{
  st=`sed -n -e 's/^state=//p' /fs/ram3/nbt-aa-state`
  ph=`sed -n -e 's/^phone=//p' /fs/ram3/nbt-aa-state`
  if test -e $P/decoder.hw; then d=HW; else d=SW; fi
  fl=""
  for f in decoder.stuck decoder.hwfail reboot.required; do test -e $R/$f && fl="$fl $f"; done
  echo "`cat $P/VERSION` | $st $ph | $d$fl"
  sed -n '1!G;h;$p' $B
} 2>/dev/null | cut -c1-200 > $O.tmp
mv $O.tmp $O

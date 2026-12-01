#!/bin/sh
# "Show logs ..." on iDrive's Android Auto page, run every 2 s while the page is open: new lines of the main logs go
# into a rolling buffer (RAM), the view is a status line and the buffer newest first. Installed as logs.sh.
P=/var/opt/hmi/data/rw/NbtAndroidAutoRT
R=/fs/ram3/nbt-aa-native
O=/fs/ram3/nbt-aa-logview.txt
B=/fs/ram3/nbt-aa-logroll.txt
S=/fs/ram3/nbt-aa-logroll.pos
touch $B $S
mv $S $S.old
: > $S
# tag file [exclude]: the lines added since the last run (the last 3 the first time), at most 10 per run
roll() {
  test -n "$2" && test -f "$2" || return 0
  n=`wc -l < "$2"`; n=`echo $n`
  prev=`grep "^$1 " $S.old | sed 1q`
  on=`echo "$prev" | cut -d' ' -f2`; of=`echo "$prev" | cut -d' ' -f3`
  if test "$of" = "$2" && test "$on" -le "$n"; then from=`expr $on + 1`; else from=`expr $n - 2`; fi
  test "$from" -lt 1 && from=1
  if test -n "$3"; then sed -n "$from,\$p" "$2" | grep -v -e "$3"; else sed -n "$from,\$p" "$2"; fi |
    tail -10 | sed "s/^/$1| /" >> $B
  echo "$1 $n $2" >> $S
}
{
  roll boot /fs/ram3/nbt-aa-boot.log
  roll hmi /fs/ram3/nbt-aa-plugin.log CDS
  roll aa "`ls -t $R/capture-*.log | sed 1q`"
  roll dec "`ls -t $R/nbt_decoder-*.log | sed 1q`"
  roll snd $R/sound.log
  roll knob $R/knob.log
  roll hud /fs/ram3/nbt-cluster.log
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

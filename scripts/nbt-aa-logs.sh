#!/bin/sh
# "Show logs ..." on iDrive's Android Auto page: a short summary for debugging in the car (the plugin shows the first
# 16 lines of /fs/ram3/nbt-aa-logview.txt). Installed as logs.sh in the package.
P=/var/opt/hmi/data/rw/NbtAndroidAutoRT
R=/fs/ram3/nbt-aa-native
O=/fs/ram3/nbt-aa-logview.txt
{
  echo "Version `cat $P/VERSION 2>/dev/null`"
  sed -n -e 's/^state=/State: /p' -e 's/^phone=/Phone: /p' -e 's/^reboot=/Reboot needed: /p' /fs/ram3/nbt-aa-state 2>/dev/null
  if test -e $P/decoder.hw; then echo "Decoder: Hardware"; else echo "Decoder: Software"; fi
  for f in decoder.stuck decoder.hwfail reboot.required; do test -e $R/$f && echo "Flag: $f"; done
  L=`ls -t $R/nbt_decoder-*.log 2>/dev/null | sed 1q`
  test -n "$L" && grep -h -e failed -e stuck -e "giving up" -e "hw: stream" -e "video: stream" -e "took over" $L | tail -4
  C=`ls -t $R/capture-*.log 2>/dev/null | sed 1q`
  test -n "$C" && grep -h -e AA_STALL -e AA_USB_IN_FAILED -e AA_VIDEO_CAPTURE_STOP -e AA_VIDEO_RATE $C | tail -3
  grep -v CDS /fs/ram3/nbt-aa-plugin.log 2>/dev/null | tail -3
} 2>/dev/null | cut -c1-70 > $O.tmp
mv $O.tmp $O

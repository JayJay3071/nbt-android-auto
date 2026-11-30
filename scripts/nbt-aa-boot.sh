#!/bin/sh
# Android Auto on the original NBT: start the service from the PERSISTENT package (installed by car-aa-autostart-install.sh).
# Started by the "Android Auto" HMI plugin (libNbtAndroidAuto.so) when the HMI loads it, and again when the page
# is opened while the service is not running. Also usable by hand: sh /var/opt/hmi/data/rw/NbtAndroidAutoRT/boot.sh
# Hardware video path (VideoApp, car-proven 2026-11-07), iDrive controller (nbt_knob), RAM only at runtime.
# Disable the automatic start: touch /var/opt/hmi/data/rw/NbtAndroidAutoRT/disabled
P=/var/opt/hmi/data/rw/NbtAndroidAutoRT
R=/fs/ram3/nbt-aa-native
LOG=/fs/ram3/nbt-aa-boot.log
exec >> $LOG 2>&1
echo "=== boot.sh `date`"
if test -e $P/disabled; then echo 'disabled'; exit 0; fi
# Never remove the marker here: native_service serializes stale-lock recovery.
if test -e $R/service.lock; then
  LP=`sed 1q $R/service.lock 2>/dev/null`
  case "$LP" in
    ''|*[!0-9]*|0|1) echo "ambiguous service.lock; refusing to start"; exit 1;;
  esac
  if kill -0 "$LP" 2>/dev/null; then echo "service already running (lock, pid $LP)"; exit 0; fi
  echo "possibly stale service.lock (pid $LP): native_service will check"
fi
mkdir -p $R
chmod 700 $R
for f in native_service nbt_android_auto nbt_knob nbt_hwvideo decode_runner accessory_window fifo_http; do
  cp $P/$f $R/$f && chmod 700 $R/$f
done
# io-nme's global options as they are at boot, saved by decode_runner on its first start (2026-11-12, see
# nbt_decode_runner.cpp): a new boot takes a new copy
rm -f $R/nme-options.saved $R/nme-options.saved.tmp
# optional: Android Auto media sound over USB (without the program the phone plays over Bluetooth)
# a leftover player would share the sound FIFO with the new one (and a running binary cannot be overwritten)
slay -f -Q nbt_a2i_play 2>/dev/null
# a controller observer that was started by hand (swapped while a session ran) is not a child of the old service
slay -f -Q nbt_knob 2>/dev/null
# Android Auto as "iPod over Bluetooth" (car 2026-11-24, see iap.sh): native_service gets our A2DP sound device
# (nbt_aa_wms) as its media sound player under the name nbt_a2i_play; the old player is not used then.
# Off: touch $P/iap.off (then the old player and the Bluetooth entry as before).
IAP=''
if test -x $P/nbt_aa_wms -a -x $P/nbt_ipod_tap -a -x $P/nbt_aa_ipod -a -f $P/iap.sh -a ! -e $P/iap.off; then IAP=1; fi
for p in `pidin ar | grep -e 'nbt_ipod_tap --mount' -e 'nbt_aa_ipod --mount' -e 'nbt_aa_wms' | grep -v grep | sed 's/^ *//' | cut -d' ' -f1`; do
  kill -9 $p 2>/dev/null
done
if test -n "$IAP"; then
  cp $P/nbt_aa_wms $R/nbt_a2i_play && chmod 700 $R/nbt_a2i_play
  echo 'ipod over bluetooth mode on'
elif test -x $P/nbt_a2i_play; then cp $P/nbt_a2i_play $R/nbt_a2i_play && chmod 700 $R/nbt_a2i_play; fi
if test -e $P/sound.args; then cp $P/sound.args $R/sound.args; fi
# Sound on the Bluetooth audio source (car 2026-11-23): with sound.args "input_stereo_0 2" the Android Auto media
# sound goes to the amplifier input the head unit routes for its Bluetooth / iPod sources, so it is heard on the
# phone's Bluetooth audio entry in iDrive (phone connected by Bluetooth as usual) and not in the music collection.
# sound.nostop: the player does not stop the stock music-collection player first (not needed on that input).
# The iPod-in-the-snap-in trial (2026-11-14 .. 11-23, $P/ipod) is removed: its stand-in driver is no longer installed
# and accessory_window keeps the stock iPod driver path blocked as before.
rm -f $R/sound.nostop /fs/ram3/aatool/stub
if test -e $P/sound.nostop; then touch $R/sound.nostop; fi
if test -e $P/sound.args; then echo "sound on `sed 1q $P/sound.args`"; fi
# Android Auto title / artist / length / cover in the phone's Bluetooth audio entry (2026-11-23, nbt_bt_inject in front
# of the stock Bluetooth audio driver while the phone is connected by Bluetooth). Off: touch $P/btinject.off
slay -f -Q nbt_bt_inject 2>/dev/null
if test -z "$IAP" -a -x $P/nbt_bt_inject -a -f $P/bt-inject.sh -a ! -e $P/btinject.off; then
  cp $P/nbt_bt_inject $R/nbt_bt_inject && chmod 700 $R/nbt_bt_inject
  BTINJECT=1
fi
cp $P/cert.pem $P/key.pem $P/ca.pem $R/ && chmod 600 $R/*.pem
cp /opt/mm/bin/NmeCmdLine /opt/mm/lib/cinemo/cinemo_classes.xml /opt/mm/lib/cinemo/cinemo_links.xml $R/
chmod 700 $R/NmeCmdLine
touch $R/hw.mode
# optional sharper picture: phone sends 1280x720 (touch $P/res720 to enable, rm to go back to 800x480)
rm -f $R/res720
if test -e $P/res720; then touch $R/res720; echo 'res720 on'; fi
# Default: Android Auto sound on main source f6. aa-audio selects the alternative browser route.
# bt-audio selects Bluetooth.
rm -f $R/aa-audio $R/audioconn $R/bt-audio $R/media-jack $R/prompts-off
if test -f $P/audioconn; then cp $P/audioconn $R/audioconn && chmod 700 $R/audioconn; fi
if test -e $P/aa-audio; then cp $P/aa-audio $R/aa-audio; fi
if test -e $P/prompts-off; then touch $R/prompts-off; fi
if test -e $P/bt-audio; then touch $R/bt-audio; fi
echo 'audio: mode selected by native_service'
rm -f $R/wal.args $R/shadow.path
# No gate (user 2026-11-12): the phone is taken at once, the session runs in the background and the picture stays hidden
# (/fs/ram3/nbt-aa-hidden) until the Android Auto page is opened. The old behaviour (phone only after the page was opened
# once): touch $P/gate-on
rm -f $R/gate.mode
if test -e $P/gate-on; then touch $R/gate.mode; echo 'gate on'; fi
# Decoder mode (2026-11-18): nbt_decoder (FFmpeg decoder, the car's video path, src/android_auto/decoder), used whenever
# it is installed, at 60 fps. touch $P/decoder.off = old picture path (Cinemo), touch $P/decoder.30fps = ask the phone for
# 30 fps, $P/decoder.args = extra arguments, $P/decoder.stale = ms without a picture before its window hides (default
# 5000). In $R, decoder.mode and decoder.60fps tell native_service and nbt_knob.
# A running nbt_decoder (decoder.pid, native_service) outlives service restarts (2026-11-24: its car stream works once per
# boot): its program file stays, a new one in the package runs after a reboot.
rm -f $R/decoder.mode $R/decoder.60fps $R/decoder.args $R/decoder.stale $R/decoder.delay $R/decoder.720
test -e $R/decoder.pid || rm -f $R/nbt_decoder
rm -f $R/decoder.hw $R/decoder.hwfail
if test -f $P/nbt_decoder -a ! -e $P/decoder.off; then
  test -e $R/decoder.pid || { cp $P/nbt_decoder $R/nbt_decoder && chmod 700 $R/nbt_decoder; }
  test -x $R/nbt_decoder && touch $R/decoder.mode
  test -e $P/decoder.30fps || touch $R/decoder.60fps
  test -f $P/decoder.args && cp $P/decoder.args $R/decoder.args
  test -f $P/decoder.stale && cp $P/decoder.stale $R/decoder.stale
  test -e $P/decoder.800 || touch $R/decoder.720       # full screen 1280x720, top 480 rows 1:1 (default; touch $P/decoder.800 = 800x480 stretched)
  test -e $P/decoder.hw && touch $R/decoder.hw         # the car's hardware H.264 decoder (test)
  test -f $P/decoder.delay && cp $P/decoder.delay $R/decoder.delay   # seconds after the end of iDrive's start-up at boot (default 2)
  echo "video: nbt_decoder (`test -e $R/decoder.60fps && echo 60 || echo 30` fps)"
fi
# CarPlay mode (2026-11-23, docs/CARPLAY.md): with nbt_carplay installed, an iPhone gets CarPlay through the same
# decoder and window (decoder mode only). touch $P/carplay.off = Apple devices left alone, as before.
rm -f $R/nbt_carplay $R/carplay.args
if test -f $P/nbt_carplay -a ! -e $P/carplay.off -a -e $R/decoder.mode; then
  cp $P/nbt_carplay $R/nbt_carplay && chmod 700 $R/nbt_carplay && echo "CarPlay: nbt_carplay"
  test -f $P/carplay.args && cp $P/carplay.args $R/carplay.args
fi
DPI=140
if test -f $P/vid.dpi; then DPI=`sed 1q $P/vid.dpi`; fi
# picture mode (car-tested 2026-11-08), one flag file in $P, none = classic 800x300 stretched to the whole display:
#   anamorph   whole 800x480 canvas, phone told pixels are 1.6x wide, stretched to 1280 horizontally only
#   center800  whole 800x480 canvas 1:1 in the middle, black bars left/right
#   split800   whole 800x480 canvas 1:1 at the left edge, iDrive split screen visible on the right
# These modes use the full 800x480 canvas: DPI 150 by default (the 800x300 DPI of 100 would make everything tiny),
# own value in $P/mode.dpi.
# Default without any flag: anamorph ("Breitbild" in the Android Auto page, which writes split800 or anamorph);
# $P/classic restores the old 800x300 picture.
rm -f $R/center800 $R/anamorph $R/split800
MODE=anamorph
for m in split800 center800 anamorph classic; do
  if test -e $P/$m; then MODE=$m; break; fi
done
if test $MODE != classic; then
  touch $R/$MODE; DPI=150                    # 140 -> 150 (user 2026-11-09: everything a bit bigger)
  if test -f $P/mode.dpi; then DPI=`sed 1q $P/mode.dpi`; fi
fi
echo "picture mode $MODE, dpi $DPI"
cd $R
NBT_VID_DPI=$DPI NBT_VID_INSETS=0,180,0,0 LD_LIBRARY_PATH=/opt/mm/lib:/opt/mm/lib/cinemo:/lib:/usr/lib ./native_service </dev/null >/dev/null 2>&1 &
echo "native_service started pid=$!"
if test -n "$BTINJECT"; then (sh $P/bt-inject.sh </dev/null >/dev/null 2>&1 &); echo 'bluetooth entry injection on'; fi
if test -n "$IAP"; then (sh $P/iap.sh </dev/null >/dev/null 2>&1 &); echo 'ipod over bluetooth started'; fi

# Android Auto turn-by-turn in the instrument cluster (arrow, distance, street, road shield, lanes; nbt_cluster draws only
# while the phone guides and yields to the iDrive navigation). Disable: touch $P/cluster-off
if test -f $P/nbt_cluster -a ! -e $P/cluster-off; then
  # stop a running copy first: a running binary cannot be overwritten (car 2026-11-10: "cp: Resource busy")
  slay nbt_cluster 2>/dev/null
  sleep 1
  cp $P/nbt_cluster $R/nbt_cluster && chmod 700 $R/nbt_cluster
  (cd $R; LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib ./nbt_cluster </dev/null > /fs/ram3/nbt-cluster.log 2>&1 &)
  echo 'cluster guidance started'
fi

# Diagnostic logs on PERSISTENT storage (car 2026-11-07: after an Android Auto drop-out SSH only worked again after a
# restart, and the RAM logs were gone). Written only when the public state changes (connecting, running, draining, ...),
# so the flash sees a few small writes per session. The previous boot's set is kept as logs.prev.
# Rotated once per head-unit BOOT, not per service start (boot.sh also runs on every service restart: that used to
# throw away the logs of the drive that needed the restart). /fs/ram3 is empty after a boot, so a marker there tells
# a new boot from a restart. The last 15 boots are kept in history/boot-<n> (logs.prev = the previous boot, as before);
# scripts/nbt_pull_logs.py on the Mac fetches all of it.
L=$P/logs
H=$P/history
# on by default since 2026-11-25 (user: head-unit freezes outside Android Auto, logs gone after the restart);
# touch $P/no-log-history to switch both off
if test ! -e $P/no-log-history; then touch $P/extended-log-history $P/incident-logging; fi
if test -e "$P/extended-log-history" && test ! -e /fs/ram3/nbt-aa-booted; then
  N=`cat $P/boot-count 2>/dev/null`
  case "$N" in ''|*[!0-9]*) N=0 ;; esac
  N=$((N+1)); echo $N > $P/boot-count
  rm -r $L.prev 2>/dev/null
  if test -d $L; then
    mkdir -p $H
    OLD=`cat $L/boot-number 2>/dev/null`
    case "$OLD" in ''|*[!0-9]*) OLD=$((N-1)) ;; esac
    cp -r $L $H/boot-$OLD 2>/dev/null
    mv $L $L.prev
  fi
  n=0
  for d in `ls -t -d $H/boot-* 2>/dev/null`; do n=$((n+1)); if test $n -gt 15; then rm -r $d; fi; done
  # and at most ~20 MB in all (the flash is shared with iDrive): drop the oldest boots until it fits
  while test `du -sk $H 2>/dev/null | sed 's/[^0-9].*//'` -gt 20000 2>/dev/null; do
    o=`ls -t -d $H/boot-* 2>/dev/null | tail -1`; test -n "$o" || break; rm -r $o
  done
  mkdir -p $L
  echo $N > $L/boot-number
  echo $N > /fs/ram3/nbt-aa-booted
elif test ! -e "$P/extended-log-history"; then
  rm -r $L.prev 2>/dev/null
  if test -d $L; then mv $L $L.prev; fi
fi
mkdir -p $L
# MOST trace of the cluster graphics terminal (FBlock 0x82), ON by default so every drive leaves a capture; the 82 filter
# keeps it small (~300 lines/min). Opt out with $P/no-trace-most. One per head-unit boot (boot.sh reruns on restarts).
if test ! -e $P/no-trace-most -a -x $R/nbt_knob -a ! -e /fs/ram3/nbt-aa-most-trace; then
  touch /fs/ram3/nbt-aa-most-trace
  (cd $R; LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib ./nbt_knob --trace --filter 82 --seconds 3600 --fifo /fs/ram3/nbt-trace-dummy.fifo > $L/most-82.txt 2>&1 &)
  echo 'most trace started (82, auto)'
fi
# optional read-only observer for the cluster investigation (touch $P/trace-cluster; writes $L/cluster-trace.txt)
if test -e $P/trace-cluster -a -f $P/cluster-trace.sh; then
  sh $P/cluster-trace.sh 3600 </dev/null >/dev/null 2>&1 &
  echo "cluster trace started pid=$!"
fi
# One watcher per head-unit boot (boot.sh runs again on every service restart), for the whole boot: also after Android
# Auto stops, so a freeze outside it still leaves logs. On a state change and once a minute it copies the RAM logs.
if test ! -e /fs/ram3/nbt-aa-logwatch; then
touch /fs/ram3/nbt-aa-logwatch
(
  last=''
  tick=0
  while true; do
    s=`cat /fs/ram3/nbt-aa-state 2>/dev/null | tr '\n' ' '`
    tick=$((tick+1))
    if test "$s" != "$last" -o $tick -ge 12; then
      if test "$s" != "$last"; then
        echo "`date '+%Y-%m-%d %H:%M:%S'` $s" >> $L/states.txt
        # the USB side of a session's start or end, to tell a bad cable from a reset device (JayJay3071, 2026-11-25)
        { date +%T; sloginfo 2>/dev/null | grep -e EHCI -e OHCI -e CLASS_ -e 'Removal Callback' -e 'ipod audio' | tail -40; } >> $L/usb-events.txt
        tail -400 $L/usb-events.txt > /fs/ram3/nbt-aa-cap.tmp && cp /fs/ram3/nbt-aa-cap.tmp $L/usb-events.txt; rm -f /fs/ram3/nbt-aa-cap.tmp
      fi
      last="$s"
      tick=0
      cp /fs/ram3/nbt-aa-plugin.log /fs/ram3/nbt-aa-boot.log /fs/ram3/nbt-carpanel.log /fs/ram3/nbt-dtc.txt /fs/ram3/nbt-car-sensors.log $R/sound.log $L/ 2>/dev/null
      for k in capture decoder hwvideo nbt_decoder; do
        f=`ls -t $R/$k-*.log 2>/dev/null | sed 1q`
        if test -n "$f"; then cp $f $L/$k-last.log; fi
      done
      # Every session log of this run without the per-packet lines, each in its own file and only when it has changed
      # (2026-11-12: only the newest log was kept, so the short failed sessions after a long drive overwrote the drive).
      for f in `ls $R/capture-*.log 2>/dev/null`; do
        grep -v -e 'Frame RX' -e ' Data: ' -e 'Streaming Media' -e 'TLS record' -e 'audio media' $f | tail -5000 > /fs/ram3/nbt-aa-cap.tmp
        b=${f##*/}
        cmp -s /fs/ram3/nbt-aa-cap.tmp $L/$b || cp /fs/ram3/nbt-aa-cap.tmp $L/$b
      done
      rm -f /fs/ram3/nbt-aa-cap.tmp
      # fifo_http: connections, stalls of the player, why the chain ended
      cmp -s $R/http.log $L/http.log || cp $R/http.log $L/ 2>/dev/null
      # fill level of the player's queue once a minute (delay and restarts show here first)
      q=`sloginfo 2>/dev/null | grep 'NmeGraph video' | tail -1`
      if test -n "$q"; then echo "`date +%T` $q" >> $L/nme-queue.txt; fi
      tail -300 $R/knob.log > $L/knob-tail.log 2>/dev/null
      # decoder picture path: what nbt_decoder logged last (statistics every 5 s) and what the service did with it
      for f in `ls $R/carplay-*.log 2>/dev/null`; do tail -400 $f > $L/${f##*/}; done
      if test -e $R/nbt_decoder.log; then
        tail -200 $R/nbt_decoder.log > $L/nbt_decoder-tail.log
        cp $R/decoder.notes $L/ 2>/dev/null
      fi
      # steering wheel keys seen by nbt_knob (to find the skip keys)
      grep -e '^.Wheel' $R/knob.log 2>/dev/null | tail -200 > /fs/ram3/nbt-aa-cap.tmp
      cmp -s /fs/ram3/nbt-aa-cap.tmp $L/wheel.txt || cp /fs/ram3/nbt-aa-cap.tmp $L/wheel.txt
      rm -f /fs/ram3/nbt-aa-cap.tmp
      tail -100 /fs/ram3/nbt-cluster.log > $L/cluster-tail.log 2>/dev/null
      sloginfo 2>/dev/null | tail -400 > $L/slog-tail.txt
      { date; pidin -f anJ 2>/dev/null; } > $L/processes.txt
    fi
    # iDrive (HmiMain3D) restarted without a head-unit boot: the HMI plugin leaves this flag (aa_entry_plugin.cpp)
    if test -e "$P/incident-logging" && test -e /fs/ram3/nbt-aa-hmi-restart; then
      rm -f /fs/ram3/nbt-aa-hmi-restart
      sh $P/incident.sh hmi-restart 0 "iDrive (HMI) restarted while the head unit kept running" </dev/null >/dev/null 2>&1 &
    fi
    sleep 5
  done
) </dev/null >/dev/null 2>&1 &
fi

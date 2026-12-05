#!/bin/sh
# HUD handler experiments on the cluster terminal 0101 82/00. Run from the "Handler test" button, or by hand.
# Edit this live over SSH (it lives at $R/handler-test.sh). "nbt_knob --once" sends then exits (own client, does not
# disturb the running controller). Replies (op D = ok, 09 = error) land in logs/most-82.txt (the auto MOST trace).
# --send dst,fblock,inst,fkt,op,tx,varTag,varVal,tag[,hex]   (op 6 = StartResultAck, tx 4, tag 47)
R=/var/opt/hmi/data/rw/NbtAndroidAutoRT
cd "$R" || exit 1
export LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib

echo "== distance test: street->0C, number 10->11 (simple HUD number field). Does the HUD show '10 miles' with the street?"
./nbt_knob --once --seconds 8 --filter 82 --fifo /fs/ram3/nbt-ht.fifo \
  --send 0101,82,00,205,6,4,1,0,47,000101 \
  --send 0101,82,00,204,6,4,1,0,47,000c01 --send 0101,82,00,210,6,4,1,0,47,000c0154657374537400 \
  --send 0101,82,00,204,6,4,1,0,47,001101 --send 0101,82,00,210,6,4,1,0,47,001101313000 \
  2>&1
echo "== handler-test done"

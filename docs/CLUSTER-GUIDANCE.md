# Turn-by-turn in the instrument cluster and the head-up display

What the phone's navigation shows outside the main screen, per display, as of release 2026.12.14.44. The research
behind the 6WB is in [CLUSTER-HUDTERMINAL.md](CLUSTER-HUDTERMINAL.md) (German); the cluster's lists (calls, tracks) are
in [CLUSTER-LISTS.md](CLUSTER-LISTS.md).

## What each display shows

| Display | Shows | How to get it | Driven in |
|---|---|---|---|
| **6WB** cluster (the whole cluster is one display) | Arrow or roundabout with its exits, street, distance, a bar that counts down the last 300 m, the lane row, the road number as a sign (A blue, B yellow) | On by itself | F10, F07 |
| **6WA** cluster (a display between the dials) | Arrow or roundabout, distance and unit. The 6WA has no place for a street, lanes or a bar | On by itself | F10, F31 |
| **Head-up display with a 6WA**, F10 / F31 | The arrow. With iDrive's "HUD navigation" setting on it is in the HUD, off in the cluster, like BMW's own navigation | `hud-6wa` (below) | F31, F10 |
| **Head-up display with a 6WA**, F15 / F11 | Only every second arrow, no texts: this HUD takes the arrow from other buffers | Not in a release yet: [#10](https://github.com/valinet/nbt-aacp/pull/10) is being tested | - |
| **Head-up display with a 6WB** | Nothing yet | - | - |
| **M cluster with a head-up display**, F10 M5 (the M cluster shows no guidance itself) | Arrow, street, distance with its unit, the bar, all in the HUD | `cluster-m-hud` (below) | F10 M5, in an earlier fork (biofotis); this version not yet |
| **i8** cluster | As the 6WB. Road signs only when the cluster tells the size of their area, and scaled to it | On by itself (`cluster-6wb` if the log says 6WA) | i8, in an earlier fork |

Being tested, not in a release: distance, unit and street in the 6WA's HUD
([#53](https://github.com/valinet/nbt-aacp/pull/53)).

The arrows were redrawn in 2026.12.13.43 and the distance bar changed in 2026.12.14.44. Both were checked on a PC
against every maneuver type and roundabout angle, and have not been driven yet: if an arrow looks wrong in your car, a
photo and what the phone showed is all we need.

## Which apps send turns

| Phone | Sends turns | Does not |
|---|---|---|
| iPhone (CarPlay) | Apple Maps, Google Maps | Waze |
| Android (Android Auto) | Google Maps | |

The phone sends the maneuver, its distance and the street, nothing else. There is no speed limit in it, so the
cluster's speed limit display cannot be fed from the phone.

## When it shows and when it steps aside

- It shows while the phone guides, and goes when the route ends, the phone is unplugged or the phone sends nothing new
  for 15 s.
- While iDrive's own navigation guides, it draws into the same places. The plug-in sees that and leaves the cluster to
  iDrive for the next 20 s, again and again while iDrive draws.
- A Check Control message can take over the head-up display for a few seconds. Afterwards the arrow comes back with
  the next maneuver.

## 6WA or 6WB: how the plug-in tells

At each start `nbt_cluster` asks the cluster two questions (`src/android_auto/knob/cluster_detect.hpp`) and writes the
result to `/fs/ram3/nbt-cluster.log`:

```
[cluster] detected 6WA (FktIDs=1 C01=1 C04(17)=0, its op 15, after 3027 ms)
```

A 6WA answers the question about the 6WB's navigation area with an error (after up to 3.3 s); a 6WB answers with the
area's size, or not at all. If the line is wrong for your car, decide it yourself.

## Options

Files in `/var/opt/hmi/data/rw/NbtAndroidAutoRT/`, read at the start of the service. Create one over SSH with `touch`,
remove it with `rm`, then restart the head unit.

| File | Effect |
|---|---|
| `cluster-6wa` | The cluster is a 6WA, don't ask |
| `cluster-6wb` | The cluster is a 6WB, don't ask |
| `cluster-off` | No turn-by-turn in the cluster or the HUD (the cluster's call and track lists stay) |
| `cluster-f15-hud` | F15 with a head-up display: the HUD's layout of that car (arrow, distance, bar, street) |
| `cluster-m-hud` | M cluster with a head-up display (F10 M5): the HUD's handles are found at each start (below) |
| `hud-wake-off` | With `cluster-m-hud`: never start the short wake route |
| `hud-wake-fixed` | With `cluster-m-hud`: the wake route goes to the saved destination as it is, not next to the car |
| `cluster.noeta` | No arrival time and distance to the destination in the cluster's on-board computer |
| `hud-6wa` | 6WA with a head-up display: the arrow is also drawn into the HUD. One line `0.63,60,51` in the file (scale, centre x, centre y) sizes and moves it; empty means those values |

## M cluster with a head-up display

An M cluster (F10 M5) shows no guidance itself: what is drawn on the cluster's drawing terminal appears in the
windscreen HUD instead. Its handles are not fixed: they exist only once an iDrive route ran in that cluster power cycle,
and they differ per boot (picture pair 04/05 or 06/07, text fields from 0C, bar 13). So `nbt_cluster --m-hud`:

- takes them from iDrive's own drawing when an iDrive route runs, else from the last start (`hud.layout` in the package
  folder, checked first), else from the first text field that answers. The texts sit at fixed places above the
  picture: street +8, distance +9, unit +12, bar +15;
- when there are none yet, starts a short iDrive route itself (the **wake route**) and stops it again once they are
  there (about 2 s on the car). It uses the start message of the last route the driver started in iDrive, saved in
  `hud-wake.hex` in the package folder, with the destination moved to about 1 km north of the car. That file holds that
  route's destination, never leaves the car (not in the diagnostic logs) and goes with an uninstall. Until a route
  was started in iDrive once there is nothing to send: the HUD then works once an iDrive route has run;
- looks again every 20 s, and tries the wake route at most every 10 min, only while a phone session runs (the head unit
  stayed awake with the car off when it kept asking);
- draws like iDrive: into the hidden picture of the pair, swaps them, then `205 [panel][01]`, without which the arrow
  stays invisible;
- puts the distance and its unit together into the unit field, which shows about 5 characters ("77 yd"; "4.6 mi" stayed
  empty, so it becomes "4.6mi", then "4mi", then the number alone), rounds m / ft / yd as the phone's screen does, and
  keeps a step's last distance while the phone sends none. The street gets about 24 characters, cut at " / ".

`CreateInstance` (fkt 200) is no way around the wake route: a picture under the factory panel 01 draws, but a frame of
our own cannot be drawn on and its text fields are refused, so the factory panel has to exist first.

## Reporting a problem

Say which cluster and HUD the car has, the phone and the app, and attach a photo plus the zip from **Save diagnostic
logs** in the installer, taken while the route is still running.

## For developers

All of it is the cluster's own drawing terminal on MOST: device 0x0101, FBlock 0x82, instance 00
(`src/android_auto/knob/nbt_cluster.cpp`). The shapes are one design for every display, fitted into each display's box
(`cluster_arrows.hpp`, host test `test_cluster_arrows_host.cpp`).

| Display | Arrow | Texts | Other |
|---|---|---|---|
| 6WB | Plane 0x1F, outline, box x 50..182, y 8..148 | Street 0x1A, distance 0x1B, unit 0x1C | Area 0x17, bar 0x35 (fkt 227, 255 = full), lanes 0x23, road sign 0x18 / 0x19 |
| 6WA | Buffers 0x05 / 0x06 swapped with fkt 20E, filled, box x 48..124, y 37..107 | Distance 0x03, unit 0x04 | Area 0x01 |
| 6WA HUD, F10 / F31 | Buffers 0x07 / 0x08, the 6WA arrow scaled 0.63 around 60,51 | Street 0x0C (21 characters), distance 0x10, unit 0x0D (#53) | Area 0x01 gates the HUD too |
| 6WA HUD, F15 / F11 | Buffers 0x04 / 0x05, filled polygons only | Street 0x0C, distance 0x10, unit 0x0D, in UTF-16 | Bar 0x13 (#10; reports in discussions 55 and 56) |
| M cluster HUD, F10 M5 | Picture pair P / P+1 per boot (04/05, 06/07), swapped with 20E, then 205 [01][01]; outlines, line width 4, 0.63 of the picture | Street P+8, distance P+9 (left empty: digits only), distance and unit P+12 | Panel 0x01, bar P+15; layout, texts and wake route in `cluster_hud.hpp`, host test `test_cluster_hud_host.cpp` |

The F15 / F11 row is from two owners' reports and one owner's test of #10, not from a release. The M cluster row is from
an earlier fork, driven on an F10 M5 from 2026-11-25 to 2026-12-05. On the 6WB, `nbt_cluster` asks the road sign area's
size at its start: an i8 gave none, and a picture sent anyway came out as coloured noise over the arrow, so then there
are no road sign pictures; a size other than 305 x 44 gets the picture scaled to it.

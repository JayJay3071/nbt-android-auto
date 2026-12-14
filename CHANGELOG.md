# Changelog

Versions are named after the build date of the installer payload. Since 2026-12-07 the package version is the
GitHub build's name (`2026.12.07.17-b345a1ff`: UTC date, run number, commit) with `+CLEAN` or `+DIRTY`; iDrive's
Settings > About shows it for each slot.

## 2026.12.14 (pre-release)

Merged: Valentin Radu's tree up to his release 2026.12.14.48 (commit `be19f03`; his repository is now
[valinet/nbt-aacp](https://github.com/valinet/nbt-aacp)). From his tree, among others
([docs/FORK-CHANGES.md](docs/FORK-CHANGES.md)):

- **Slots:** the head unit keeps two complete versions, slot A and slot B; iDrive loads a small loader that loads the
  plugin of a slot. A newly installed version has to run 2 minutes once (a red countdown shows it); after that, short
  starts of the head unit no longer count against it (#130). A USB stick with `disable_aacp.txt` switches everything
  off.
- **Menu entry:** under Multimedia; a long BACK opens the page too, and it opens by itself when a phone connects.
- **Android Auto and CarPlay in one start of the head unit:** the hardware decoder is set up again in place, without
  a reboot.
- **Log:** the iPhone's power update (`ae01`) is logged when it changes, for the sessions where the iPhone leaves USB
  right after authentication (JayJay #157). No change in behaviour.
- **Coming back to the phone's picture after more than 5 s** (from a menu, the radio, the camera): the picture is there
  at once. Before, iDrive's page underneath showed for up to a second until the phone's next picture came, and a
  return after a little under 5 s could show the picture, take it away and show it again. nbt_decoder counted the time
  the page was away as "the phone sends no picture" (`nbt_picture_stale.h`). Seen 29 times in the logs of 11 cars.
  Host-tested (`src/android_auto/decoder/test_picture_stale_host.c`, with two timelines from a car's log); not driven yet.
- **Distance bar in the 6WB is a countdown now:** it appears full 300 m before the maneuver and is empty at it. Further
  out there is no bar, only the number. Before, it ran over the last kilometre: a fifth full at 200 m and all but empty
  for the whole approach, which told the driver nothing. Host-tested (`test_cluster_arrows_host.cpp`); not driven yet.
- **Cluster and HUD arrows redrawn (6WB, 6WA, 6WA HUD):** every maneuver arrow is now laid out in one design
  (`src/android_auto/knob/cluster_arrows.hpp`) and fitted into its display's box, so none leaves it. Seen in an F10 6WB
  before: a roundabout exit straight ahead lost its arrow head at the top edge and looked like a fork; an exit back
  towards the car lay on the way in; sharp turns ran out at the bottom; a right turn ended on the distance bar. The
  6WB's plane turned out to be drawn nearly flat (measured on photos), so the roundabout ring is a circle now, not an
  egg, and arrows are centred in the navigation area. On the 6WA the sharp turns no longer fold into a blob and the
  roundabout ring has the arrows' weight. A new lane row no longer clears and redraws the arrow. Host-tested
  (`src/android_auto/knob/test_cluster_arrows_host.cpp`: every maneuver number and roundabout angle stays in its box)
  and drawn on a PC simulator of both clusters; not driven yet.
- **Log:** `acp: certificate 908 bytes, check xxxxxxxx` gives the car's CarPlay certificate a fingerprint. It is the
  same on every start of one car; a different value on a connect that failed once ("the iPhone is checking the car",
  then a second try) would show that the certificate was read wrongly. No change in behaviour.
- **Radio panel skip buttons:** |<< and >>| on the radio panel skip the phone's track while CarPlay or Android Auto
  plays on our source (not during a call; on iDrive's own sources they stay iDrive's). They send FBlock 15/0C fkt C07:
  02 next, 01 previous, 00 released, found in Shadow-Ulli's logs (discussions 40 / 48). Host-tested
  (`src/android_auto/knob/test_panel_keys_host.cpp`); car-tested in two cars (2026-12-13, discussions 40 and 48).
- **CarPlay calls without Bluetooth: the caller is heard on incoming calls.** After the ringtone, the car takes about
  0.6 s to take the ring's connection (093) down. The call's hands-free path was started inside that time, and the
  car's `natp` then timed out on the speaker output and kept the call silent until hang-up ("AUDIO IS NOT AUDIBLE until
  next audio close" in the system log); the driver was still heard. Now the call path waits until 093 has left the
  car's source table (+300 ms, at most 2 s). Outgoing calls are unchanged. Seen on an F30 with NBT_B13322A
  (discussion 45); host-tested (`src/android_auto/knob/test_call_after_ring_host.cpp`); car-tested (2026-12-13, discussion 48).
- **6WA detection:** a 6WA that answers the start-up question (C04 on area 0x17) with an ErrorAck (op 9) is now taken
  for a 6WA, like the ones that answer with an Error (op F). An F10 6WA + HUD answered op 9 and was detected as a 6WB
  (discussion 38).
- **Service restart after a crash:** a `native_service` that was killed or crashed left its `service.lock`, and no
  service started again until the head unit rebooted. The lock now holds its pid; `nbt-aa-boot.sh` removes a lock
  whose pid is gone, after stopping the programs that service left running (not `nbt_decoder`). Tested in the NBT
  emulator, before and after.
- **Audio source (Advanced, after a reboot):** F3 (Online Entertainment, the default) or F6, the source used until
  2026-12-06 (io-amp `input_stereo_1`, 48 kHz stereo, as in 2026.12.04). For cars that play no sound on F3: try F6
  without another build. With F6, Multimedia's Online Entertainment row stays BMW's own (its source is F3), and
  choosing the source in iDrive does not open the phone's picture. Package file `audio-source` (`f6`), read by
  `native_service` at its start. By Snaggly; car-tested on their F30 with NBT_B13322A, which plays nothing on F3
  (discussion 14).
- **Sound quality:** a polyphase sample-rate converter (`src/carplay/hq_resample.h`, SSE on the NBT) replaces the
  straight line in CarPlay and Android Auto: flat to 20 kHz, aliasing about 100 dB down. CarPlay music is asked for at
  44.1 kHz on F3, so at 0 dB gain it reaches the amplifier bit for bit; the limiter's crossover no longer runs at
  0 dB. Less CPU than before for music at 0 dB. Car-tested on an F10 (2026-12-13): music, prompts, calls, all volumes.
- **Parking assistant:** the picture goes as soon as iDrive opens the park display, not only once the car reports R
  (the display can come first; with the picture still drawn the camera started under it, and once the car showed
  "park systems unavailable"). And after R, N, P without the car's "off", our page coming back ends it: before, the
  picture stayed frozen and the controller did nothing until the engine was switched off (F10, 2026-12-13).
  Host-tested (`src/idrive/test_pdc_state_host.cpp`).
- **Cluster street names:** the 6WB shows its one-byte text as Latin-1, not ISO-8859-15 (car 2026-12-13: "Lukšio"
  showed as "Luk¨io", "Žukausko" as "´ukausko"), so names with Š š Ž ž Œ œ € now go in UTF-16 like other non-Latin-1
  names.

- **The car goes to sleep again:** the plugin shuts down cleanly when iDrive ends it, and `nbt_knob` no longer asks
  over MOST while nothing is connected (`8b619f4`). Before, some cars stayed awake after locking (#51; confirmed there
  on an F34).
- **Trip computer widget:** a value the cluster does not have shows as `--`, not as 65533 km or 409.3 l (`391197c`,
  #146).
- **CarPlay over USB:** an iPhone that comes back on USB no longer ends the session's handlers, which made every
  further try fail until a restart (`b1e268c`); a short pause after the mode switch when the iPhone came back more
  than once (`5893bca`); a stack overflow in the pairing check fixed (`ce8024d`).
- **6WA detection waits for the cluster's answer:** it can take 3.3 s (`314a2ce`, #104); before, such a 6WA was taken
  for a 6WB and showed nothing.
- **Street names in other scripts:** names the cluster's one-byte text cannot show (Chinese, Korean, Romanian ș and ț
  and others) go to the 6WB in UTF-16 (`343b96a`; #11, #71, #54).

- **Installer:** every command is checked before it is sent: nothing outside the two installed folders, no `.` / `..`,
  no wildcards; `--dry-run` prints what would change without changing it. The slot cleanup no longer takes `.` and `..`
  for files (it removed the slot it had just written). What the code can change on the car: docs/CAR-SAFETY.md.
- **Logging (Advanced):** "Enable persistent logging" (off by default, after a reboot) keeps the session logs on the
  head unit's storage, up to 20 MB, so they survive a crash or a restart; the page shows the sessions logged, the
  space they take and the storage's size. Every log now starts with the version that wrote it, and CarPlay's logs are
  copied to storage like Android Auto's. Advanced: Logging is the last row before the checkboxes. Not car-tested yet.
- **Reboot:** talks to the head unit's own diagnostic server; no gateway address to store or search for any more
  (the installer's Gateway field and Search button are gone). Not car-tested yet.

Of this project:

- **Restart guard:** a start of the head unit counts only once a phone is there (car logs 2026-12-10: short wakes of
  the head unit counted as well), and nothing is switched off for good any more.
- **Installer:** "Credits / licenses" again, and the guard's files in the diagnostic logs. It no longer refuses to
  write over a package of 2026.11.28 or older.
- **The on-board computer in the cluster shows the phone's arrival time and distance to the destination.** While the
  phone guides, nbt_cluster sends the cluster the two messages iDrive's own navigation sends (found in a car trace of
  2026-12-14; test values appeared in the cluster of an F07 with 6WB). Android Auto: the values the phone reports
  (reading them comes from SungHyun Kim's pull request 138; not car-tested). CarPlay: the iPhone's route guidance
  values (car-tested 2026-12-14, F07 with 6WB). The file `cluster.noeta` in the settings folder switches it off.
- **About page:** a line with this repository, under Valentin Radu's copyright and link, which stay as they are.
- **Advanced: "Charge iPhone with 500 mA instead of 1 A"** (off by default, from the next connection on). CarPlay
  over USB tells the iPhone how much current it may draw; on some iPhones the connection drops right after that
  message and comes back again and again (#157, #162). Whether the current is the cause is not proven (idea and test
  build: ghreyy59); with the checkbox it can be tried without another build.
- Kept on top of his tree: the call list on a turn of the roller. (The radio panel's skip keys, first in
  2026.12.08, are in his tree now.)

From pull requests that are not in Valentin's tree yet:

- **6WA head-up display: distance, unit and street next to the arrow**, with the file `hud-6wa` (fskop123-lab,
  [valinet/nbt-aacp PR 53](https://github.com/valinet/nbt-aacp/pull/53)). Not driven yet.
- **F15 head-up display layout**, with the file `cluster-f15-hud` (SFGtoha,
  [valinet/nbt-aacp PR 10](https://github.com/valinet/nbt-aacp/pull/10), in ghreyy59's port). Tried on one F15.
- **Less idle work:** `nbt_knob` reads its state and flag files far less often, and the call audio feeder sleeps
  longer when there is no call (ghreyy59, [valinet/nbt-aacp PR 25](https://github.com/valinet/nbt-aacp/pull/25)).
  Its author ran it in the emulator only.
- The wireless test expects StartListUpdates after the control start (M.Servan YILDIZ, #119; a test script, not in
  the package).

## 2026.12.08 (pre-release)

**New base: Valentin Radu's fork.** From this version on the package is built from the tree of
[valinet/nbt-android-auto](https://github.com/valinet/nbt-android-auto) (commit `fbab094` of 2026-12-04, his release
2026.12.04.13), merged into this repository with his commits and their authorship. Almost everything in this version
is his work. On top of it come this project's parts listed below. The programs were built from this repository; those
without changes of this project are identical to the ones of his release.

Used in the developer's car (BMW F07, 2014) with CarPlay and Android Auto on 7 and 8 December 2026, installed there
as a test package on top of his release. Not tested by this project: the wireless paths, and the installer of this
release on a car (it was run against a test folder in a QNX VM). `nbt_cluster` was built again for
this release with the fork's newer DSI client code; that exact file has not run in a car yet.

**Coming from 2026.11.28 or older: click *Uninstall* first, restart, then install.** The installer refuses to write
on top of the earlier package and says so.

From Valentin's fork (his descriptions: [docs/FORK-CHANGES.md](docs/FORK-CHANGES.md), [docs/CARPLAY.md](docs/CARPLAY.md),
[docs/DECODER.md](docs/DECODER.md), [docs/CLUSTER-LISTS.md](docs/CLUSTER-LISTS.md)):

- **Sound over USB as the car's own audio source**, for CarPlay and Android Auto, without Bluetooth. Playback on the
  phone switches the car to it; another source pauses the phone. Navigation prompts and the voice assistant's answers
  play over the radio or any other source, which carries on afterwards.
- **CarPlay calls through the car** without the iPhone being paired by Bluetooth, with the car's microphones. The
  PHONE key shows recent calls and favourites in the instrument cluster, a call shows there with *Hang up*.
  "Maintain Bluetooth" in the page's settings keeps calls on Bluetooth as before.
- **Siri and Google Assistant** with a long press of the steering wheel's voice button, through the car's microphones.
- **Steering wheel:** the roller shows the track in the instrument cluster and skips, a push pauses.
- **Menu entry and pages:** the entry is now *ConnectedDrive → CarPlay / Android Auto*. The page shows the picture or
  the connection status; OPTION has start at boot, picture mode (full screen 1280×480 or 800×480 next to iDrive's
  split screen), decoder (CPU or the car's hardware decoder), the widget's size, *Restart service* and
  *Restart system*.
- **Trip computer widget** over the picture; long NAV switches its pages or hides it.
- **Wireless CarPlay** through a bridge board on the USB port ([docs/WIRELESS-BRIDGE.md](docs/WIRELESS-BRIDGE.md)) and
  **wireless Android Auto** through an adapter ([docs/WIRELESS.md](docs/WIRELESS.md)).
- **Parking assistant:** the phone's screen steps aside for park distance control and comes back when it closes.
- Everything is built on a PC with the QNX toolchain: `python scripts/build_all.py`
  ([docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)).

This project's parts in this version:

- **CarPlay navigation in the instrument cluster:** Apple Maps' arrow, distance and street, with roundabout exits and
  lanes, as in 2026.11.26 (`src/carplay/cp_iap2.c`, `nbt_cluster`).
- **Radio panel skip keys:** the two skip keys on the radio panel skip to the next or previous track of the phone,
  while its source plays (`nbt_knob`; car-tested).
- **Calls: the call screen comes back.** While a CarPlay call runs, a turn or push of the steering wheel roller shows
  the instrument cluster's call screen with *Hang up* again, after the cluster had gone back to its normal view
  (`nbt_knob`; car-tested).
- **Restart guard:** after three starts of the head unit in a row that each ended within three minutes of the
  service's start, the next start goes without the service; twice without a good start in between, and the service
  stays off until *Install / Update* is clicked again. For head units that restart when a CarPlay session starts
  ([#82](https://github.com/JayJay3071/nbt-android-auto/issues/82)); see the README. The guard's logic was tested in
  the VM; it has not been triggered on a car (`scripts/nbt-aa-boot.sh`).
- **CarPlay's car icon:** the package carries the picture CarPlay shows for the car (`carplay.oem-icon.png`, as in
  the fork's release).
- **Installer:** *Restart NBT* button, the head unit's versions and clock in the log, the guard's state in the log;
  it refuses to install on top of a package of 2026.11.28 or older.

Gone compared with 2026.11.28:

- The sound as a Bluetooth music device ("Android Auto" under *Multimedia* with title and cover) and its Bluetooth
  setup. The track shows in the instrument cluster instead. The sources of that path stay in the repository, unbuilt
  ([src/README.md](src/README.md#kept-in-source-not-built)).

**Licenses:** the repository is licensed like the fork again: PolyForm Noncommercial License 1.0.0 by default, GNU GPL
version 3 for Valentin Radu's GPL parts and for this project's own files. In 2026.11.26 to 2026.11.28 this project's
code was GPL-3.0-only throughout; those versions keep their license. Releases stay under the PolyForm Noncommercial
License. See [NOTICE.md](NOTICE.md).

## 2026.11.28 (pre-release)

Only the installer changed; the programs for the head unit are the ones of 2026.11.26, unchanged. The two additions
were tested on the PC against a simulated head unit and have not run on a car.

- **Installer: "Restart NBT" button.** After a confirmation it restarts the head unit the way the page's *Restart NBT*
  does: `nbt_reset` from the package sends the diagnostic reset through the car's gateway (address from the Gateway
  field, else the one stored on the head unit, else the search). After *Install / Update* the installer asks whether
  to restart now. Without a window: `--cli restart`. The package must be installed for it. Several users did not know
  how to restart the head unit after installing, and without a restart the menu entry does not appear.
- **Installer: versions and clock of the head unit in the log.** *Install / Update* and *Save diagnostic logs* show the
  NBT software version (from the system log), the HMI version (`/opt/hmi/data/ro/version.txt`) and the head unit's
  date and time; the diagnostic ZIP has them in `versions.txt`. A clock before 2020 gives a warning: with the date at
  1 January 2000 Android Auto drops the connection to the phone (two reports). This only reads on the head unit.

## 2026.11.26 (pre-release)

Driven in the developer's car on 2026-11-26 with the iPhone (CarPlay and plain Bluetooth sound) and with the Android
phone (Android Auto). On 2026-11-27 the previous installation was removed from the head unit, this version was
installed with its installer, and two iPhones (iPhone 17 Air, iPhone 16 Pro Max) were paired anew and used with
CarPlay.

- **Fix: the whole head unit restarted when a CarPlay session ended.** `nbt_carplay` gave every USB transfer to the
  head unit's USB stack (`io-usb`) with a time limit and ended without finishing the transfers that were still
  running. The stack then at times kept the timer of a transfer whose memory it had already released, crashed on its
  next timer tick (crash dump `/var/dump/io-usb.core.gz`), and the head unit restarted. Now no transfer has a time
  limit inside the stack, the waiting is done in `nbt_carplay`, and everything still running is ended before the
  program disconnects (`src/carplay/cp_usb.c`).
- **Sound: the order of Bluetooth and USB no longer matters.** The head unit asks only once per Bluetooth connection
  where the sound comes from. That place is now always this project's sound device: while no phone session runs it
  hands on the phone's own Bluetooth sound (and the phone's own titles are shown), with a session it delivers the
  session's sound. So a phone that is only connected by Bluetooth plays as usual, the CarPlay sound comes by itself
  when the cable is plugged in, and the Bluetooth sound comes back after unplugging. Switching Bluetooth off and on
  is no longer needed (`nbt_aa_wms`, `nbt_ipod_tap`, `nbt-aa-iap.sh`).
- **Fix: no sound for the rest of a Bluetooth connection.** The head unit's player reads the sound device once right
  after opening it and never again if that read fails; the device answered "nothing there" after one second while the
  phone was not playing yet. A read now waits until sound is there.
- **CarPlay, first pairing of an iPhone (tested with two iPhones on 2026-11-27):** the two RSA-2048 keys of the pair record are made
  once and stored at once, and so are the two identifiers the head unit shows the iPhone. Until now they were made
  again at every attempt (6 to 56 s per key on the head unit) and only stored after "Trust". An iPhone that dropped
  off USB during those seconds never got to the trust question
  ([#21](https://github.com/JayJay3071/nbt-android-auto/issues/21): more than 70 attempts). This is probably also why
  a first connection took 2 to 3 minutes. An iPhone that is already paired is not affected
  (`src/carplay/cp_lockdown.c`).
- **CarPlay, instrument cluster:** roundabouts are drawn with their exit (from the exit angle the iPhone sends, other
  exits as stubs), the lane guidance of Apple Maps is shown, and "proceed to the route" has its own state.
- **CarPlay sound:** lost sound packets are counted in the log.
- **Diagnostics:** the USB side of each session start and end (bus errors, unplug) is written to
  `logs/usb-events.txt` and saved with the logs.
- **Good to know: iPhone hotspot.** With the personal hotspot on, the iPhone in the developer's car kept dropping off
  USB every minute or so (the head unit's USB controller reports transfer errors on all endpoints, then the iPhone
  re-connects). With the hotspot off and low power mode on it ran a whole drive without a drop. The suspected reason,
  not measured: the phone then needs more power than the head unit's USB port delivers.
- **Licenses:** the eight files with parts from valinet's fork (the service, the page, the start and build scripts)
  are now GPL-3.0-only too; Valentin Radu agreed on 2026-11-25. In 2026.11.24.2 they were still under the PolyForm
  Noncommercial License. See [NOTICE.md](NOTICE.md).
- **CarPlay, first connection:** the README and docs/CARPLAY.md now say that the first connection of an iPhone takes
  2 to 3 minutes and ends with the iPhone's trust question; later connections take about 10 to 20 seconds.
- **Correction:** the "about 98 % CPU with CarPlay" in the README and in docs/CARPLAY.md of 2026.11.24.2 was one short
  sample taken during testing and does not hold. The load has not been measured properly yet; see the README's known
  limitations.

## 2026.11.24.2 (pre-release)

Wired CarPlay, a picture that uses every pixel of the display, and restart buttons. Most of what is new is the work
of **Valentin Radu** ([valinet's fork](https://github.com/valinet/nbt-android-auto)): the decoder `nbt_decoder` with
hardware decoding and the sharp full-width picture, the CarPlay program `nbt_carplay` with Siri, calls and the car's
microphone, the reset tool `nbt_reset`, and the way the service and the page use them. He also allowed this project
to ship them in its releases. Thank you, Valentin!

Everything in this release was tested in the developer's car (BMW F07 2014, OnePlus 7 Pro, iPhone 17 Air with
iOS 27), except three small things that were added afterwards and the installer:

- the lock against changing between an Android phone and an iPhone in one start of the head unit, with its text on
  the page;
- `nbt_decoder` rebuilt without the fork's trip computer box (decoding checked in the QNX VM);
- the frame rates as built-in defaults (the same values ran on the car, there set by two files).

The installer of this version was tested in the QNX VM (install, update, logs, uninstall in a test folder), not yet on
a car; its gateway search only against a stand-in.

**Update of 25 November:** this version was then installed with its installer in the developer's car and driven,
Android Auto and CarPlay for about an hour each, without problems. The three additions above, the lock between
Android phone and iPhone among them, were tested with it.

- **Wired CarPlay** ([docs/CARPLAY.md](docs/CARPLAY.md)): plug in an iPhone and choose
  *Multimedia → Android Auto / CarPlay*. Picture, iDrive controller, sound, Siri and calls with the car microphone,
  Apple Maps turn hints in the instrument cluster. No adapter: the NBT's own USB port and Apple chip are used.
  - **Sound like Android Auto's:** the CarPlay sound plays through the same Apple entry under Multimedia, with title,
    artist, album, cover and progress, also in the instrument cluster; skip works from iDrive, the steering wheel and
    the radio panel keys. For this the iPhone is paired by Bluetooth with **only "Audio"** enabled (Telephone 1 / 2
    off) and CarPlay is picked as the audio output on the iPhone.
  - Changes for this car and iOS 27: 16-bit NCM network format, sound into this project's sound path, titles and
    cover from iAP2, route guidance for the cluster.
- **Sharp picture, 1280 pixels wide** ([docs/DECODER.md](docs/DECODER.md)): `nbt_decoder` hands the phone's H.264 to the
  head unit's video interface directly. Every display pixel is a phone pixel (before: 800 pixels stretched to 1280),
  the phone's own 30 pictures a second, and the controller reacts faster. The picture always uses the whole display;
  the two picture modes are gone from the page.
  - **Decoder button** on the page: hardware (the car's own H.264 decoder, default after a first install) or software
    (CPU). Applies after a restart of the head unit.
  - The stock player path is still there: `touch decoder.off` in the package folder.
  - The car stream runs at 60 so that repeated pictures do not block the hand-over (was a `decoder.args` setting on
    the test car, now the default).
- **Restart NBT** button on the page (`nbt_reset`): restarts the whole head unit with a diagnostic reset through the
  car's gateway, after a confirmation. The installer looks up the gateway address and stores it (not yet tested on a
  car; without it the page says "Gateway not reachable").
- **One kind of phone per start of the head unit** (not yet tested on a car): changing between an Android phone and an
  iPhone in the same start ended the decoder and then the head unit on the test car. The service now refuses the
  second kind and the page says "Restart the NBT first".
- **USB pauses:** a session's USB reads wait 8 s instead of 2 s. Before, a read that gave up after 2 s ended the
  session before the service's own rule (5 s of silence) could apply. Failed transfers are logged
  (`AA_USB_IN_FAILED` / `AA_USB_OUT_FAILED`). Same idea as in valinet's fork; suggested by a user by mail.
- **Sound delay fixed:** the sound device now delivers 44.1 kHz. The head unit's player treated the 48 kHz stream as
  44.1 kHz, played 8 % too slow and fell behind by seconds.
- **Menu entry:** renamed to "Android Auto / CarPlay". iDrive performs each focus event only about ten times per
  start, which very likely is why the entry stopped opening Android Auto after a while on long drives; the page now
  has a pool of 400 events. Every id in the page file is unique (a doubled id made a button dead).
- **Installer:** ships `nbt_decoder`, `nbt_carplay` and `nbt_reset`, switches hardware decoding on with the first
  install, stores the gateway address, and the diagnostic logs include the decoder and CarPlay logs.
- Removed from the fork's decoder: the trip computer box over the picture (not yet tested on a car without it).

- **Licenses:** the code written for this project is now under the GNU GPL version 3 (`GPL-3.0-only`, was PolyForm
  Noncommercial), with a permission to combine it with NBT-AAD and the head unit's libraries. The NBT-AAD parts stay
  PolyForm Noncommercial, and so do the binary releases: no commercial use. Valentin Radu's programs are GPL-3.0-only
  in source and part of the binary releases under his permission of 2026-11-24. Everything is listed in
  [NOTICE.md](NOTICE.md) and [LICENSE.md](LICENSE.md).

Known limits: see [README.md](README.md#known-limitations).

## 2026.11.24 (pre-release)

The programs run in the developer's car (BMW F07 2014, OnePlus 7 Pro); built from this repository they are identical
to the ones on the car (checked 2026-11-24 with `scripts/build_all.py`). The installer itself was tested in the QNX VM
only, not yet on a car.

- **Installer:** installs the sound as
  "iPod over Bluetooth" (`nbt_aa_wms`, `nbt_ipod_tap`, `nbt_aa_ipod`, `iap.sh`) and the skip key map `mfl.map`;
  every install / update switches the sound mode on (removes `iap.off`); uninstall also stops the sound helpers;
  diagnostic logs include `iap.log`, `btipod.log`, `sound.log`. Plugin XML is written with LF line ends (as the HMI
  needs).

- **Android Auto sound through the car speakers, without Bluetooth audio from the phone:**
  - `nbt_a2i_play` plays the Android Auto media sound into the head unit's amplifier (A2I); 8 channels, the stock
    music player is paused while it plays (`sound.args`, `sound.nostop`).
  - **"iPod over Bluetooth" mode** (2026-11-24): the phone appears in iDrive as an Apple device "Android Auto" with
    title, artist, album, cover and length, also in the instrument cluster; skip works from iDrive and the steering
    wheel. Parts: `nbt_ipod_tap` (filter in front of the Bluetooth audio driver), `nbt_aa_ipod` (Apple driver stand-in),
    `nbt_aa_wms` (own SBC sound device), started by `scripts/nbt-aa-iap.sh`. The phone has to connect by Bluetooth
    while the service is already running (otherwise switch Bluetooth off and on once). Off: `touch $P/iap.off`.
  - Fixed: the music collection / media tab lost its sound because our video player ran with `-a0` in the shared
    media engine.
- **Fewer picture stalls and restarts:** video flow control and a frame-rate limit (NBT-AAD patch 0003): the phone never
  sends faster than the stock player shows; `fifo_http` waits longer for a slow player; a stalled player only restarts
  the video chain, not the session.
- **Keys:** radio panel skip keys control Android Auto media (`config/mfl.map`); media keys declared to the phone.
- **Menu entry:** more reliable focus handling (one hold event per level, fallback to the next level), accidental
  presses right after the page appears are ignored.
- **Diagnostics:** every service run keeps its logs in `$P/journal/` (newest 60), `$P/sessions.log` records why each
  session ended; `scripts/car-journal-collect.sh` fetches them in one go.
- Build: NBT-AAD patches numbered `patches/000N-*.patch`; `scripts/build_all.py` builds the new programs too.
- Past trials (iPod in the snap-in over USB, probes) moved to `experiments/ipod-usb-trials/`.

## 2026.11.10.2

Tested on the car (BMW F07 2014, OnePlus 7 Pro), including install with the installer.

- **Fewer drop-outs:** picking the "exit" icon in the Android Auto rail no longer ends the session ("connected but
  nothing works"); the projection is handed back to the phone after half a second.
- **Clean session end:** before stopping, the service now says goodbye to the phone (ByeBye). After a service restart
  the phone no longer stays stuck until Android Auto is force-stopped.
- **No false "replug the phone":** a session that ran for at least a minute no longer counts as a failed attempt.
- **More reliable menu entry:** the plugin sends at most one hold command per second (two commands 50 ms apart in the
  middle of an iDrive page animation were ignored).
- **Cluster:** smoother road shields and digits (anti-aliased), distances like "5.4" show correctly (the cluster font
  has no comma), the distance bar appears only below 1 km.
- **Diagnostics:** the restart snapshot now includes the session, decoder and video logs of the current boot.
- Fix: updating `nbt_cluster` while it was running failed ("Resource busy").
- Investigated and documented, not shipped: hardware decoding (`-wd 1`, more delay) and a map picture in the cluster
  (the 6WB cluster shows bitmaps only in the top line), see `docs/CLUSTER-HUDTERMINAL.md`.

## 2026.11.09

First release candidate: wired Android Auto with hardware video, iDrive controller, menu entry with autostart, cluster
turn-by-turn guidance, installer for Windows and Python.

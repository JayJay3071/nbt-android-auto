# Changelog

Versions are named after the build date of the installer payload.

## Unreleased

- **Update from the phone.** New *Install update from phone* on the Android Auto page. The new **NBT Updater**
  Android app downloads the newest release at home; in the car the head unit switches the phone to the app over the
  USB cable and installs the release from it, no laptop needed. Only packages signed with the release key are
  installed (`manifest.json.sig`), and nothing changes unless every file arrived complete. See
  [installer/README.md](installer/README.md#update-from-the-phone-no-laptop).

- **Fault codes find the gateway on more setups.** The saved gateway is checked before use, the broadcast is sent
  twice and also to the subnet's own broadcast address, and port 6801 is scanned in parallel. Addresses added as an
  alias (ENET cable through a laptop's shared connection) are no longer skipped.

- **Restart system button works while Android Auto runs.** The page was pulled back to the Android Auto picture before
  the restart page could open.

- **Less traffic when the car goes to sleep.** Trip data is only asked from the cluster while the Car Panel page is
  open, and the HUD layout is only probed while a session runs.

- **HUD song line:** title, then artist, on the one text line (as before). `hud.artistfield` can still try another field.

- **Fault codes with text out of the box.** The Car Panel now ships our own short texts for the most common codes
  (misfires, O2 sensors, cat, thermostat, water pump, battery sensor, VANOS, oil level, brake pads, tyre and PDC
  sensors, key battery, head unit, ...) and a plain name for every control unit (`src/idrive/dtc/dtc-own-texts.txt`).
  Lines read `Engine: 180001 ...` now, without the hex address.
- **Installer: "Fault code texts ..."** (CLI `--cli dtc-texts --diagdoc ... --prg ...`): builds BMW's full texts on
  your PC from your own ISTA `DiagDocDb.sqlite` and EDIABAS `Ecu` folder and puts them on your car. They are never in
  the repository or a release. `make_payload.py` no longer picks up `.local/dtc-texts.txt` by itself (`--dtc-texts`,
  own car only). See [docs/CARPANEL.md](docs/CARPANEL.md#texts).

- **Restart from the error message:** when the page says "Please restart the system" (or "Restart the NBT first"), a
  *Restart system* button shows right under it, on the menu page and on the Open Android Auto page. It opens the usual
  "Restart the head unit now?" page, so no need to go back and scroll down the menu. Hidden the rest of the time.

- **Song on HUD is a setting now, off by default.** New *Song on HUD: on/off* button on the Android Auto page (file
  `hud-track.on`). When on, a new song shows its title for 5 s and then the artist for 5 s in the HUD / cluster text
  line (the HUD has only that one wide line). The old `no-hud-track` file is no longer used.

- **HUD distance always there and rounded.** While a turn arrow is up the distance no longer goes blank for a few
  seconds: when the phone sends no distance, the last one for that step stays. Yards (and m / ft) are rounded like the
  phone shows them: 54 yd -> 50, 276 yd -> 300 (steps of 10 / 50 / 100). A number too long for the 5-character field
  ("1100yd") now shows without the unit instead of an empty field.

- **Stuck greyed parking screen:** when the parking assistant (PDC) came up while iDrive was on the Android Auto menu
  page (no picture on screen), iDrive stayed on its greyed parking screen after PDC went off, and only MENU got you out.
  The plugin now asks `nbt_knob` for that MENU itself (`/fs/ram3/nbt-aa-hmi-menu`), like it already sends NAV when
  PDC came up over the Android Auto picture. Show logs says "PDC off: MENU pressed to leave the parking screen".

- **Restart system: no more "Gateway not available" from an old `gateway` file.** `nbt_reset` now tries the head
  unit's own diagnostic server (127.0.0.1, the car-tested way) first and the address in `gateway` only when that does
  not connect. Before, a stale address there was used instead of 127.0.0.1 and the connect failed.
- **Show logs ... is a rolling event log now:** a status line (version, state, phone, decoder, flags), then only
  the events a driver understands, in plain words, newest first, 40 lines you can scroll with the controller: phone
  connected / disconnected, crashes, picture froze or stuck, PDC on / off, buttons and steering-wheel keys, volume,
  calls, audio source, HUD ready, service and head unit starts. Updated every 2 s while the page is open, nothing runs
  while it is closed (buffer `/fs/ram3/nbt-aa-logroll.txt`, RAM). The full logs are still in the installer's log zip.
- **Trip computer box over Android Auto removed** (it was already off unless `panel.on` was in the package; the Car
  Panel shows that data now). Gone with it: long NAV (box on / off / page) and long roller push (short-term average
  speed) in `nbt_knob`, and `decoder.panelsize` / `panelx` / `panely` / `panel-at-start`. NAV and the roller push now
  always do their short-press action. `nbt_decoder --panel` stays, only for the volume indicator.
- **Installer: the Car Panel is optional.** A *Car Panel* checkbox (CLI: `--carpanel`), off by default. Without it the
  Car Panel and `nbt_dtc` are not installed and ones installed earlier are removed; uninstall removes it too.
  `make_payload.py` marks its files with `"component": "carpanel"`. Tested against a simulated head unit
  (`scripts/test_installer_carpanel.py`). See [docs/CARPANEL.md](docs/CARPANEL.md).
- **HUD distance fits the HUD** (2026.11.30-6/-7, car-tested in a drive): the unit field shows about 5 characters
  ("4.6 mi" stayed empty, "593 yd" was split), so longer texts lose the space ("4.6mi"), then the decimals. The text
  fields always follow from the picture handle (+8, +9, +12): during the wake route iDrive writes to other text fields
  too (0E 0F 11), and taking those hid the distance again.
- **HUD distance shown again** (2026.11.30-5): handle 11 takes the text but is not shown on the HUD. Live test on the
  car: the unit field (0x10) shows "77 yd", the distance field (0x0D) digits only. The whole "48 yd" now goes to 0x10
  and 0x0D is left empty.
- **HUD distance number and street names** (2026.11.30-4, not car-tested yet): the distance number vanished with the
  `205` after each swap (2026.11.30-2), so the texts are made visible and sent again after it, and built from the meters
  when the phone's text is "0". Names like "A / B" show only "A" (the HUD drops the end of a long name, they ended in
  "/"). The wake route only starts while the cluster answers and lasts at most 10 s, so it cannot be left running when
  the car powers off (iDrive then offered to resume the trip at the next start).
- **HUD works without starting iDrive navigation first** (car 2026-11-29, fresh boot): when `nbt_cluster` finds no HUD
  layout, it starts an iDrive route on the nav unit with iDrive's own StartGuidance message (52/00 fkt C82, captured
  from iDrive into `hud-wake.hex` in the package folder; it holds the destination, so it is not in the repo), waits
  for the HUD handles, then stops the route as iDrive does (fkt 275, 263). Logged as `[hudwake]` in the cluster log.
  Retried at most every 10 min while no layout is found. `hud-wake-off` turns it off. The four "Create HUD" test
  entries are gone from the Android Auto menu.
- **HUD wake works on any car** (2026.11.29-3, not car-tested yet): every route the driver starts in iDrive is saved as
  the wake route (`hud-wake.hex`), so one iDrive route once is enough. Its destination is moved to about 1 km from the
  car (position from the nav unit's fkt 243), so the wake route is always short; if the nav unit refuses that, the
  saved route is used as it is. `hud-wake-fixed` keeps the saved destination.
- **HUD arrows show without iDrive navigation** (2026.11.30-2): iDrive follows every HUD picture swap with
  `205 [panel][01]`; we did not, so our arrows only showed while iDrive guided too. `nbt_cluster` now sends it after
  each swap. HUD arrows are another 10% smaller (they did not always fit).
- **HUD distance number and long street names** (2026.11.30-3): newer Android Auto sends the distance text in
  message 0x8007 as "0", so the HUD showed only the bar. The number is now built from the meters in the phone's unit
  (km / mi with one decimal, yd, ft, m). Street names in the HUD get 24 characters instead of the 6WB cluster's 15, so
  "Street Rd / Example Rd" is no longer cut at "/" (and a cut never ends on "/").

- **Ported from NBT-AAD (Supra), not car-tested yet** (details in [docs/FORK-CHANGES.md](docs/FORK-CHANGES.md)):
  car speed, gear, hand brake, GPS, satellites and heading now go to the phone (read by `nbt_knob`, with a
  `logs/nbt-car-sensors.log` that says what the car sends and what is missing); a keyframe is asked for right after
  dropped video frames (`NBT_DROP_IDR=0` off); log privacy (`NBT_VERBOSE=1` for the full log); the phone's status rail
  hides clock/signal/battery (`rail-show` keeps them); media backlog trim on the browser route.

The pre-merge browser audio route and A2I output were tested on a BMW F07 (2014, original HU_NBT). The integration
with Valinet's fork passed a limited parked check after a USB cable swap. It is not fully vehicle-validated or part of
a released installer payload.

- **Engine fault codes without any cable (test):** when no gateway answers, `nbt_dtc` reads (and clears) the engine
  computers 12/13 through the MOST diagnostic tunnel, as iDriveDeck does on NBT EVO (FBlock 06 instance F0, FktID 050,
  RoutineControl 0F0B, source 63; `nbt_knob --diag ECU,UDS`). It also tries iDriveDeck's internal gateway address
  169.254.21.3 and a link-local HSFZ broadcast without binding to an interface. Not car-tested yet.
- **HUD layout probe logs what it saw** (text field answers per handle), and the HUD test retries for up to 30 s.
- **Android Auto no longer stalls a minute after boot** (car 2026-11-26, boots 20-24: with the phone plugged in at boot
  the picture froze for good at ~53 s and the phone dropped off USB at ~58 s, as iDrive finished its start-up). At
  boot the first session now waits for `STRT_MP: OPERATING STATE REACHED::Normal` in the system log (40-58 s, at
  most 90 s) instead of `MARKER HMIReady`. Still open: going to iDrive's map and back can stall the picture until a
  reboot (boots 19 and 26, right when the map viewer showed).
- **HUD keeps looking for its layout while Android Auto guides.** Car 2026-11-26: after the car slept no HUD handle
  existed (every text field answered error 9) and the HUD stayed empty; the handles appear once an iDrive route ran
  in that cluster power cycle.

- **Android Auto volume like the iDrive sources** (user 2026-11-25: needed > 65 %): on the f6 main source the
  amplifier already applies the car's volume, and the software gain on top took off another 20 dB at 50 %. That gain
  now only runs on the browser route (or with `aa-volume-main` in the package). Car-checked: fixed.
- **Android Auto turn-by-turn in the windscreen HUD** (M cluster; car 2026-11-25: our arrow + texts showed in the HUD):
  `nbt_cluster` no longer uses fixed handles. At start (and every 20 s until found, since the handles appear only
  some time after boot) it checks the saved `hud.layout`, else probes: the first text field (0C on the car), the
  picture 8 before it (04/05), distance 0D, unit 10, bar 13, panel 01. When iDrive's own route draws, its handles are
  taken over and saved. Arrows are scaled into the HUD picture. The 6WB cluster's old set is kept when it answers.
  **HUD test** now shows a turn arrow with "TEST" / "123" / "m" and the bar for 10 s in that layout.
- **HUD investigation buttons** (Android Auto page, test): **HUD test** and **Capture iDrive nav (60 s)**, which
  records all MOST traffic to/from the cluster while an iDrive route shows its symbols. Both write to the package's
  `logs/` (hudtest.txt, nav-capture.txt).
- **HUD test button fixed**: its page had id 41, which a label already used, so the page never opened (now 172).
  Car 2026-11-25: the button then ran, the cluster accepted every command, but nothing showed: iDrive's panel 0x01
  was hidden. The test now switches it on too (`nbt_cluster --panel 1`).
- **Fault codes without the laptop (test):** the probe now sends the HSFZ broadcast from every interface (sta0
  160.48.199.99/25 and vlan0 169.254.199.99 are up without a cable) and scans the small car networks for TCP 6801.
  Car finding: with the ENET cable in the OBD port but the laptop unplugged, all units still answer: the cable's
  activation line switches the gateway's Ethernet on. Without the cable (car 2026-11-25, probe log): no answer to the
  broadcast on any interface and no TCP 6801 on the car networks: the gateway's diagnostics are off without the
  activation line.

- **Logs kept on the head unit by default** (user 2026-11-25: freezes outside Android Auto, logs gone after the
  restart): boot history (15 boots) and incident snapshots are on unless `no-log-history` is in the package. The log
  watcher runs for the whole boot, not only while Android Auto runs, and copies the RAM logs, the full system log
  tail, the process list, the Car Panel log and the last fault code read once a minute.
- **Fault codes without the laptop (test):** `nbt_dtc` also tries the HSFZ vehicle identification broadcast (UDP 6811)
  to find a gateway, and when only the head unit answers it writes a probe report (network, devices, processes,
  broadcast answers, the head unit's port with other targets) to `logs/dtc-probe.txt`.

- **HUD test (10 s)** on the Android Auto page (test, user 2026-11-25): draws a test square for 10 s into the
  guidance picture handles an iDrive route used on the car (0x06/0x07) to see whether the HUD shows them.
  `nbt_cluster` got `--terminal`, `--sizes` and `--frame` (up to 3) for this.
- **Car Panel: Fault codes** (Car Panel -> Fault codes ...): read the fault memory of every control unit, and clear
  it in all of them (with a question first), with `nbt_dtc` (UDS 19 02 / 14 FF FF FF over HSFZ). All 36 units need
  the gateway (found automatically among the head unit's network neighbours, kept in `dtc.gateway`); without it only
  the head unit, cluster and amplifier answer. One line per code: unit, code and its text; select a line for its
  details (present now or stored, the module and its ECU type). The texts are BMW's, so they are not in the
  repository: `tools/build_dtc_texts.py` builds `.local/dtc-texts.txt` (~7.7 MB) from your own ISTA DiagDocDb and
  EDIABAS files: every F / G / i ECU type (297, at 108 addresses; picked per unit by its SGBD index, 22 F150) with
  English module names and ~90k fault titles (German `.prg` texts where ISTA has none). The payload includes it when
  present.
- **Head unit track buttons** (next / previous on the radio panel, MOST 15/0C fkt C07) skip tracks in Android Auto,
  like the steering-wheel roller, while Android Auto is the audio source. Next is car-seen (02), previous assumed (01).
- **Car Panel:** shows the car's own units (`vehicle.units`: miles, mpg, gallons, °C/°F); the trip average was mpg
  labelled as L/100km. New: trip fuel used (the car's trip average x trip distance) and a flat-road trip consumption
  (the trip's net climb, from GPS altitude, taken out). Long-term average and position removed.
- **Car Panel app** (Multimedia -> Car Panel, `libNbtCarPanel.so`): a full iDrive page with the car's data, replacing
  the small trip box over Android Auto (which is now off unless `panel.on` is in the package): speed, rpm, throttle,
  range, fuel left, consumption now, trip and long-term averages, outside / inside, coolant / oil, battery, odometer,
  lights, parking brake, PDC, position, altitude, heading, steering angle, VIN, and on electric cars EV range,
  high-voltage battery and EV mode. `cds.probe` in the package logs every CDS property the car answers.
- **Show logs ...** on the Android Auto page: version, state, decoder, its last errors, session and plugin lines.
- **Android Auto page is a menu now:** opening Android Auto shows the page with **Open Android Auto**, the status,
  the settings, Restart service, **Stop Android Auto** (stays stopped until Open / Restart / next boot), Restart system
  and the package **version**. The picture only comes up with Open Android Auto (NAV still jumps straight to it).
  The Split screen / Full width buttons are gone (split screen broke the picture); full width only.
- **Stuck parking assistant:** if the car keeps reporting PDC on, opening Android Auto shows it anyway.
- **Restart system works without a gateway address:** `nbt_reset` talks to the head unit's own diagnostic port
  (127.0.0.1:6801) instead of looking for the gateway, which never answered from the head unit.
- **Decoder Software/Hardware switch** now restarts the head unit. Restarting only the service started a second
  `nbt_decoder`, which gets no picture, and once it was followed by a head-unit crash.
- **Reverse camera:** after it, the car's video stream stops taking pictures for good (both decoders; a new stream
  in the same boot gets no window either). `nbt_decoder` now notices (3 timed-out uploads or decodes in a row,
  `decoder.stuck`) and the Android Auto page asks for "Restart system" instead of staying on "connected".
- **Volume indicator (decoder mode):** a bar with the car's volume over the picture for 1.5 s after each change
  (iDrive's own bar is hidden behind Android Auto), as NBT-AAD's volume overlay. `volume-osd.off` turns it off.
- **Menu entry** renamed to "Android Auto" (CarPlay is not in the installed package).
- **Video rate log:** the session log prints `AA_VIDEO_RATE` every 5 s (phone fps, fps handed to the decoder, drops,
  queue size), to check 60 fps on the car.
- **Android Auto sound over USB, no Bluetooth needed** for music, navigation voice and system sounds. The original
  NBT has no `libasound`, so the NBT-AAD browser-audio mixer now writes to the A2I endpoint `input_stereo_3`
  (`src/android_auto/audio_a2i`). The new `audioconn` (`nbt_audioconn`) asks the audio ConnectionMaster
  (FBlock 0x03) for connection 0xb8, the request the iDrive HMI itself sends (decoded from `HmiMain3D`), and removes
  it again after silence and after every session. This route can be selected with `aa-audio`; the default is now
  Valinet's `f6` main source. `touch .../NbtAndroidAutoRT/bt-audio` forces Bluetooth.
  Details, findings and rollback: `docs/AA-AUDIO-PLAN.md`.

- **JayJay3071's main merged into the car line** (2026-11-30, not car-tested yet): his releases 2026.11.24 to 2026.11.28
  below. Taken over: wired CarPlay updates (pairing keys kept, roundabout exits and lanes in the cluster, no time-limited
  USB transfers), the decoder's placeholder stream (`--dummy`, off: `dummy.off`) and "one kind of phone per start of
  the head unit", `sessions.log`, `usb-events.txt`, CarPlay `--fps 30` and `carplay.args`, the installer's
  **Restart NBT** and version / clock log, the licences (own code GPL-3.0-only, valinet's permission for binary
  releases). His sound path (`audio.fifo` + `nbt_a2i_play`, "iPod over Bluetooth", `nbt_bt_inject`) is in, as an
  opt-in build; without those programs the car line's own sound stays. Kept from the car line where both did the same
  thing differently: `fifo_http`, video recovery, steering-wheel keys, the NBT-AAD core cd1d9f8 and its patches (his
  flow-control patch for core 41975f2 is in `patches/jayjay-41975f2/`, not applied), log history per boot.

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

## Unreleased (fork valinet/nbt-android-auto)

- **Decoder mode (default):** the picture decoded with FFmpeg and shown through the car's own video path; no more lag
  when the USB sound runs, up to 60 pictures/s. Used whenever `nbt_decoder` is installed (`decoder.off` = the old path); see
  [docs/DECODER.md](docs/DECODER.md).
- **Parking assistant:** while it is on, Android Auto stays out of the way; when it closes, Android Auto comes back
  (NAV), also right after boot before the controller has been touched.
- **Decoder:** each picture is shown as soon as it has arrived, not when the next one comes (the knob reacted late in
  apps that send few pictures, such as YouTube Music).
- **Car microphone:** Google Assistant and voice search hear the car's microphone (endpoint `/output_multich_0`,
  converted to 16 kHz mono); `NBT_MIC=0` turns it off. A long press of the steering-wheel voice button starts the
  Assistant while Android Auto is on screen; a short press stays with BMW's voice control. While the Assistant
  listens and answers, another playing source (radio, Bluetooth) is muted and the answer plays in its place; BMW's voice control pauses Android Auto music and
  plays it again afterwards.
- **Calls:** a call made or answered in iDrive pauses Android Auto music; it plays again when the call ends
  (`NBT_CALL_PAUSE=0` off). iDrive's call screen, which took the screen from Android Auto, is sent back.
- **Session:** 15 s without data from the phone before a session counts as dead (was 5 s), so a short stall freezes
  the picture instead of disconnecting; pauses are logged (`AA_USB_PAUSE`).
- **Video flow control:** the phone sends video only as fast as the decoder takes it.
- **USB sound:** three 4096-byte packages queued, writer threads at a higher priority.

## 2026.11.17 (fork valinet/nbt-android-auto)

Tested on a BMW F30 with NBT. Technical details: [docs/FORK-CHANGES.md](docs/FORK-CHANGES.md).

- **Bluetooth / AUX audio fixed:** after Android Auto had run, other sources no longer stay silent until an HMI reboot
  (the decoder switched off io-nme's audio for everyone).
- **Audio source:** the phone starting playback switches the car to Android Auto's source; leaving it pauses the
  phone, returning resumes it. (With the cable setup the source is AUX, and choosing AUX brings Android Auto to the
  front.)
- **Steering wheel:** roller = next / previous, push = play / pause, only on Android Auto's source; no song skip at boot; the roller stays
  with iDrive's contact list for 4 s after the phone button.
- **Controller:** BACK and tilt left / right stay in Android Auto, also with split screen on; NAV brings Android Auto to
  the front; NAV pressed again in Android Auto switches to the phone's audio (AUX) or play / pauses it. These act only
  while a session runs.
- **Start at boot** button (on / off); the service starts right away instead of after 15 s.
- **Parking assistant:** Android Auto comes back when it closes.
- **Night mode:** Android Auto (Google Maps, Waze) goes dark when the headlights are on.
- **Android Auto sound over USB:** music, prompts and system sounds play through the car as their own source (no
  cable); NAV in Android Auto switches to it. The cable setup stays available (`media-jack`).
- **Restart system** button and `scripts/nbt_reset.py` (reboot from a laptop).
- One hold screen instead of 8; USB reads wait 8 s instead of 2 s; Bluetooth audio keeps working while Android Auto
  runs.
- Docs: [docs/WORKFLOW.md](docs/WORKFLOW.md) (commands), [docs/SSH-ACCESS-SERIAL.md](docs/SSH-ACCESS-SERIAL.md) (free
  SSH unlock over the debug serial port).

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

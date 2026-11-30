# Changelog

Versions are named after the build date of the installer payload.

## Unreleased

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

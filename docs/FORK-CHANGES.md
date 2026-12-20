# Changes in this fork

This fork ([valinet/nbt-android-auto](https://github.com/valinet/nbt-android-auto)) builds on upstream
[JayJay3071/nbt-android-auto](https://github.com/JayJay3071/nbt-android-auto) `main` at `12c8411` (2026-11-11). It was
developed and tested on a BMW F30 with NBT. Reverted experiments are not listed; only what the code does now.

**Setup:** a dedicated phone that always stays in the car, connected via USB. Its sound comes over USB into the car
(source `f3`, `f6` until 2026-12-06, see Audio below); the 3.5 mm cable to AUX is optional (flag file `media-jack` =
the old cable setup).

**Split screen:** I primarily develop and test this with iDrive's split screen on, showing the trip computer. Other
split screen contents, or split screen off, get less testing.

Most behaviour has an off switch: an environment variable read by `nbt_knob`, or a flag file in
`/var/opt/hmi/data/rw/NbtAndroidAutoRT`. Defaults are as described. Commands for building and debugging:
[WORKFLOW.md](WORKFLOW.md).

## Android Auto page (HMI plugin)

The plugin starts with iDrive, can bring Android Auto to the front from anywhere, and holds the picture on one screen.

| Change | What it does |
| --- | --- |
| Menu | Picture mode buttons renamed "Split screen" / "Full width", hint lines removed; mode change works right after boot |
| Restart system | On the Android Auto page: reboots the head unit with `nbt_reset` (UDS 11 01 to `127.0.0.1:6801`, clearing the running slot's `unproven` mark); the separate NbtReboot plugin is gone. From a laptop: `scripts/nbt_reset.py`, or the installer's **Reboot head unit** button / `nbt_aa_installer.py --cli reboot` / `build_all.py --install` (prefers `nbt_reset` over SSH so A/B slot safety stays intact; falls back to direct HSFZ UDS 11 01 over ENET when no password is given or `nbt_reset` is not installed yet). `shutdown -S reboot` (2026-11-29) crashed the HMI instead of rebooting (car 2026-11-30), so this is back |
| Start at boot | Replaced by "Connect automatically" (2026-11-27, file `gate-on` when unticked): ticked, the phone is taken when plugged in and the first session of a boot comes to the front |
| Bringing the page up | Every show request (start at boot, long BACK, NAV, calls, the parking return) performs actionEvent 785 on a combinedAction (raAction 728 + hmiAction to the main page 13, as if the entry had been chosen; HmiMain3D refuses an actionEvent on a plain hmiAction). Since 2026-12-06 (user; OrpheeGT does the same): an action event has no use counter and was taken every time in the emulator (21 of 21 from the main menu, Media, Navigation, ConnectedDrive and the option panel). Until then only the first request after an HMI start used it (car 2026-11-28: with the TerminalUI hold page in the app, iDrive took our focus events only once one of our pages had been opened); later ones used focus events (see below). A request not taken within 1.1 s is sent once more (kept as insurance; 0 times in that emulator run) |
| Service start | The Android Auto service starts at once, no 15 s delay; no HMI gate (opt-in file `gate-on`) |
| Car Panel phone transfer | A compatible Car Panel can ask the service to end its session and release USB for an update or log transfer. The service waits for the transfer's claim to end, then starts itself again without changing settings. Not yet car-tested. |
| Menu entry | None since 2026-12-06 (user: a long BACK is the way in; ConnectedDrive left alone): `applicationType="CarSharing"`, application 16, whose main-menu row only exists with car sharing coded. Before: OnlineServices (application 7, the entry under ConnectedDrive, 2026-12-04 to 12-06; Multimedia before that, see Parking assistant), and for a few hours TerminalUI (application 7 too: no entry, but iDrive's ConnectedDrive row reopened our page). Emulator 2026-12-06 with CarSharing: start at boot and a long BACK open the page, ConnectedDrive opens its own screen, the main menu is unchanged. Car 2026-12-04 (application 7): iDrive came back into our app after the parking screen; application 16 still to be tried. Requires the codings REMOTE_HMI and TERMINALUI |
| Early start | The plugin calls `PluginApp::start()` itself when iDrive loads it, so its timers run before the page is first opened |
| Show request | Any program creates `/fs/ram3/nbt-aa-show`; within 250 ms the plugin brings Android Auto to the front |
| Parking assistant | Reads iDrive car data `sensors.PDCStatus` (1 = on, 2 = off). While it is on, Android Auto's window is hidden and the hold page does not take the screen back. When it closes, iDrive returns to the application it saved when the parking screen opened ([PARKING-RETURN.md](PARKING-RETURN.md)): with the plugin as `applicationType="OnlineServices"` (since 2026-12-04) that is our app, on page 10, and when Android Auto / CarPlay was on screen before, the plugin goes on to the picture from there (page 10 getting the focus within 6 s of the off). Already back on the hold page: the picture again. Until 2026-12-04 (`Multimedia`: iDrive returns to the screen of the current audio source, ours has none) iDrive stayed on the parking assistant's inactive screen, and `nbt_knob` sent MENU, then the plugin held (until 2026-11-28 NAV). |
| Keys to iDrive | The plugin asks `nbt_knob` for MENU / BACK (`/fs/ram3/nbt-aa-hmi-key`: iDrive's call screens over Android Auto, BACK after iDrive's jump to its Telephone menu and on question pages). Such a key comes back to `nbt_knob` like the driver's: it is ours when it comes from our own MOST device, or within 1 s when it is the very key we sent (until 2026-12-04 any key within 1 s, which dropped a driver's NAV right after our BACK). A key, push or tilt counts only from the controller: the source and protocol of its knob turns (C10 turns, keys in C20; or C46 turns, keys in C47 / C4F); car 2026-12-04: a TEL key nobody pressed came 1-3 s after NAV over CarPlay, as iDrive opened its navigation. Every hard key's message is logged (`[Knob]   NAV down from E5/01 C20 ...`). The controller's keys go from 3002 to the HMI's address (2021 in this car); before the driver has pressed a controller key, `nbt_knob` takes that address from the controller's periodic `E5/0F C06`. iDrive drops the first controller message after its start and any with counter `ff`, so while the controller is silent one `ff` message goes first. |
| BACK fallback | If iDrive's BACK still leaves the page, one show event brings Android Auto back (1 per s, 10 per minute) |
| Hold screen | One inert hold screen instead of 8 nested ones |
| Focus event limit (until 2026-12-06) | iDrive performs each focus event of an app at most 11 times per HMI start (HmiMain3D `CFocusEvent::perform`, "FocusEvent counter > 10"), which made it ignore the hold events until a reboot; it also logs that focus events are only for restoring the HMI, not for changing screens. The page XML had a pool of 500 focus events (200–699, all to the hold screen) and the plugin used each 10 times, then the next. Replaced by actionEvent 785 (above) |
| Slots and the loader | 2026-12-06 (user): iDrive loads a small loader (`libNbtAndroidAuto.so`, `src/idrive/aa_loader.c`: C, no library named, 11 libc functions), which loads the real plugin (`libNbtAndroidAutoMain.so`) from slot A or B (`NbtAndroidAutoRT/slot-a`, `slot-b`: each a complete version, the programs and `boot.sh` included; settings shared). The slot file names the slot; a slot with the mark `unproven` is not started (set by the loader before loading, removed by the plugin after 2 minutes and by nbt_reset before our reboots; set by the installer while it writes a slot), the other one is, or nothing. Once per version (2026-12-11, user: a start cut short by the car going back to sleep took the slot away, the menu entry was gone): after its first 2 minutes the plugin leaves `proven` in the slot and the loader no longer sets the mark for it; the installer removes `proven` when it writes the slot. The manifest's XML / texts paths go through the loader's RAM link `/fs/ram3/nbt-aa-slot`. A USB stick with `disable_aacp.txt` at its root overrides everything: nothing is loaded while it is in (the file only looked for, nothing written). `boot.sh` checks `disabled` first, before the link for natp. Emulator 2026-12-06: slot A loaded, the fallback from a marked slot B, and the stick (iDrive ran on without our app) |
| Stability notice | 2026-12-11 (user): during a new version's first 2 minutes (the check above) a red box at the bottom of the screen, over iDrive and over the phone's picture: "Checking new version for stability (m:ss)... Please do not turn off or reboot the system, lock the vehicle, or turn off the engine, if running!", counting down; then 10 s in green "Successfully validated...". The plugin writes `/fs/ram3/nbt-aa-notice`, `nbt_decoder` draws it (docs/DECODER.md "Stability notice"): into its subpicture, and over iDrive its window cut to the box (`setViewport`, from the NBT project's main-menu badge), on a car stream set up at boot by a black picture (native_service starts `nbt_decoder` after iDrive is ready, only during a check); its font is a file in the slot (`nbt_notice.font`), read only during a check. Emulator 2026-12-11: the box through the GL bridge's overlay (`scripts/emulator/notice_emu.c`). Not car-tested: docs/CAR_INPUTS.md `stability-notice` |
| Settings > About | 2026-12-06 (user), shorter 2026-12-07: in grey "NBT AACP, CarPlay and Android Auto for BMW NBT", "© 2026 Valentin Radu. All rights reserved.", the link and "This is free software, non-commercial use only."; then each slot's version, "Slot A: 2026.12.07.17-b345a1ff+CLEAN (in use)", "(broken)" at the end for a marked one (the package version alone since 2026-12-07: the GitHub build's name, `+CLEAN` or `+DIRTY`; no install date) (free text, raDataModels: English only); one button, "Reboot and use slot B" (A when B is in use; page 53 asks; the slot file is written and that slot's mark cleared when the reboot starts), greyed out while that slot is empty |
| Night mode | "Color scheme" in Advanced (2026-12-06): Day / Night force it; Automatic follows the headlights (this NBT has no day/night car data): iDrive car data `controls.headlights` goes to `/fs/ram3/nbt-aa-headlights`, headlights on = night. Android Auto: its night mode (checked every second). CarPlay (new 2026-12-06): `setNightMode` on the event connection, when it is up and on every change, with the automatic UI / map appearance declared in `/info`, as ChairPlay does (not car-tested here; CAR-INPUT cp-night-mode) |

### Session stages (user 2026-12-07)

While a session is set up, the main page shows what is being done, in place of the status line, on two lines (English
only; wrapped at 30 characters, the most a line shows after iDrive's element at its start), so a session that does not
come up shows where it stopped. `/fs/ram3/nbt-aa-step` holds one line, replaced at each stage; `ready` once the first
picture has arrived, and the page then shows "Device connected". native_service removes it when its state leaves the
session (no phone, draining, stopped). The plugin shows it only while native_service's state is connecting, starting or
running; otherwise label 41 shows the status as before and the second line stays empty.

| Who | Stages |
|---|---|
| native_service | iPhone found / Wireless / Android Auto: starting the picture decoder; CarPlay: starting / Wireless: starting CarPlay; Android phone found: switching to Android Auto; Android Auto: connecting |
| nbt_carplay, wired | starting (the authentication chip), waiting for the iPhone on USB, switching the iPhone to CarPlay mode, connecting to the iPhone ("Tap Trust on the iPhone" while the iPhone asks), the iPhone is checking the car (identification and authentication), waiting for the iPhone to connect (over the USB network), securing the connection (AirPlay pairing), waiting for the picture, ready (first frame) |
| nbt_carplay, wireless | connecting to the bridge board, waiting for the bridge board, bridge board ready (Wi-Fi "..."), waiting for the iPhone over Bluetooth, iPhone on Bluetooth, iAP2 link, identification and authentication, iPhone joining the Wi-Fi, iPhone connected, AirPlay pairing, setting up the screen, waiting for the picture, ready |
| oneplus_native (Android Auto) | version exchange, TLS handshake, service discovery, opening the channels (the NBT-AAD core: `patches/nbt-aad-session-steps.patch`), waiting for the picture (video configuration), ready (first frame) |

nbt_carplay's stages only go forward (`cp_step` in `src/carplay/cp_util.c`: iAP2 runs again inside the AirPlay tunnel
after the screen is up). Each stage is also in the program's log (`step:` / `AA_STEP` / `[native] step:`). Emulator
2026-12-07: all stages shown (the emulator plays them, docs/DEVELOPMENT.md); not car-tested.

## Controller and steering wheel (nbt_knob)

`nbt_knob` only listens on MOST, so iDrive always sees every key; the fixes steer iDrive with injected controller
messages instead of blocking keys. The controller tricks act only while a phone session runs and the picture is on
screen.

| Input | Behaviour now |
| --- | --- |
| Tilts | Go to the phone only: the hold state is iDrive's TerminalUI page in full screen (2026-11-28), which keeps them from iDrive (the earlier tilt right / BACK tricks sent to iDrive are gone) |
| BACK | Short press: the phone (sent on the release; without a session, on the main page in full screen, iDrive's as a long press). Held 700 ms (`NBT_BACK_LONG_MS`): iDrive's BACK; the picture hides, the page goes back to normal view and nbt_knob sends BACK to iDrive again |
| BACK held elsewhere | 700 ms: brings Android Auto / CarPlay to the front from any screen ("Hold BACK to show"; iDrive acts on BACK only on the release) |
| OPTION | Hides the picture; iDrive opens the hold page's option panel ("CarPlay" / "Android Auto") with "CarPlay Settings" / "Android Auto Settings" (plain "Settings" without a phone), which also has "Connect automatically" and "Listen to ..."; BACK there goes back to the picture |
| MENU | Hides the picture; the full screen page keeps MENU from iDrive, so the page goes back to normal view and nbt_knob sends MENU to iDrive again once the driver's MENU is released |
| COM, MEDIA, NAV | Hide the picture at once and stay with iDrive (NAV no longer brings Android Auto up, 2026-11-28: iDrive acts on the press, so a long NAV cannot be ours) |
| Wheel roller | Up = NEXT, down = PREVIOUS (2026-12-03, as the cluster's track list; the other way round 2026-11-28 to 12-03), push = PLAY_PAUSE on the release, only while the source is AUX (`NBT_WHEEL_AUX_ONLY`). With CarPlay a push shows the track list in the cluster (turns select, a push acts); a long push opens the cluster's overlay menu; the double push is gone (2026-12-03, [CLUSTER-LISTS.md](CLUSTER-LISTS.md)) |
| Roller at start | The first status after start (`ff`) is ignored; only `80` / `7e` count as steps (fixed a one-time song skip at boot) |
| Phone button | Roller and push stay with iDrive's contact list until 4 s without a turn (`NBT_LIST_HOLD_S`) |

## Audio source (MOST ConnectionMaster)

`nbt_knob` reads and switches the car's audio source directly, through the source master at MOST address 100E
(FBlock 03, the ConnectionMaster).

**Android Auto sound over USB (car-tested 2026-11-18 on `f6`):** the phone's media, navigation prompts and system
sounds come over the Android Auto connection (CarPlay's the same way, `cp_audio`) and are mixed at 48 kHz stereo (media
turned down under prompts, acks once played). Since 2026-12-06 (user; OrpheeGT's finding) the mix goes into io-amp input
`input_multich_0`, which plays as main source **`f3`**, iDrive's Online Entertainment 1: 8 channels, 16-bit, 44.1 kHz
(left on channel 0, right on 1, zeros on 2..7; one linear 48 -> 44.1 kHz step at the output), 4096-byte buffers, 11 in
flight (about 64 ms, as before; 3 if the input refuses 11). Only the first program to open that input is heard, so it
is opened at the session start and kept open, and `nbt_knob` asks for `f3` only once `/fs/ram3/nbt-aa-out-open` exists
(at most 3 s). Why: cars with rear-seat screens refuse `f6` (it belongs to the rear there; GitHub issue #73: no music).
This car accepted `f3` on 2026-11-18 without Online Entertainment coded; whether the 8-channel sound plays smoothly, and
what iDrive shows as the source, is still to be tried in the car. Until 2026-12-06: `input_stereo_1`, 48 kHz stereo,
main source **`f6`**, which the amplifier builds without a medium; iDrive kept it, showed a globe with a music note as
the source and left the steering wheel to us. `f3` is the Android Auto source: play or "Play audio from ..." switches
to it, leaving it pauses the phone, the rocker goes to the phone only on `f3`; choosing it in iDrive (cars with Online
Entertainment coded have its row in Multimedia) brings the picture up (`NBT_AUX_OPENS_AA`). By default, both CarPlay
and Android Auto mix navigation prompts on top of music on `f3` (smoothly ducking music to 25%), and use interrupting
connection **`b8`** on `input_stereo_3` while another car source plays; ticking **Always mute audio when announcing
navigation** (`prompts-mute`) routes prompts over `b8` on `f3` as well so music is muted instead. iDrive's AUX stays factory. The file `media-jack` in `/var/opt/hmi/data/rw/NbtAndroidAutoRT` brings
back the cable setup (no media channel, the Android Auto source is AUX, choosing AUX opens Android Auto). Prompts
while another source plays (radio, Bluetooth, AUX, none) go into `input_stereo_3` instead, and `nbt_knob` builds
connection **`b8`** (the browser, interrupting) for them: the main source is muted while the prompt plays, then `b8` is
removed 0.8 s after it (like traffic news). Flag file `prompts-off`: prompts only on Android Auto's source.
Both inputs are written in 4096-byte packages (21 ms, three queued) by writer threads at priority 21 (`NBT_A2I_PRIO`); the writer sleeps until a package is due instead of
polling every millisecond (1024-byte packages are the fallback; env `NBT_A2I_BUF`, `NBT_A2I_PACKAGES`).

**Car microphone (2026-11-20, not yet car-tested here):** when the phone opens the microphone (Google Assistant,
voice search; channel 14, already offered by the NBT-AAD service discovery), `aa_mic` captures from the car's audio
manager through the A2I client: endpoint `/output_multich_0`, 22050 Hz, 4 channels, 16-bit. Channels 0 and 1 are
averaged, interpolated to 16 kHz mono, amplified x4 (`NBT_MIC_GAIN` 1..16) and sent in 16 ms chunks until the phone
closes the microphone. No echo cancellation (the phone turns its own sound down while the Assistant listens).
`NBT_MIC=0` turns it off; `NBT_MIC_ENDPOINT` / `NBT_MIC_RATE` / `NBT_MIC_CHANNELS` select another endpoint. Each
capture ends with an `AA_MIC ... closed` line in the session log with the level (peak and RMS), so silence can be told
from speech. A long press (0.75 s or more) of the steering-wheel voice button starts the Assistant while Android Auto
is on screen (`nbt_knob`, NBT-AAD's code, sends the phone key 84 on release; `native_service` sets
`NBT_PTT_ASSISTANT=1`, `=0` leaves the button to iDrive). A short press stays with BMW's voice control.
From the phone's voice session start to its end (the session marks it with `/fs/ram3/nbt-aa-voice`, patch
`nbt-aad-aa_session-voice-session`), while another source plays (radio, Bluetooth, ...), `nbt_knob` builds connection
`b8` as for a prompt: that source is muted while the Assistant listens, thinks and answers, however long that takes.
A short press (BMW's voice control) while Android Auto's source plays and the phone plays pauses the phone; it plays
again when Android Auto's source, muted by the dialog (state `04` in the 100E table), plays again, or after 4 s if the
dialog never muted it. Leaving Android Auto's source in between drops the resume.
A call made or answered in iDrive (connection `090` in the 100E table, `093` presumably for a second phone) pauses the
phone if it plays on Android Auto's source; it plays again once the table has had no call connection (nor another
interrupting one) for 2 s, so ringing and picking up count as one call (`NBT_CALL_PAUSE=0` off).
With CarPlay, the iPhone's own calls are left to the iPhone (it pauses and resumes its music itself); only a call of
another phone on the car's telephone (no call reported by the iPhone 1.5 s after `090` / `093` came) pauses CarPlay
(explicit Pause 127, Play 126 afterwards). If the iPhone does not resume its music 2 s after its own call (the YouTube
app sometimes does not), `nbt_carplay` sends an explicit Play, once more 2 s later, when the music played as the call began.
iDrive's call screens: a call (connection `090`, `nbt_knob` marks it with `/fs/ram3/nbt-aa-call`) that starts while
Android Auto is on screen, or left it less than 3 s before, is over Android Auto until 6 s after it ends. Meanwhile our
page losing the focus for 1 s is one of iDrive's call screens; iDrive ignores our focus events while it is up, so
`nbt_knob` sends one NAV to iDrive (as the driver's NAV, which worked) and the show request follows (at most every
3 s). An iDrive key leaves iDrive on screen for the rest of the call.

| Function | How |
| --- | --- |
| Read the source | Notification registration at 100E (`03/00 fkt 001`); 100E answers at once and on every switch with `fkt C03`: `00 00`, then {id (2 bytes), state} per connection. The source is the first main-source entry (`f6` Android Auto, `bb` AUX, `c7` Bluetooth, `01` radio, ...); an empty table (CD/DVD without a disc) = none. A plain Get is refused |
| Switch the source | `03/00 fkt 053` (BuildHighSyncConnection) to 100E with {request number, connection}; `fkt 054` removes one |
| Leaving Android Auto's source | Sends PLAY_PAUSE (85) to the phone if it is playing (`NBT_AUX_PAUSE`); keys 126 / 127 are not used, they dropped the session |
| Back on it | Sends PLAY_PAUSE again if the pause was ours (`NBT_AUX_RESUME`) |
| Phone starts playing | Switches to Android Auto's source if it is not active (`NBT_PLAY_AUX`) |
| Our source chosen in iDrive | Brings Android Auto / CarPlay to the front (`NBT_AUX_OPENS_AA`, on since 2026-12-06): `f3`'s Online Entertainment row (cars with it coded), or AUX with `media-jack` |

`NBT_AUX_SOURCE` is Android Auto's source: `f3` by default (`f6` until 2026-12-06), `bb` (AUX) with `media-jack`.

The phone's playing / paused state comes from the session: a small NBT-AAD core patch
(`patches/nbt-aad-aa_session-media-state.patch`) writes it to `/fs/ram3/nbt-aa-media` (2 = playing, 3 = paused).

## Connection, USB, service and decoder

- **Decoder audio bug:** `NmeCmdLine -a0` set `Audio/Enable=0` in io-nme's one global option set, so every source
  iDrive started afterwards (Bluetooth, AUX) had no audio until an HMI reboot. The decoder no longer passes `-a0`, and
  saves and restores the options it changes (`nme-options.saved`, cleared at boot).
- **Reconnect:** after each failed attempt the service resets the phone's USB connection; "Reconnect" is asked for
  only after 3 resets. Not when the device left by itself after the session (gone, normal mode or another address):
  a wireless Android Auto adapter does that while it connects the phone (2026-11-24, [WIRELESS.md](WIRELESS.md)).
- **Phone claimed by another program (not car-tested):** a program that needs the phone itself (a phone updater, a log
  transfer over USB) writes its pid to `/fs/ram3/nbt-phone-claim` and removes the file when it is done. While that
  process lives, native_service starts no session, ends a running one (Android Auto or CarPlay) and never resets the
  phone; a session ended this way is not a failed attempt. Its state is `phone_claimed`, the page says "Phone used by
  another app". A file whose process is gone is removed.
- **Phone certificate:** any certificate from the phone is accepted, logged in the session log (2026-11-24: a
  wireless adapter sends one that expired in 2022).
- **Wireless CarPlay (2026-11-24):** a Radxa ZERO 3W on the USB port (1d6b:0104) starts `nbt_carplay --wireless`;
  the board relays the iPhone's Bluetooth iAP2 and bridges its access point to the NBT; sound over Wi-Fi as AAC-LC /
  Opus (FAAD2, libopus) ([WIRELESS-BRIDGE.md](WIRELESS-BRIDGE.md)).
- **Wireless CarPlay pause, next, previous:** while music plays, these keys drop the music already queued and what
  the iPhone still sends of the old track, so the change is heard when the key is pressed (wired unchanged).
- **Service log:** native_service writes to `/fs/ram3/nbt-aa-native/native.log` (before: nowhere), also in the
  installer's diagnostic zip.
- **Driving side (2026-12-03, not car-tested):** CarPlay's dock and Android Auto's rail go to the driver's side.
  native_service decides it before every session: `NBT_DRIVE_SIDE=left|right` in its environment, the package file
  `drive-side` (`left` / `right`), the car (`/fs/ram3/nbt-aa-drive-side-car`, nothing writes it yet: where the car keeps
  it is still to be found, [CAR_INPUTS.md](CAR_INPUTS.md#drive-side-source)), else left, logged as `[native] driving
  side`. It goes to nbt_carplay (`/info` `rightHandDrive`), to the Android Auto core (service discovery field 6, the
  driver's position, core patch `nbt-aad-sdr_builder-driver-position.patch`, `NBT_DRIVER_POSITION`; the session log
  says `[SDR] driver position`) and to `/fs/ram3/nbt-aa-drive-side` for nbt_decoder's overlays.
- **Service restarts:** `nbt_decoder` outlives them (its car stream works once per boot); when it has to be started
  again, iDrive's page asks for a system restart ([DECODER.md](DECODER.md)).
- **Bluetooth audio while Android Auto runs:** `accessory_window` covers the MTP module `iofs-pfs.so` instead of
  `io-fs-media`, which Bluetooth audio needs.
- **USB reads:** a session's USB read waits 8 s instead of 2 s (the session's own 5 s silence rule decides), and
  failed transfers are logged as `AA_USB_IN/OUT_FAILED`.
- **Phone keys:** the session lets the media keys 85, 87 and 88 through to the phone.
- **Hardware decoding (opt-in):** the flag file `/var/opt/hmi/data/rw/NbtAndroidAutoRT/hwdecode` makes the decoder use
  `NmeCmdLine -wd 1` instead of software decoding, from the next session on. Off by default: on 2026-11-10 it gave
  seconds of delay.

- **Video flow control:** the phone's video frames are acknowledged only once they are written to the decoder FIFO or
  dropped, so the phone stays at most its window of 10 frames ahead of the decoder instead of filling the queue
  (`patches/nbt-aad-aa_session-video-acks.patch`; a frame not taken within `NBT_AA_VIDEO_ACK_FORCE_MS`, default 1500, is
  acked anyway; `NBT_AA_VIDEO_ACKS=0` = ack on arrival as before).
- **Decoder mode (default):** `nbt_decoder` decodes the picture with FFmpeg 2.8 (H.264 only, with its SIMD assembly)
  and shows it through the car's own video library in iDrive's EARLYVIDEO window, instead of fifo_http + Cinemo +
  nbt_hwvideo (Cinemo needs ~45 % CPU for ~28 fps; with the USB sound it fell behind and the picture lagged). Used
  whenever `nbt_decoder` is installed; `decoder.off` = the old path. Full width, or with `split800` 1:1 in an 800x480
  window. 60 fps by default: asked from the phone (`NBT_VID_FPS`, core patch `nbt-aad-sdr_builder-video-fps.patch`)
  and set for the car's stream; `decoder.30fps` = 30. Car: ~7 ms decode, ~13 ms upload per picture. Details, settings, the car's video interface and the FFmpeg build:
  [DECODER.md](DECODER.md).

## Build, tools

- `build_all.py` also builds `nbt_reset` and the test tool `nbt_key`, applies the new core patch, and deletes the VM
  build folder after fetching. The payload ships `nbt_reset`; the installer creates every target folder first.
- `nbt_key`: `--watch`, `back`, `source`, `cm <fkt> <op> <bytes>` (see [WORKFLOW.md](WORKFLOW.md)).
- `scripts/nbt_reset.py`: reboot the head unit from a laptop over ENET (UDS 11 01 through the gateway, no login). It
  does not log in, so it cannot remove the running slot's mark: a reset from it within 2 minutes of iDrive's start
  marks the slot.
- The installer (2026-12-06): installs into a slot (default the one not running, `--slot a|b`, the window's Slot
  field), the mark first and the slot file last; removes files of an older version from the slot; swaps the loader
  and the manifest in together (`NbtAndroidAutoRT/plugin.new`); the first install moves the old layout's programs out
  of the package folder. `make_payload.py`: `slot/`, `plugin/`, `rt/`, manifest `layout: slots`.
- `build_all.py` compiles with the QNX SDP 6.5.0 Windows toolchain in `local/QNX650` (`scripts/build_qnx.py`; no QNX
  VM any more, CI on a Windows runner); `--install` installs and reboots the car.

## Logs (2026-12-07)

The head unit restarted on 2026-12-07 (a crash of the NVIDIA graphics driver, see
[DECODER.md](DECODER.md#graphics-driver-crash-2026-12-07)) and the session's logs, in RAM, were gone with it.

- **Version line:** every log native_service starts begins with one line: the log's name, the date (UTC), the package
  version and slot (`=== carplay-2.log 2026-12-07 10:29:19 UTC, version 2026.12.07-93d276ab+DIRTY (slot-a): ./nbt_carplay
  --wireless`); native.log and `nbt-aa-boot.log` start with the version too. boot.sh reads it from the slot's
  `version` and hands it on (`NBT_AA_VERSION`, `NBT_AA_SLOT`).
- **Persistent logging** (Advanced > Logging, off by default, user 2026-12-07): boot.sh, at each start of the service,
  turns the package's `logs` over into `logs.prev` first (until then after native_service had started) and, with
  `session-logs`, has native_service (`NBT_AA_LOG_DIR`) write the session programs' logs (`carplay-N`, `nbt_decoder-N`,
  `capture-N`, `decoder-N`, `hwvideo-N`) and native.log straight into `logs`, line by line, so they reach a crash
  (the file system holds back about the last 2 s). Before each session log is opened, `logs` and `logs.prev` are
  kept under 20 MB: the oldest session logs go, `logs.prev`'s first, never the newest of a kind (it may still be
  written). A CarPlay session writes about 4 KB a minute (car 2026-12-03). `/fs/ram3/nbt-aa-logging` says it runs at
  this start. restart.sh's snapshot looks in both places; "Save diagnostic logs" takes `logs` and `logs.prev` as
  before. Tested on Linux (the placement, the line, the trimming) and in the emulator (the page); not car-tested.
- **Copies when the state changes** (persistent logging off): CarPlay's logs (`carplay-N`, `nbt_decoder-N`) are copied
  to `logs` as `carplay-last.log` / `nbt_decoder-last.log` too; until 2026-12-07 only Android Auto's were, so nothing of
  a CarPlay session was kept.
- **The head unit's own crash files** survive a restart in `/var/dump` (BMW's `dumper` and its collector): a crashed
  program's core, the system log taken at that moment (`sloginfo_<program>.txt`), the NVIDIA channel dumps and the
  watchdog's report (`wd_err_x86_<pid>.log`); see [WORKFLOW.md](WORKFLOW.md#logs-on-the-car).

## Open issues

- Occasional drops mid-session: the phone goes silent for 5 s and the session reconnects. Seen while running on
  battery; cause not yet found.
- A OnePlus 7 Pro on Android 11 never answers the first protocol message; needs the phone's own log.

## iDrive pages (2026-12-04; the menu of 2026-11-27 before)

A long BACK or "Open when connected" (ConnectedDrive -> **CarPlay / Android Auto** 2026-12-04 to 12-06, Multimedia before) opens the main page directly (user 2026-12-04: no menu page in between, so no flash of it): iDrive's TerminalUI page, always in full screen (one look for every status): the picture while a session runs, else the connection status ("Device connected" once a session's first picture has arrived; while the session is set up, its stage on two lines, English only, user 2026-12-07: see "Session stages" below) and under it "Press OPTION for CarPlay Settings." and "Hold BACK to go to previous screen in iDrive." (2026-12-06) (Android Auto / both, by the phone). OPTION there opens the settings. The page titles read **CarPlay** or **Android Auto** while such a phone is connected; the entry itself keeps its name (changed at run time, it broke start at boot). Settings are flag files in the package
(`/var/opt/hmi/data/rw/NbtAndroidAutoRT`); `*` = applies after a reboot, everything else at once.

| Item | Flag | Default | Read by |
|---|---|---|---|
| Settings > Connect automatically when a device is plugged in | `gate-on` when unticked | ticked | native_service before every connection; nbt_knob (unticked: the session started because the driver opened the page, so "Open when connected" does nothing) |
| Settings > Listen to CarPlay / Listen to Android Auto (by the phone; the only text that follows the phone, user 2026-12-06) | - (`/fs/ram3/nbt-aa-listen`) | - | nbt_knob: the source to Android Auto's / CarPlay's and play; ticked while that is the source, greyed out without a session |
| Settings > Resume playback when coming back (user 2026-12-08) | `resume-back-off` when unticked | ticked | nbt_knob (`resumeBackIfNeeded`): remembers whether CarPlay / Android Auto was playing on its audio source when leaving its screen; if so, returning to CarPlay / Android Auto switches the audio source back and resumes playback (not during a call) |
| Settings > Hold BACK button to open CarPlay / Android Auto | `hold-back-off` when unticked | ticked | nbt_knob, every BACK press: a long BACK on an iDrive screen opens the page, also without a session (2026-12-06; the request says `back`, which the plugin opens without a session) |
| Advanced > (grey note) Options marked * apply after a reboot (last entry) | - | - | Advanced: the rows that open a page first (the selection rows, the redirected buttons, then Logging, the last before the checkboxes, user 2026-12-07), then the checkboxes, Reboot last (the first selectable row gets the focus); the pages they open repeat the row's question in grey at the top (user 2026-12-06) |
| Advanced > Open when connected: Never / At startup / Always | `open-on-connect` = `never` / `always` (none: At startup) | At startup | nbt_knob, at each session start (native_service's `session=` number, taken once, kept in `/fs/ram3/nbt-aa-session-done`): the show request at every session (Always) or at the first one of a boot (At startup, as "start at boot" did) |
| Advanced > Resume playback when connected | `resume-off` when unticked | ticked | nbt_knob, at each session start: the car's source goes to CarPlay's / Android Auto's and the phone plays, as "Play audio from ..." does (never a pause); not while a call is up |
| Advanced > Hold voice button for Siri / Android assistant | `voice-off` when unticked | ticked | nbt_knob, each long press of the steering wheel's voice button: unticked, the long press stays with iDrive's voice control |
| Advanced > Audio gain: -24 .. +24 dB (a gauge since 2026-12-08: press, turn to hear changes in real time via `changeAction` 1111, press again or BACK to commit; its text updates live) | `audio-gain` = the dB (none: 0 dB); `/fs/ram3/nbt-aa-gain` while scrolling | 0 dB | Android Auto's `aa_media_out` (thread) and nbt_carplay's `cp_audio` (watch thread): polls `/fs/ram3/nbt-aa-gain` every 50 ms for real-time preview while scrolling (falling back to flash `audio-gain` every 1 s). The mixed output (media and prompts, not calls) uses pure linear scaling below/at 0 dB (bit for bit at 0 dB since 2026-12-13) and a stereo-linked 2-band LR2 (250 Hz) loudness maximizer above 0 dB (2:1 per-band compression + smooth tanh saturation + -0.34 dBFS ceiling, 20 ms gain smoothing) so every +3 dB step audibly boosts mastered music without bass-on-vocal intermodulation or clipping |
| Advanced > Driver side: Automatic / Left / Right | `drive-side` = `left` / `right` (none: Automatic) | Automatic | native_service before every session (CarPlay's dock, Android Auto's rail, the overlays); Automatic = left until the car's driving side is known (CAR-INPUT drive-side-source) |
| Advanced > Color scheme: Automatic / Day / Night | `color-scheme` = `day` / `night` (none: Automatic, by the headlights) | Automatic | Android Auto's session (night mode, every second); nbt_carplay (`setNightMode`, every second) |
| Settings > Display Trip / Vehicle overlay | `panel-at-start` | unticked | nbt_decoder, every session start; the plugin also shows / hides it at once (`/fs/ram3/nbt-aa-panel-off`) |
| Advanced > Use entire display width for CarPlay / Android Auto * | `split800` when unticked | ticked | boot.sh |
| Advanced > Decode picture from device in software * | `decoder.sw` | unticked | boot.sh |
| Advanced > Limit display rate to 30 FPS * | `decoder.30fps` (the phone is asked for 30 fps) | unticked | boot.sh |
| Advanced > Show frame rate overlay | `decoder.showfps` | unticked | nbt_decoder, every second (shows decoded stream resolution and frame rate on one line, e.g. `1280x720  55 fps`, `1280x480  30 fps`) |
| Advanced > Show volume changes in CarPlay / Android Auto | `decoder.novolume` when unticked | ticked | nbt_decoder, every second |
| Advanced > Always mute audio when announcing navigation | `prompts-mute` | unticked | `aa_media_out` and `cp_audio`, every second: unticked, navigation prompts mix with CarPlay / Android Auto music on `f3` (ducking music to 25%) and use `b8` only when another car source plays; ticked, prompts always route over `b8`, muting CarPlay / Android Auto music as well |
| Advanced > Use large Trip / Vehicle overlay | `decoder.panelsize` = `full` | unticked | nbt_decoder, every second |
| Advanced > Always keep telephone connected via Bluetooth * | `maintain-bt-on` when ticked (`maintain-bt-off` when unticked until 2026-12-03) | unticked (since 2026-12-03, user) | boot.sh, at the next boot (`/fs/ram3/nbt-cp-bt-mode`): unticked, the CarPlay-only call mode (the iPhone's calls through the car's own ring 093 / call 090 connections and natp's NAD links, no Bluetooth) and no natp shim; `cp-tel.off` (or `NBT_CP_TEL=0`) switches the mode off again without reinstalling ([CARPLAY.md](CARPLAY.md#maintain-bluetooth-advanced-and-the-carplay-only-call-mode); 2026-12-03, not car-tested) |
| Advanced > Forward to CarPlay / Android Auto: None (text by the ticks, e.g. "...: MEDIA, TEL") > MEDIA opens current music app / TEL opens Phone app when no telephone in iDrive / NAV opens current navigation app (page 50, renamed 2026-12-08) | `media-to-phone` / `tel-to-carplay` / `nav-to-phone` | unticked | nbt_knob, at each press with a session: the phone's own app at once (Android Auto: its keys MEDIA 65537, TEL 65540, NAV 65538; CarPlay: the Phone app `mobilephone:`, `requestUI` `maps:` / `nowplaying:`, see CAR_INPUTS). TEL is forwarded only when no Bluetooth telephone is connected in iDrive (MOST `50/01..02` `PhoneConnectionStatus`); otherwise TEL stays with iDrive's Telephone menu. iDrive's own jump is undone with BACK, so it stays out of iDrive's history: our page on screen, the plugin sends BACK as soon as our page loses the focus (within 3 s of the key); our page not on screen, nbt_knob watches iDrive's screen (HMIControl GraphicalContext) and sends BACK after the jump, then the show request (no jump within 0.4 s: the show request at once). Emulator 2026-12-06: our page back after 0.21-0.23 s, from the main menu after 0.46-0.56 s, and a long BACK afterwards always landed on the main menu. Until 2026-12-06 TEL waited 1.2 s with our page hidden and NAV took the focus back for 4 s |
| Advanced > BMW app in CarPlay / Android Auto opens button 8 | `bmw-to-fav8` | unticked | nbt_knob, at each press of the car's icon (CarPlay: the BMW icon, `/info` oemIcons; Android Auto: its "exit to car"): ticked, favourite button 8 (whatever the driver put there); unticked, MENU (iDrive's menu). CarPlay's icon: `carplay.oem-icon.png` (PNG, 16..192 px) in the package (from `local/carplay.oem-icon.png` at build time, not committed), else the car's own logo (its iPod logo in `/opt/mm/data/ipodlogo`, cut out and scaled by nbt_carplay), else a plain round icon; `carplay.oem-label` (default "BMW") (2026-12-03, not car-tested) |
| Advanced > Steering wheel button shows Favourites first (greyed out while Bluetooth is kept) | `favourites-first` | unticked | nbt_knob, at each press: with Maintain Bluetooth unticked, the steering wheel's PHONE key shows the iPhone's favourites first in the cluster instead of its recent calls ([CLUSTER-LISTS.md](CLUSTER-LISTS.md); replaces "CALL to CarPlay when BT off", `call-to-carplay`; 2026-12-03, not car-tested) |
| Advanced > Prefer rounded corners in CarPlay / Android Auto (it only changes CarPlay) | `carplay.rounded` | unticked | nbt_carplay, at each connection: ticked, CarPlay's own rounded corners; unticked, square ones (`cornerMasks` in /info, as ChairPlay does; CarPlay only, Android Auto has no such request here; [CARPLAY.md](CARPLAY.md#notes), 2026-12-03, not car-tested) |
| Advanced > Trip / Vehicle overlay position: Right / Left (page 51; a checkbox, "Alternative overlay position", until 2026-12-06) | `decoder.altoverlay` = `left` (none: right) | Right | nbt_decoder, every second: the trip box at the right or left edge, the driver's choice (the steering wheel's side does not move it); when the phone's navigation bar (CarPlay's dock, Android Auto's rail) runs down that side, next to the bar instead, 33 px into its assumed width and 128 px lower (the user's place from the car, 2026-12-03). Until 2026-12-06 the default was the edge away from the bar and the checkbox the place next to it |
| Advanced > Restore audio source when disconnected | `restore-source-off` when unticked | ticked | nbt_knob: when a session ends while Android Auto's / CarPlay's source still plays, the source the session started on comes back (radio, Bluetooth, AUX, ...; none: Android Auto's source is removed). A drop of less than 5 s is the same session |
| Advanced > Hide CarPlay / Android Auto picture (debug) | `decoder.debuginteraction` | unticked | nbt_decoder (every second): the picture stays hidden (session, sound, input go on), to watch what iDrive does on our pages |
| Advanced > Logging > Enable persistent logging * (page 56, user 2026-12-07) | `session-logs` | unticked | boot.sh, at the next start of the service: the session programs' logs on storage instead of RAM (see "Logs" below). Under the box, in grey, while logging is on or was on at this start: "Logging since the last start" / "starts after a reboot" / "stops after a reboot", the sessions logged (CarPlay's and Android Auto's session logs in `logs` and `logs.prev`), the space the two folders take of the 20 MB, and the free and whole size of the storage they are on (English only; read when the page opens and after each tick). Emulator 2026-12-07: both cases (on at the start: the lines, then "stops after a reboot" when unticked; off: no lines, "starts after a reboot" when ticked). Not car-tested |
| Advanced > Android Auto DPI: 100 .. 200 (a gauge, 2026-12-08: press, turn, press again or BACK) | `interface-dpi` = the DPI (none: boot.sh's) | 150 DPI (boot.sh: 140 in the classic picture mode, or `mode.dpi` / `vid.dpi`; written to `/fs/ram3/nbt-aa-dpi-boot` for the gauge) | native_service before every Android Auto session (`NBT_VID_DPI`: the density in the service discovery, which the phone takes only when it connects). A change during an Android Auto session (also by Reset) makes the plugin write `/fs/ram3/nbt-aa-reconnect`: native_service ends the session (ByeBye) and resets the phone's USB port, so it connects again with the new DPI (a few seconds without picture and sound; not counted as a failed attempt). CarPlay takes no DPI: the iPhone is only told the screen's physical size, which changes nothing on iOS 18.6 (ChairPlay) |
| Advanced > Reset (moved from Settings above Reboot, 2026-12-08) | removes all of the above, the selection files included (and the older `anamorph`, `center800`, `classic`, `decoder.hw`, `start-at-boot.off`) | - | - |
| Advanced > Install update from phone (pages 58 / 59, biofotis 2026-12-18) | - | - | page 59's focus starts the running slot's `nbt_phone` (the guards of Reboot's: not in the first 30 s, page 58 opened within 2 minutes): it claims the phone (`/fs/ram3/nbt-phone-claim`, native_service steps aside), switches it to the NBT Updater app (`android/`) and installs the release the app sends into the slot not running, as the PC installer does (`src/android_auto/phone/phone_update.c`). Its progress on page 59 (English only), its log `/fs/ram3/nbt-phone.log`. Not car-tested |
| Advanced > Reboot | - | - | nbt_reset: UDS 11 01 to the head unit's own diagnostic server, `127.0.0.1:6801` (since 2026-12-07; through the car's gateway before, whose address had to be stored and searched for). Its log: `/fs/ram3/nbt-reboot.log` |

Checkboxes are raActions with raBoolModels (`PluginApp::addHandler(action, delegate)`, libAppFramework); not yet tried
in the car as of this commit.

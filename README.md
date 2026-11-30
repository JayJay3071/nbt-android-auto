# NBT Android Auto

[![CI](https://github.com/mbalous/nbt-android-auto/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/mbalous/nbt-android-auto/actions/workflows/ci.yml)

Wired Android Auto for the original BMW NBT head unit, using its existing display, audio system and iDrive controller.
No separate Android Auto interface is needed. NBT Evo and CIC are not supported.

> **Experimental:** This merged build has had limited parked testing. Projection, knob input and wired audio worked
> after a cable swap, but full vehicle testing is still pending. Host CI does not verify QNX compatibility or vehicle
> safety. Read the [disclaimer](#disclaimer) before installing.

[Video of an earlier prototype](https://www.instagram.com/reel/DfkW1wYsB__/) ·
[Vehicle test notes](CAR-TEST-aa-dev.md) · [Changelog](CHANGELOG.md)

## What works

- **Video:** with `nbt_decoder` installed (the default), the picture is decoded with FFmpeg and shown through the
  car's own video path: the phone draws for the 1280×480 display, shown 1:1, up to 60 fps. CPU or the car's hardware
  decoder (iDrive setting). Without it, 800×480 through the stock Cinemo path with full-width and 16:9 modes. See
  [docs/DECODER.md](docs/DECODER.md).
- **Controls:** turn, tilt and press the iDrive controller to navigate; BACK goes back. NAV short press brings Android
  Auto forward and, when already open, switches to its audio or toggles playback.
- **Audio:** USB audio uses the `f6` source by default. Navigation prompts and Assistant answers play over the radio,
  which carries on afterwards. A call in iDrive pauses the phone's music and resumes it afterwards.
  JayJay3071's alternative (optional build, see [installer/README.md](installer/README.md)): the music as an Apple
  entry "Android Auto" under Multimedia with title, cover and skip keys ("iPod over Bluetooth", phone on USB and
  Bluetooth).
- **Car microphone:** Google Assistant hears the car's microphones (`NBT_MIC=0` turns it off). Long press of the
  steering-wheel voice button starts the Assistant; a short press stays with BMW voice control.
- **Navigation:** a compatible 6WB cluster can show Google Maps guidance, including arrows, distance and street names.
  BMW navigation takes priority. Lane display has not yet been confirmed with a real phone.
- **Windscreen HUD** (car with an M cluster, which shows no guidance itself): the turn arrow, distance and street
  name of Android Auto's navigation appear in the HUD. After one route started in iDrive (it is learned), `nbt_cluster`
  starts and stops a short route itself after every boot, so the HUD works without opening iDrive navigation.
  Car-tested on one car (F07). Details: [docs/CLUSTER-HUDTERMINAL.md](docs/CLUSTER-HUDTERMINAL.md).
- **Car Panel (optional):** a second entry **Multimedia → Car Panel** with the car's live data and a **fault code
  reader** that needs no OBD or ENET adapter for the head unit and the engine computer. Off unless ticked in the
  installer (`--carpanel`). What it can and cannot do: [docs/CARPANEL.md](docs/CARPANEL.md).
- **Trip computer widget** (decoder mode): a small box over the picture with trip and car data.
- **Volume indicator** (decoder mode): iDrive's own volume bar is hidden behind Android Auto, so a small bar with the
  car's volume shows at the top for 1.5 s after each change.
- **CarPlay (experimental, not built by default):** the `nbt_carplay` code is in the repository but not part of the
  installed package. See [docs/CARPLAY.md](docs/CARPLAY.md).
- **iDrive menu:** **Multimedia → Android Auto** shows status, opens the session, picture, decoder and widget
  settings, and offers service and system restart. An optional setting brings Android Auto forward at boot.
- **Recovers by itself:** unplug and replug, ignition off and on, service restarts.

The controller has noticeable video-buffer delay. Its bridge cannot stop iDrive from receiving the same events, so
right tilts can also affect the factory split screen. For an uninterrupted picture, turn off the factory split screen
in iDrive's OPTION menu and select **Full width** on the Android Auto page.

The optional browser audio route and source switching still need vehicle testing. USB audio failures can cause the
next session to fall back to Bluetooth. Software volume on `f6` may be attenuated again by the car; see
[configuration](#configuration-and-diagnostics). Phone calls still go over Bluetooth.

## Requirements

- Original BMW NBT, not NBT Evo or CIC.
- SSH root access to the head unit.
- Linux or WSL laptop connected to the car by ENET; the usual NBT address is `169.254.199.99`.
- Android phone and USB cable.

### Enable SSH

Stock NBT does not accept SSH logins. The developer used FeatureInstaller to unlock it; this can take several attempts
and may report an error even when it succeeds. Check with `ssh root@169.254.199.99`. The default root password is
`ts&SK412`.
Another way that worked for a community member: the
[Enable SSH guide on Bimmerfest](https://www.bimmerfest.com/threads/enable-ssh.1495527/).

Alternatively, follow the [serial-port SSH guide](docs/SSH-ACCESS-SERIAL.md). Unlocking SSH changes the head unit's
configuration and is at your own risk.

If you type commands on the head unit yourself: do not run `/sbin/shutdown` there. On one car it left the head unit
unable to start until the car battery was disconnected. To restart the head unit, use *Restart NBT* on the page or in the installer (see
[src/idrive/reboot/README.md](src/idrive/reboot/README.md)). The installer and this project's programs never run that
command.

## Install

If upgrading from a version before the executable rename, uninstall the old package and restart iDrive first. The
installer does not migrate old files.

1. Build a payload in the QNX VM using [the development guide](docs/DEVELOPMENT.md), or unpack a matching Python
   payload archive. Check [Releases](../../releases) for availability; older upstream releases do not contain this
   merged version. No prebuilt release of the merged version is currently available.
2. Connect ENET, switch on the ignition and install the Python dependency:
   ```sh
   pip3 install "paramiko>=3.4,<4"
   ```
3. With `installer/payload/` present, run the GUI or CLI:
   ```sh
   python3 installer/nbt_aa_installer.py
   # or
   python3 installer/nbt_aa_installer.py --cli install
   ```
4. Enter the NBT address and root password, then install. Restart iDrive, connect the phone over USB and select
   **Multimedia → Android Auto**. Tick **Car Panel** (CLI: `--carpanel`) to also install the Car Panel; without the
   tick, a Car Panel installed earlier is removed.

The installer verifies uploaded files, does not store the password and can remove its two installation folders.
See the [installer guide](installer/README.md) for WSL, host-key checking, recovery and uninstall details.

## How it fits together

```mermaid
flowchart LR
    Phone["Android phone"] <-->|USB / Android Auto| AA["nbt_android_auto<br/>protocol and session"]
    HMI["iDrive plugin<br/>menu and status"] -->|starts| Boot["boot.sh"]
    Boot --> Supervisor["native_service<br/>session supervisor"]
    Boot --> Cluster["nbt_cluster"]
    Supervisor --> AA
    Supervisor --> Knob["nbt_knob"]
    Supervisor --> VideoSwitch["nbt_hwvideo"]
    AA -->|H.264 / annexb.fifo| HTTP["fifo_http"]
    HTTP -->|HTTP| Decoder["decode_runner / Cinemo"]
    Decoder --> Display["NBT display"]
    VideoSwitch -->|switches video layer| Display
    Controller["iDrive controller"] --> Knob
    Knob -->|input.fifo| AA
    AA -->|navigation / nav.state| Cluster
    Cluster -->|HUDTerminal| Instrument["Instrument cluster"]
    AA -->|USB audio / f6 by default| Audio["Car audio"]
```

The supervisor manages the phone session and its helper processes. The plugin provides the iDrive entry point;
`nbt_hwvideo` switches the stock video layer to the decoded stream. See the [source map](src/README.md) for process
and source-file details.

## Configuration and diagnostics

Optional switches are files in `/var/opt/hmi/data/rw/NbtAndroidAutoRT/`. Restart the Android Auto service after
changing them, unless noted otherwise.

| File | Effect |
|---|---|
| `aa-audio` | Use the browser USB audio route instead of `f6`. |
| `bt-audio` | Use Bluetooth audio instead of USB. |
| `aa-volume-off` | Disable software media-volume adjustment. |
| `decoder.off` | Use the old Cinemo picture path instead of `nbt_decoder`. |
| `decoder.30fps` | Ask the phone for 30 fps in decoder mode (default 60). |
| `decoder.800` | Decoder mode: 800×480 stretched instead of the sharp 1280×480 picture. |
| `carplay.off` | Leave iPhones alone. |
| `volume-osd.off` | No volume indicator over the picture. Read when iDrive starts. |
| `prompts-off` | Disable prompts over other car audio sources. |
| `tls-allow-date-errors` | Allow expired or not-yet-valid phone certificates; other certificate checks remain enforced. |
| `incident-logging` | Enable bounded persistent incident snapshots and event logs. |
| `extended-log-history` | Enable bounded persistent boot-log history, starting at the next head-unit boot. |

Baseline logs and restart snapshots are enabled without these switches. Logs can contain phone and vehicle details;
review them before sharing. More options and the test checklist are in [CAR-TEST-aa-dev.md](CAR-TEST-aa-dev.md).

For a bug report, use **Save diagnostic logs** in the installer and attach the ZIP to an
[issue](../../issues/new?template=bug_report.md). Include the car model, build year, NBT software level and phone model.

## Development

Vehicle binaries are built in a QNX 6.5.0 VM. Start with [development](docs/DEVELOPMENT.md),
[build and debug commands](docs/WORKFLOW.md), and [contributing](CONTRIBUTING.md). The
[open toolchain](toolchain/README.md) is experimental and not the supported vehicle deployment path.

Technical notes: [video](docs/HW-VIDEO-PATH.md), [decoder](docs/DECODER.md), [CarPlay](docs/CARPLAY.md),
[cluster](docs/CLUSTER-HUDTERMINAL.md),
[Android Auto](docs/ANDROID-AUTO.md), [audio](docs/AA-AUDIO-PLAN.md), and
[fork changes](docs/FORK-CHANGES.md). Past experiments are in [experiments/](experiments/) and
[docs/history/](docs/history/).

## Credits and license

This fork brings together the original [JayJay3071/nbt-android-auto](https://github.com/JayJay3071/nbt-android-auto)
(merged up to its 2026.11.28 installer) and the [mbalous](https://github.com/mbalous/nbt-android-auto),
[valinet](https://github.com/valinet/nbt-android-auto) and [adityadroid](https://github.com/adityadroid/nbt-android-auto)
forks. The CarPlay USB route follows [xcertplay](https://github.com/shilapi/xcertplay).

### Credits

- **Valentin Radu** ([valinet/nbt-android-auto](https://github.com/valinet/nbt-android-auto)) wrote most of what is
  new since 2026.11.24.2:
  - `nbt_decoder`: the picture through the head unit's NVIDIA video interface, the sharp full-width mode and decoding
    by the car's own H.264 decoder;
  - `nbt_carplay`: wired CarPlay through the NBT's own USB port and Apple chip, with Siri, calls and the car's
    microphone;
  - `nbt_reset`: the restart of the head unit from the page;
  - how the service keeps the decoder running, the page's buttons, and findings this project uses: iDrive performs
    each focus event only about ten times per start, every id in a page file has to be unique, and a longer wait on
    USB reads.

  He also gave this project the permission to ship his programs in its releases. Thank you, Valentin!
- **NBT-AAD** by nanaisu and its contributors
  ([Sq00ky/Supra-iDrive6-Android-Auto](https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)): the Android Auto
  protocol core and the controller code come from there. Without NBT-AAD this project would not exist. Thank you!
- Everyone who tests, reports and explains things in the issues.

### License

- **The code written for this project** is licensed under the [GNU General Public License version 3](LICENSE-GPL-3.0.txt)
  (`GPL-3.0-only`), with a permission to combine it with NBT-AAD and the head unit's libraries.
- **Valentin Radu's programs** (`nbt_decoder`, `nbt_carplay`, `nbt_reset`) are GPL-3.0-only as well.
- **The NBT-AAD parts** are under the
  [PolyForm Noncommercial License 1.0.0](LICENSE-PolyForm-Noncommercial-1.0.0.md).
- **Releases (installer and payload)** contain NBT-AAD code and are distributed under the PolyForm Noncommercial
  License: free for private and other noncommercial use, **no commercial use** (for example selling it or selling it
  pre-installed). Valentin Radu's programs are in them under his
  [permission for binary releases](PERMISSION-valinet-binary-releases.txt).

Which file is under which license, and the third-party notices: [NOTICE.md](NOTICE.md), overview in
[LICENSE.md](LICENSE.md).

Required Notice: Copyright (c) 2026 Valentin Radu <valentin.radu@valinet.ro>

Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)

## Disclaimer

This unofficial hobby project is not affiliated with BMW AG, Google LLC or Harman. BMW, iDrive and Android Auto are
trademarks of their respective owners.

You modify your head unit at your own risk. There is no warranty; the authors are not liable for damage or warranty
claims. Experiments have crashed and restarted the head unit, and limited parked testing does not establish safety.
Follow local traffic laws and do not operate the phone or system in a way that distracts you while driving.

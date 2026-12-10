# NBT Android Auto

Wired **Apple CarPlay** and **Android Auto** for the **original BMW NBT** head unit (F-series iDrive, 2013–2016,
QNX 6.5 on x86). No adapter and no extra hardware: the phone plugs into the NBT's own USB port, the picture fills the
display, the sound plays through the car as its own source, and the iDrive controller, the steering wheel and the
instrument cluster do the rest.

**Not** for NBT Evo, CIC or later iDrive generations.

> **Since 2026.12.08 this project is built on Valentin Radu's fork**
> ([valinet/nbt-android-auto](https://github.com/valinet/nbt-android-auto)). Almost everything the package does today
> is his work: the picture path, CarPlay, the sound through the car, calls, the iDrive pages, the cluster lists and the
> build. See [Credits](#credits). Thank you, Valentin!

> **Status: community project.** Version 2026.12.08 was used in the developer's car (BMW F07, 2014) with CarPlay and
> Android Auto on 7 and 8 December 2026; Valentin tests in his car (BMW F30). Other cars, NBT software levels and phones have had little or no testing. Read the
> [disclaimer](#disclaimer) first.

🎬 **Sneak peek:** [see it running in the car (Instagram video, an earlier version)](https://www.instagram.com/reel/DfkW1wYsB__/)

🇩🇪 **Deutsch:** Kurzfassung [weiter unten](#deutsch), Installationsanleitung in [installer/README.md](installer/README.md).

## Features

| | |
|---|---|
| **CarPlay** | Any iPhone over USB, authenticated with the car's own Apple chip ([docs/CARPLAY.md](docs/CARPLAY.md)) |
| **Android Auto** | Any Android phone over USB, no phone-specific setup |
| **Picture** | Full screen and sharp: the phone draws for the 1280×480 display, shown 1:1, up to 60 fps. Decoded on the CPU or by the car's hardware decoder (iDrive setting). Optional split screen mode: 800×480 next to iDrive's split screen ([docs/DECODER.md](docs/DECODER.md)) |
| **iDrive controller** | Turn, tilt, push and BACK control the phone. MENU, MEDIA, COM and OPTION go to iDrive while the phone keeps running; NAV brings it back |
| **Sound over USB** | Music, navigation and system sounds play through the car as their own audio source, without Bluetooth. Playback on the phone switches to it; choosing another source pauses the phone |
| **Over the radio** | Navigation prompts and voice assistant answers play over the radio (or any other source), which carries on afterwards |
| **Steering wheel** | Roller and push show the track in the instrument cluster and skip or pause it. Long press on the voice button = Siri / Google Assistant, short press = BMW voice control |
| **Radio panel** | Its skip keys skip tracks on the phone's source |
| **Car microphone** | The voice assistant and calls use the car's microphones |
| **Calls (CarPlay)** | Through the car's own call audio, without the phone being connected by Bluetooth. The PHONE key shows the iPhone's recent calls and favourites in the instrument cluster; a call shows there with *Hang up*, and comes back with a turn or push of the roller ([docs/CLUSTER-LISTS.md](docs/CLUSTER-LISTS.md)). "Maintain Bluetooth" in the page's settings keeps calls on Bluetooth instead |
| **Navigation in the cluster** | While Apple Maps or Google Maps guides: arrow, distance and street in the instrument cluster (6WB), with roundabout exits and lanes. BMW's own navigation takes priority when it guides |
| **Night mode** | Maps go dark with the headlights on, or always day / night ("Color scheme" in the settings; CarPlay's not car-tested yet) |
| **Trip computer widget** | A small box over the picture with trip and car data; long NAV switches pages or hides it |
| **Parking assistant** | The phone's screen steps aside for park distance control and comes back when it closes |
| **iDrive page** | No menu entry: **hold BACK** on any iDrive screen opens the picture, or the connection status without a phone; it can also open by itself when a phone connects. OPTION there: the settings, **Reboot** |
| **Wireless CarPlay** | Through a small Linux board on the USB port (Radxa ZERO 3W) that brings the Bluetooth and Wi-Fi ([docs/WIRELESS-BRIDGE.md](docs/WIRELESS-BRIDGE.md)). From Valentin's fork; not tested by this project |
| **Wireless Android Auto** | With a wired-to-wireless adapter on the USB port (Valentin tested the E-Boda AA30) ([docs/WIRELESS.md](docs/WIRELESS.md)). Not tested by this project |
| **Recovers by itself** | Unplug and replug, ignition off and on, service restarts: the session comes back without a reboot |
| **Restart guard** | A head unit that restarts again and again right after a phone connects gets its next start without the service ([details](#the-head-unit-restarts-again-and-again)) |

## Known limitations

- Off-the-shelf wired-to-wireless CarPlay adapters do not work: they need a USB role switch the NBT cannot do
  ([docs/WIRELESS.md](docs/WIRELESS.md)). Wireless CarPlay needs the bridge board instead.
- After changing the picture mode or the decoder, the picture comes back only after a system restart (the iDrive page
  asks for it).
- The first CarPlay connection of an iPhone takes 2 to 3 minutes: leave it plugged in and unlocked until it asks
  whether to trust the device. After that, connecting takes about 10 to 20 seconds.
- The page with title and cover under *Multimedia* of the versions 2026.11.24.2 to 2026.11.28 (sound as a Bluetooth
  music device) is gone: the sound no longer needs Bluetooth, and the track shows in the instrument cluster instead.
  The Bluetooth setup those versions needed (only "Audio" ticked for the iPhone) is not needed any more.
- Tested in two cars only (F07 and Valentin's F30). Please report how it works in yours.

## Requirements

- BMW with the **original NBT** (not NBT Evo, not CIC), coded with **REMOTE_HMI** active (Valentin's fork also names
  **TERMINALUI**): the iDrive page is a plugin of iDrive's own remote HMI. Without it iDrive does not load it, see
  [The page does not open](#the-page-does-not-open). NBT Evo uses a different DSI library and is not supported.
- **SSH root access to the NBT** and its root password. The installer does not set this up for you, see
  [Getting SSH access](#getting-ssh-access).
- A laptop connected to the car with an **ENET cable** (the NBT usually answers at `169.254.199.99`).
- A USB cable for the phone.

## Getting SSH access

The stock NBT does not accept SSH logins, so SSH has to be unlocked (patched) once before you can install anything.

- **How it was done on the developer's car:** with **FeatureInstaller**. It can take **several attempts**. The last
  step sometimes reports **errors even though SSH access was enabled**, so try to connect (for example
  `ssh root@169.254.199.99`) before you assume it failed.
- **Alternative methods:** the [Enable SSH guide on Bimmerfest](https://www.bimmerfest.com/threads/enable-ssh.1495527/)
  has been used successfully by a community member; Valentin describes the way through the debug serial port in
  [docs/SSH-ACCESS-SERIAL.md](docs/SSH-ACCESS-SERIAL.md).
- **Root password:** it can be looked up in this forum thread:
  [SSH access guide (supramkv.com)](https://www.supramkv.com/threads/ssh-access-guide-supra-nbtevo-headunit.24190/).
  The thread is about the NBT Evo in the Toyota Supra; the root password is given there.

Unlocking SSH changes the head unit's configuration. As with everything here, you do it at your own risk.

If you type commands on the head unit yourself: do not run `/sbin/shutdown` there. On one car it left the head unit
unable to start until the car battery was disconnected. To restart the head unit, use *Reboot* on the page or
*Reboot head unit* in the installer (see [src/idrive/reboot/README.md](src/idrive/reboot/README.md)). The installer and
this project's programs never run that command.

## Install

1. Download the installer from [Releases](../../releases): `NBT-AndroidAuto-Installer-<version>.exe` (Windows), or
   the Python version for Windows, macOS and Linux: `pip install "paramiko>=3.4,<4"`, then
   `python nbt_aa_installer.py` in the unpacked folder.
2. Connect the ENET cable, ignition on, enter IP address and root password, click **Install / Update**.
   Coming from 2026.11.28 or older: click *Uninstall* first, restart, then install.
3. Restart the head unit: click **Reboot head unit** in the installer, or hold the power button for about 30 s. The
   new version is used from the next start of iDrive.
4. Plug in the phone. CarPlay / Android Auto comes up by itself at the first connection after the car starts; later
   **hold BACK** on any iDrive screen to bring it up (MENU goes back to iDrive). There is no menu entry. An iPhone
   asks "Trust this computer?" the first time.

The installer writes only two folders (`/var/opt/hmi/data/rw/NbtAndroidAutoRT/` and
`/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/`), checks every command before it sends it, verifies every file byte by
byte and can uninstall them again. It never stores your password. It keeps two versions, slot A and slot B: a new one
goes next to the running one, and iDrive's Settings > About switches between them. A file on a USB stick can switch
everything off. Details: [installer/README.md](installer/README.md#slots-und-der-usb-stick).

### The page does not open

If the installer reports success and the head unit was restarted, but holding BACK does not open the page and nothing
comes up when a phone is plugged in, the head unit did not load the plugin. The HMI only loads plugins like this one
when the head unit is coded for it. Users found this fix (#24, #32, #37, #63, #83, #85, #91):

1. Code `REMOTE_HMI` = `aktiv` in HU_NBT (E-Sys, or BimmerCode in expert mode), then restart the head unit.
2. If it still does not open: add option **6NR** to the vehicle order (FA) and code HU_NBT again. On
   `NBT_3D1407 ... Build 103` several users needed this even though `REMOTE_HMI` was already `aktiv`.

Coding the head unit again later, for example after adding an option or with a tool that codes several modules at
once, can set `REMOTE_HMI` back to its default, and the page is gone again. Check it after every coding.

Coding changes the head unit's configuration, at your own risk. Save the vehicle order and the head unit's coding
before you change anything. One user warns that options the car does not have can make the head unit restart in a
loop.

### The head unit restarts again and again

On some head units a CarPlay session made the head unit restart a few seconds after it started (#82). With the iPhone
plugged in while the head unit starts, this repeated about every 40 seconds, and nobody could type a command in
between. The package has a **restart guard** for this:

- A start of the head unit counts once a phone is there. After three such starts in a row that each ended within
  three minutes, the next start goes **without** the service. Unplug the phone then. The start after that tries
  again. Nothing is switched off for good.

If your head unit keeps restarting after installing:

1. Unplug the phone.
2. Do not flash or code the head unit while it keeps restarting. A flash that is cut off by a restart can leave the
   head unit unusable.
3. If it keeps restarting without a phone: put a file named `disable_aacp.txt` on a USB stick and plug it into the
   car ([installer/README.md](installer/README.md#slots-und-der-usb-stick)), or connect by SSH right after it starts
   and run `touch /var/opt/hmi/data/rw/NbtAndroidAutoRT/disabled`, or use *Uninstall* in the installer. With any of
   these the project does not start any more from the next start of the head unit.

**Unsigned binaries:** the Windows .exe is not code-signed, so Windows 11 *Smart App Control* may block it. Use the
Python version in that case; please do not switch off Smart App Control for this.

## Reporting problems

Use **Save diagnostic logs** in the installer and attach the ZIP to a
[bug report](../../issues/new?template=bug_report.md). Please include car model, build year, NBT software level and
phone model.

## Documentation

| Document | Content |
|---|---|
| [CHANGELOG.md](CHANGELOG.md) | What changed in which version |
| [docs/FORK-CHANGES.md](docs/FORK-CHANGES.md) | Valentin's description of his work: controller, steering wheel, audio sources, microphone and iDrive pages in detail |
| [docs/CARPLAY.md](docs/CARPLAY.md) | CarPlay on the NBT: USB, authentication chip, iAP2, AirPlay, calls |
| [docs/DECODER.md](docs/DECODER.md) | Picture path, settings files, hardware decoding, trip computer widget |
| [docs/CLUSTER-LISTS.md](docs/CLUSTER-LISTS.md) | The instrument cluster's lists: CarPlay's calls, the track, the overlay menu |
| [docs/WIRELESS.md](docs/WIRELESS.md), [docs/WIRELESS-BRIDGE.md](docs/WIRELESS-BRIDGE.md) | Wireless adapters, and wireless CarPlay through a Radxa ZERO 3W bridge board |
| [docs/ANDROID-AUTO.md](docs/ANDROID-AUTO.md) | Development log of the Android Auto USB and TLS bring-up |
| [src/README.md](src/README.md) | Which program on the head unit comes from which source files |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md), [docs/WORKFLOW.md](docs/WORKFLOW.md) | The QNX 6.5 toolchain, building, everyday commands on the car |
| [docs/CAR_INPUTS.md](docs/CAR_INPUTS.md) | Values the code still needs from the car (`CAR-INPUT(...)`), and how to collect them |
| [CONTRIBUTING.md](CONTRIBUTING.md) | How to contribute |

Everything builds from this repository with the QNX SDP 6.5.0 toolchain: `python scripts/build_all.py`
([docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#building-everything)).

## Contributing

Help is very welcome, especially tests and reports from other cars, NBT software levels and phones. Start with
[CONTRIBUTING.md](CONTRIBUTING.md) and [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md). Work on the programs themselves
is best coordinated with Valentin's fork, where most of the development happens.

## Support and contact

If this project is useful to you, donations are very welcome via **PayPal** to **androidauto.nbt@proton.me**.
The same address is also the place to reach me with questions or suggestions.

## Credits

- **Valentin Radu** ([valinet](https://github.com/valinet), fork:
  [valinet/nbt-android-auto](https://github.com/valinet/nbt-android-auto)) wrote almost everything this package does
  today. Since 2026.12.08 his tree is the base of this repository, with his commits in its history under his name:
  - `nbt_decoder`: the picture through the head unit's NVIDIA video interface, sharp over the full width, decoded on
    the CPU or by the car's own H.264 decoder, with the trip computer widget;
  - `nbt_carplay`: CarPlay through the NBT's own USB port and Apple chip, with Siri, the car's microphone, calls
    through the car's call audio, and wireless CarPlay through a bridge board;
  - the sound of both phones as the car's own audio source, prompts over the radio, the car's microphone for
    Android Auto;
  - the instrument cluster's lists (calls, favourites, track, overlay menu), the steering wheel and controller
    handling;
  - the iDrive pages with their settings, the two slots with their loader, and *Reboot* (`nbt_reset`);
  - the build with the QNX toolchain on a PC and in GitHub Actions, and most of the documentation in `docs/`.

  He also gave this project the permission to ship his GPL programs in its releases
  ([PERMISSION-valinet-binary-releases.txt](PERMISSION-valinet-binary-releases.txt)).
- **NBT-AAD** by nanaisu and its contributors
  ([Sq00ky/Supra-iDrive6-Android-Auto](https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)): the Android Auto
  protocol core and the controller code come from there. Without NBT-AAD this project would not exist. Thank you!
- **This project (JayJay3071)** started it in November 2026 (Android Auto with the car's video path, the menu entry,
  cluster guidance, the installer). Of today's package its own parts are: the CarPlay route guidance for the
  instrument cluster with roundabouts and lanes, the radio panel's skip keys, the restart guard, the first installer
  (Valentin reworked it for the slots), and two CarPlay fixes that Valentin took into his fork as well (no
  time-limited USB transfers, pairing keys made once).
- The CarPlay USB route follows [xcertplay](https://github.com/shilapi/xcertplay).
- Everyone who tests, reports and explains things in the issues.

## License

- **The repository** is licensed like Valentin's fork, whose tree it is built on: the
  [PolyForm Noncommercial License 1.0.0](LICENSE-PolyForm-Noncommercial-1.0.0.md) for everything that is not listed
  otherwise. That includes the NBT-AAD parts and the files based on them.
- **Valentin Radu's GPL parts** (`nbt_decoder`, everything in `src/carplay/`, `nbt_reset`, the bridge board and
  the other files listed in NOTICE.md) and **this project's own files** are under the
  [GNU General Public License version 3](LICENSE-GPL-3.0.txt) (`GPL-3.0-only`).
- **Releases (installer and payload)** are distributed under the PolyForm Noncommercial License: free for private
  and other noncommercial use, **no commercial use** (for example selling it or selling it pre-installed).
  Valentin Radu's GPL programs are in them under his
  [permission for binary releases](PERMISSION-valinet-binary-releases.txt); `nbt_carplay` contains FAAD2 and is
  conveyed under the GNU GPL version 3.

Which file is under which license, and the third-party notices: [NOTICE.md](NOTICE.md), overview in
[LICENSE.md](LICENSE.md).

Required Notice: Copyright (c) 2026 Valentin Radu <valentin.radu@valinet.ro>

Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)

Required Notice: Copyright (c) 2026 JayJay3071 and the NBT Android Auto contributors

## Disclaimer

This is an unofficial hobby project. It is not affiliated with, endorsed by or connected to BMW AG, Apple Inc.,
Google LLC or Harman. BMW, iDrive, CarPlay and Android Auto are trademarks of their respective owners.

You modify your car's head unit **at your own risk**. There is no warranty of any kind; the authors are not liable for
damage to your car, head unit, phone or anything else, or for warranty claims you may lose. During development, wrong
experiments crashed and restarted the head unit; the published package avoids those paths, but it has been tested in
two cars only. Install and test while parked. Do not operate the phone or the system while driving in a way that
distracts you; follow your local traffic laws.

---

## Deutsch

**NBT Android Auto** bringt **Apple CarPlay** und **Android Auto** per USB-Kabel auf das **originale BMW NBT** (QNX,
x86), ohne Zusatzhardware: scharfes Vollbild mit 1280 Pixeln Breite, Bedienung mit dem iDrive-Controller, Ton über
das Auto als eigene Quelle, Anrufe, Titel und Abbiegehinweise im Kombiinstrument.

**Seit 2026.12.08 baut das Projekt auf dem Fork von Valentin Radu auf**
([valinet/nbt-android-auto](https://github.com/valinet/nbt-android-auto)). Fast alles, was das Paket heute kann,
stammt von ihm; seine Commits stehen mit seinem Namen in der Historie. Danke, Valentin!

- **Voraussetzungen:** originales NBT (kein NBT Evo), SSH-Root-Zugang mit Passwort, ENET-Kabel.
- **SSH freischalten:** SSH muss zuerst einmal gepatcht werden. Beim Entwickler ging das mit dem **FeatureInstaller**.
  Das braucht teils mehrere Anläufe, und der letzte Schritt meldet teils Fehler, obwohl SSH geklappt hat. Also einfach
  die Verbindung testen. Das root-Passwort steht in diesem
  [Forum-Thread](https://www.supramkv.com/threads/ssh-access-guide-supra-nbtevo-headunit.24190/).
- **Installation:** Installer aus den [Releases](../../releases) laden und der Anleitung in
  [installer/README.md](installer/README.md) folgen. **Wer 2026.11.28 oder älter installiert hat: zuerst
  „Deinstallieren“, neu starten, dann installieren.** Einen Menüeintrag gibt es nicht: **BACK lange drücken**
  öffnet die Seite, und sie kommt von selbst, wenn ein Telefon verbunden wird.
- **Ton:** läuft jetzt über USB als eigene Quelle des Autos, ohne Bluetooth. Navi-Ansagen und Antworten des
  Sprachassistenten kommen auch über das Radio. Die Seite mit Titel und Cover unter Multimedia gibt es nicht mehr;
  der Titel steht im Kombi (Rad am Lenkrad drehen oder drücken).
- **Anrufe mit CarPlay:** über die Freisprecheinrichtung des Autos, ohne Bluetooth-Kopplung. Die Telefontaste am
  Lenkrad zeigt Anrufliste und Favoriten im Kombi; ein laufender Anruf steht dort mit „Hang up“ und kommt beim
  Drehen oder Drücken des Rads wieder.
- **Skip-Tasten am Radio-Bedienteil** springen zum nächsten oder vorherigen Titel des Telefons.
- **Navigation im Kombi:** Pfeil, Entfernung, Straße, Kreisverkehr-Ausfahrten und Spuren von Apple Karten oder
  Google Maps.
- **Menüeintrag fehlt nach der Installation:** Das HMI lädt das Plugin nur, wenn das NBT dafür codiert ist. In HU_NBT
  `REMOTE_HMI` = `aktiv` codieren und neu starten; reicht das nicht, die Option 6NR in den FA aufnehmen und HU_NBT neu
  codieren. Nach jedem späteren Codieren prüfen, ob `REMOTE_HMI` noch `aktiv` ist. Codieren auf eigene Gefahr, vorher
  FA und Codierung sichern. Details: [Menu entry does not appear](#menu-entry-does-not-appear).
- **NBT startet immer wieder neu:** Das Paket hat jetzt einen Schutz: Nach drei Starts in Folge, die jeweils
  innerhalb von drei Minuten nach dem Start des Dienstes endeten, läuft der nächste Start ohne den Dienst. Dann das
  Telefon abstecken. Nicht flashen oder codieren, solange das NBT neu startet. Details:
  [The head unit restarts again and again](#the-head-unit-restarts-again-and-again).
- **Erste CarPlay-Verbindung:** dauert 2 bis 3 Minuten. iPhone eingesteckt und entsperrt lassen, bis es fragt, ob dem
  Gerät vertraut werden soll. Danach dauert das Verbinden etwa 10 bis 20 Sekunden.
- **Getestet:** Version 2026.12.08 am 7. und 8. Dezember 2026 im Auto des Entwicklers (F07, 2014) mit CarPlay und
  Android Auto; Valentin testet in seinem Auto (F30).
- **Nutzung auf eigene Gefahr**, keine Gewähr.
- **Lizenz:** Das Repository steht wie Valentins Fork unter PolyForm Noncommercial 1.0.0, soweit nichts anderes
  angegeben ist; Valentins GPL-Teile (Decoder, CarPlay, Neustart und mehr) und die eigenen Dateien dieses Projekts
  stehen unter GPLv3. Die fertigen Releases stehen unter PolyForm Noncommercial 1.0.0, also keine kommerzielle
  Nutzung. Einzelheiten in [NOTICE.md](NOTICE.md).
- Mitmachen ist ausdrücklich erwünscht: [CONTRIBUTING.md](CONTRIBUTING.md). Issues und Pull Requests gern auf Deutsch
  oder Englisch.
- **Spenden und Kontakt:** Wer das Projekt unterstützen möchte, kann gern per **PayPal** an
  **androidauto.nbt@proton.me** spenden. Über dieselbe Adresse erreichst du mich auch bei Fragen oder Vorschlägen.

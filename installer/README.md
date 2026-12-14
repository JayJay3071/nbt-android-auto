# NBT Android Auto Installer

Installiert CarPlay und Android Auto auf einem originalen BMW NBT (QNX). Danach steht die Seite unter
**MENU → Multimedia → CarPlay / Android Auto**; **langes Drücken von BACK** öffnet sie auch. Der Installer braucht nur
SSH-Zugang zum NBT: IP-Adresse und root-Passwort. Das Passwort wird nirgends gespeichert. Das Fenster ist deutsch oder
englisch, je nach Sprache des Computers.

Seit 2026.12.08 enthält das Paket die Programme aus dem Fork von **Valentin Radu**
([valinet/nbt-android-auto](https://github.com/valinet/nbt-android-auto)), siehe [Credits](#credits-und-lizenzen).

## Vorher: SSH-Zugang freischalten

Ab Werk nimmt das NBT keine SSH-Anmeldung an. SSH muss deshalb zuerst einmal gepatcht werden.

- **So hat es der Entwickler gemacht:** mit dem **FeatureInstaller**.
  - Das braucht teils **mehrere Anläufe**.
  - Der letzte Schritt meldet teils **Fehler, obwohl SSH geklappt hat**. Deshalb danach einfach die Verbindung testen,
    z. B. `ssh root@169.254.199.99`.
- **Selbst über die serielle Debug-Schnittstelle:** [../docs/SSH-ACCESS-SERIAL.md](../docs/SSH-ACCESS-SERIAL.md)
  (von Valentin, englisch).
- **Root-Passwort:** steht in diesem Forum-Thread:
  [SSH access guide (supramkv.com)](https://www.supramkv.com/threads/ssh-access-guide-supra-nbtevo-headunit.24190/).
  Der Thread dreht sich um das NBT Evo im Toyota Supra, das root-Passwort steht dort.

Das Freischalten verändert die Konfiguration des Geräts. Wie alles hier geschieht es auf eigene Gefahr.

## Benutzung

1. Laptop per ENET-Kabel mit dem Auto verbinden, Zündung an. Die übliche NBT-Adresse ist `169.254.199.99`.
2. Installer starten:
   - Windows: `NBT-AndroidAuto-Installer.exe`
   - macOS, Linux: die Python-Version, siehe [Ohne fertige App](#ohne-fertige-app-windows-macos-linux).
3. IP-Adresse und Passwort eingeben, dann **Installieren / Aktualisieren** klicken.
   - **Wer 2026.11.28 oder älter auf dem NBT hat:** zuerst **Deinstallieren** klicken, das NBT neu starten und dann
     installieren. Die iPhone-Kopplung geht dabei verloren: Das iPhone fragt beim nächsten Einstecken noch einmal, ob
     es dem Gerät vertrauen soll.
4. Das NBT neu starten: im Installer **Head Unit neu starten** klicken oder den Ein/Aus-Knopf etwa 30 s halten. Die
   neue Version läuft erst nach dem Neustart.
5. Telefon per USB anstecken. Bei der ersten Verbindung nach dem Start des Autos kommt die Seite von selbst, später
   **BACK lange drücken** (MENU führt zurück zu iDrive). Ein iPhone fragt beim ersten Mal „Diesem Computer
   vertrauen?“. Die erste Verbindung eines iPhones dauert 2 bis 3 Minuten: eingesteckt und entsperrt lassen.

Fehlt der Eintrag nach dem Neustart, ist das NBT nicht dafür codiert (`REMOTE_HMI`, Option 6NR): siehe
[README](../README.md#the-page-does-not-open).

## Slots und der USB-Stick

Das NBT hält zwei vollständige Versionen, **Slot A** und **Slot B**. Eine Installation geht in den Slot, der gerade
nicht läuft; die bisherige Version bleibt daneben liegen. Das Feld **Slot** (`--slot a` / `--slot b` in der
Kommandozeile) legt den Slot fest, zum Beispiel um eine bewährte Version in A zu behalten und neue in B zu probieren.
Der neue Slot läuft ab dem nächsten Start von iDrive. In iDrive zeigt **Settings > About** die Version in jedem Slot
und welcher läuft, und wechselt mit **Reboot and use slot B** (oder A) zum anderen.

Ein neu installierter Slot, dessen erster Start keine 2 Minuten lief (iDrive oder das NBT ist dabei ausgefallen), gilt
als kaputt und wird nicht wieder gestartet: Dann läuft der andere Slot, oder nichts, wenn auch der leer oder kaputt
ist. About zeigt das an. Einen Slot neu wählen (About, oder noch einmal in ihn installieren) gibt ihm einen neuen
Versuch. Neustarts über die Seite, den Installer und `nbt_reset` zählen nicht; ein Neustart von Hand innerhalb der
ersten 2 Minuten zählt. **Nach der Installation also die Zündung 2 Minuten anlassen**: Das NBT zeigt dazu einen roten
Countdown. Hat ein Slot einmal 2 Minuten gelaufen, ist die Prüfung für diese Version vorbei: Spätere kurze Starts (das
Auto wird von einer Tür geweckt und schläft wieder ein) zählen nicht mehr. Eine neue Installation in den Slot startet
die Prüfung neu.

Kommt iDrive nicht richtig hoch, schaltet ein **USB-Stick** (FAT32) das Projekt ohne Laptop ab: eine Datei namens
`disable_aacp.txt` in das oberste Verzeichnis legen (der Inhalt ist egal; der Windows-Explorer zeigt sie ohne Endung
als `disable_aacp`), den Stick in den USB-Anschluss des Autos stecken und iDrive neu starten. Solange der Stick
steckt, wird nichts vom Projekt geladen (keine Seite, kein Dienst). Der Stick wird nur gelesen, nie beschrieben.
Stick abziehen und neu starten: alles ist wie vorher. Im Auto noch nicht ausprobiert: ob das NBT den Stick schon
eingebunden hat (`/fs/usb0`), wenn iDrive das Plugin lädt.

## Was das Paket auf dem NBT kann

- **CarPlay** mit dem iPhone und **Android Auto** mit jedem Android-Telefon, beides über das USB-Kabel.
- **Scharfes Bild:** 1280x480, jeder Bildpunkt des Displays kommt vom Telefon. In den Einstellungen der Seite
  (OPTION) lässt sich zwischen dem Decoder des Autos (Hardware) und dem Prozessor (Software) wählen, und zwischen
  Vollbild und 800x480 neben dem Split-Screen von iDrive. Ein Wechsel gilt nach einem Neustart des NBT; die Seite
  fragt danach.
- **Ton über USB als eigene Quelle des Autos**, ohne Bluetooth: Musik, Navi-Ansagen und Systemtöne. Spielt das Telefon
  etwas ab, schaltet das Auto auf diese Quelle; wählt man eine andere Quelle, pausiert das Telefon. Navi-Ansagen und
  Antworten von Siri oder dem Google Assistant kommen auch über das Radio, das danach weiterläuft.
  - Die Bluetooth-Einrichtung der Versionen bis 2026.11.28 (nur „Audio“ für das iPhone) ist nicht mehr nötig. Die
    Seite mit Titel und Cover unter Multimedia gibt es nicht mehr; der Titel steht im Kombiinstrument.
- **Lenkrad:** Das Rad zeigt den Titel im Kombiinstrument und springt weiter oder zurück, Drücken pausiert. Langer
  Druck auf die Sprachtaste startet Siri oder den Google Assistant über die Mikrofone des Autos, kurzer Druck bleibt
  bei der BMW-Sprachsteuerung.
- **Skip-Tasten am Radio-Bedienteil** springen zum nächsten oder vorherigen Titel des Telefons.
- **Anrufe mit CarPlay** über das Auto, ohne dass das iPhone per Bluetooth gekoppelt ist. Die Telefontaste am Lenkrad
  zeigt Anrufliste und Favoriten im Kombiinstrument. Ein laufender Anruf steht dort mit „Hang up“ und kommt beim
  Drehen oder Drücken des Rads wieder. Wer Anrufe lieber wie bisher über Bluetooth führt: in den Einstellungen der
  Seite „Maintain Bluetooth“ anhaken.
- **Bedienung** mit dem iDrive-Controller (drehen, drücken, kippen, BACK). MENU, MEDIA, COM und OPTION gehen an
  iDrive, NAV holt das Telefon zurück.
- **Navigation im Kombiinstrument** (6WB), solange Apple Karten oder Google Maps eine Route führt: Pfeil, Entfernung,
  Straße, Kreisverkehr-Ausfahrten und Fahrspuren. Sobald die BMW-Navigation selbst führt, hat sie Vorrang.
- **Bordcomputer-Kästchen** über dem Bild (langer Druck auf NAV schaltet es um oder aus), Nachtmodus mit dem Licht
  (Android Auto), und das Bild weicht der Einparkhilfe und kommt danach wieder.
- **Reboot** (Seite, OPTION) startet nach einer Rückfrage das ganze NBT neu. Der Befehl geht an den Diagnose-Server
  des NBT selbst; die Adresse des Gateways braucht es dafür nicht mehr (das Feld **Gateway** im Installer gibt es
  nicht mehr). Im Auto noch nicht getestet.
- **Schutz vor Neustart-Schleifen:** Ein Start des NBT zählt, sobald ein Telefon da ist. Enden drei solche Starts in
  Folge innerhalb von drei Minuten, läuft der nächste Start ohne den Dienst. Dann das Telefon abstecken; der Start
  danach versucht es wieder. Dauerhaft abgeschaltet wird nichts.
  Mehr dazu im [README](../README.md#the-head-unit-restarts-again-and-again).

Die Texte der Seite auf dem NBT sind englisch.

Kabelloses CarPlay (über eine kleine Linux-Platine am USB-Anschluss) und kabelloses Android Auto (über einen Adapter)
stammen aus Valentins Fork und wurden von diesem Projekt nicht getestet:
[../docs/WIRELESS-BRIDGE.md](../docs/WIRELESS-BRIDGE.md), [../docs/WIRELESS.md](../docs/WIRELESS.md).

## Die Knöpfe des Installers

- **Installieren / Aktualisieren:** schreibt das Paket. Bei einem Update bleiben die Einstellungen und die
  iPhone-Kopplung erhalten.
- **Deinstallieren:** entfernt genau die beiden installierten Ordner. Danach das NBT neu starten.
- **Head Unit neu starten:** startet nach einer Rückfrage das NBT neu, mit Passwort über das installierte `nbt_reset`,
  ohne Passwort oder ohne installiertes Paket direkt vom Computer über das ENET-Kabel.
- **Diagnose-Logs speichern:** lädt die Protokolle als ZIP herunter, z. B. für Fehlermeldungen. Darin steht auch,
  welche Version in welchem Slot liegt.
- **Credits / Lizenzen:** zeigt, von wem welcher Teil stammt, siehe unten.
- **Credits / Lizenzen:** zeigt, von wem welcher Teil stammt.

## Was auf das NBT geschrieben wird

| Ort | Inhalt |
|---|---|
| `/var/opt/hmi/data/rw/NbtAndroidAutoRT/` | Die Einstellungsdateien der Seite, die iPhone-Kopplung (`carplay/`), `logs/`, `snapshots/`, die Datei `slot` und die beiden Slots `slot-a/` und `slot-b/`: jeder eine vollständige Version (das iDrive-Plugin mit seinen Seiten, `boot.sh`, die Programme, die Zertifikate, der Text von Valentins Erlaubnis) |
| `/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/` | Der kleine Lader, den iDrive lädt und der das Plugin eines Slots lädt, und sein Manifest |

Jede Datei wird erst als `.tmp` geschrieben, zurückgelesen und Byte für Byte verglichen und erst dann umbenannt. Der
Slot, der gerade geschrieben wird, ist solange markiert und wird erst in die Datei `slot` eingetragen, wenn er
vollständig ist: Eine abgebrochene Verbindung lässt nie eine halbe Version laufen. Lader und Manifest werden zusammen
getauscht. Jeder Befehl wird geprüft, bevor er gesendet wird: nichts außerhalb der beiden Ordner, keine Platzhalter.
Weitere Systemdateien werden nicht verändert. Nur im Arbeitsspeicher, nach dem nächsten Neustart weg: der Link
`/fs/ram3/nbt-aa-slot` auf den laufenden Slot, der Link der CarPlay-Anrufbibliothek
(`/opt/speech/lib/liba2i_client.so`, nur mit „Maintain Bluetooth“) und der Zustand des Dienstes in `/fs/ram3` und
`/dev/shmem`. Nach **Deinstallieren** das NBT neu starten.

Nur im Arbeitsspeicher, also bis zum nächsten Neustart: Ist „Maintain Bluetooth“ angehakt, hängt `boot.sh` bei jedem
Start die Anruf-Bibliothek des Pakets als `/opt/speech/lib/liba2i_client.so` der Freisprecheinrichtung ein
(Verknüpfung im Prozessmanager, siehe [../docs/CARPLAY.md](../docs/CARPLAY.md)). Der Dienst hält seinen Zustand in
`/fs/ram3` und `/dev/shmem`. Deshalb nach dem **Deinstallieren** das NBT neu starten.

## Ohne fertige App (Windows, macOS, Linux)

```
pip3 install "paramiko>=3.4,<4"   # paramiko 4+ kann das alte ssh-rsa des NBT nicht mehr
python3 nbt_aa_installer.py                  # Fenster
python3 nbt_aa_installer.py --cli install    # Terminal
```

Der Ordner `payload/` muss neben dem Skript liegen. Weitere Befehle ohne Fenster: `--cli uninstall`, `--cli logs`,
`--cli reboot` (NBT neu starten), `--cli credits`; `--slot a` / `--slot b` legt den Slot fest, `--dry-run` zeigt nur,
was geändert würde.

## Für Entwickler

- `python installer/make_payload.py [version]` sammelt die Dateien des Builds in `installer/payload/`, mit
  `manifest.json` (SHA-256 je Datei): `slot/` die Dateien eines Slots, `plugin/` Lader und Manifest, `rt/` was beide
  Slots teilen. Der Ordner wird nicht eingecheckt. Ohne Angabe heißt die Version `<UTC-Datum>-<Commit>`, dazu `+CLEAN`
  oder `+DIRTY`; der Installer schreibt sie in den Slot (`version`), Settings > About zeigt sie.
- `installer/build_windows.ps1` baut die Windows-.exe. `installer/build_mac.sh` baut die App auf einem Mac.
- Für Tests in einer QNX-VM gibt es versteckte Optionen: `--key <ssh-key>` und `--root <testverzeichnis>`. Damit wird
  unterhalb eines Testordners installiert statt im System.

## Credits und Lizenzen

Der Knopf **Credits / Lizenzen** im Installer zeigt, von wem welcher Teil stammt:

- Fast alles, was das Paket kann, stammt von **Valentin Radu** ([valinet](https://github.com/valinet/nbt-android-auto)):
  das Bild (`nbt_decoder`), CarPlay (`nbt_carplay`), der Ton über das Auto, Anrufe, die Listen im Kombiinstrument,
  die Seiten in iDrive und der NBT-Neustart (`nbt_reset`). Er hat diesem Projekt erlaubt, seine GPL-Programme in den
  Releases mitzuliefern. Der volle Text seiner Erlaubnis liegt als `PERMISSION-valinet-binary-releases.txt` im Paket
  und wird mit auf das NBT geschrieben.
- Der Android-Auto-Kern und der Controller-Code stammen aus **NBT-AAD** von nanaisu.
- Von diesem Projekt (JayJay3071) stammen der Installer, die CarPlay-Navigation im Kombiinstrument, die Skip-Tasten
  am Radio-Bedienteil und der Schutz vor Neustart-Schleifen.

Die fertigen Dateien eines Release stehen unter der PolyForm Noncommercial License 1.0.0: keine kommerzielle Nutzung.
Der Quelltext liegt auf <https://github.com/JayJay3071/nbt-android-auto>, Einzelheiten in `NOTICE.md`.

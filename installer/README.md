# NBT Android Auto Installer

Installiert CarPlay und Android Auto auf einem originalen BMW NBT (QNX). Danach gibt es unter **ConnectedDrive** den
Eintrag **CarPlay / Android Auto**. Der Installer braucht nur SSH-Zugang zum NBT: IP-Adresse und root-Passwort.
Das Passwort wird nirgends gespeichert. Das Fenster ist deutsch oder englisch, je nach Sprache des Computers.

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
     installieren. Das Paket hat jetzt andere Dateien und einen anderen Menüplatz. Der Installer erkennt das alte
     Paket und schreibt dann nichts, sondern sagt genau das. Die iPhone-Kopplung geht dabei verloren: Das iPhone fragt
     beim nächsten Einstecken noch einmal, ob es dem Gerät vertrauen soll.
   - Das Feld **Gateway** kann leer bleiben, siehe unten bei „System neu starten“.
4. Das NBT neu starten: die Frage des Installers mit Ja beantworten oder im Installer **NBT neu starten** klicken.
   Ohne Neustart erscheint der Menüeintrag nicht.
5. Telefon per USB anstecken und **ConnectedDrive → CarPlay / Android Auto** wählen. Ein iPhone fragt beim ersten Mal
   „Diesem Computer vertrauen?“. Die erste Verbindung eines iPhones dauert 2 bis 3 Minuten: eingesteckt und entsperrt
   lassen.

Fehlt der Eintrag nach dem Neustart, ist das NBT nicht dafür codiert (`REMOTE_HMI`, Option 6NR): siehe
[README](../README.md#menu-entry-does-not-appear).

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
- **Dienst neu starten** (Seite, OPTION) startet nur den Dienst neu, nicht das NBT.
- **System neu starten** (Seite, OPTION) startet nach einer Rückfrage das ganze NBT neu. Dafür braucht die Seite die
  Adresse des Gateways im Auto. Im Installer gibt es dafür das Feld **Gateway** mit dem Knopf **Suchen**: Der Knopf
  sucht das Gateway im Auto und trägt die gefundene Adresse ein. Bleibt das Feld leer und ist noch keine
  Adresse gespeichert, sucht der Installer beim Installieren selbst, zeigt die gefundene Adresse und speichert sie nur
  nach einem ausdrücklichen „Ja“ (Fenster: Ja/Nein-Frage, vorbelegt mit Nein; Terminal: „[yes/no]“, ohne Antwort gilt
  Nein); ohne „Ja“ bleibt es bei der Meldung im Protokollfenster. Eine gespeicherte Adresse bleibt unverändert. Eine
  im Feld stehende Adresse (getippt oder mit dem Knopf Suchen eingetragen; sie ist sichtbar) oder `--gateway` gilt als
  ausdrückliche Bestätigung. Schlägt das Schreiben oder
  Prüfen der Datei `gateway` fehl, wird ihr vorheriger Inhalt wiederhergestellt (eine Datei, die es nicht gab, wird
  wieder entfernt) und die Installation meldet einen Fehler. Findet er nichts, steht das im Protokollfenster, und die
  Seite meldet „Gateway not reachable“. Dann die IP-Adresse des Gateways (zeigen z. B. ISTA oder E-Sys an) von Hand
  ins Feld schreiben und noch einmal installieren. Eine eingetragene Adresse ersetzt die im Auto gespeicherte.
- **Schutz vor Neustart-Schleifen:** Startet das NBT dreimal in Folge innerhalb von drei Minuten nach dem Start des
  Dienstes neu, läuft der nächste Start ohne den Dienst. Dann das Telefon abstecken; der Start danach versucht es
  wieder. Passiert das zweimal ohne guten Start dazwischen, bleibt der Dienst aus, bis im Installer noch einmal
  **Installieren / Aktualisieren** geklickt wird. Der Installer zeigt den Stand des Schutzes im Protokollfenster.
  Mehr dazu im [README](../README.md#the-head-unit-restarts-again-and-again).

Die Texte der Seite auf dem NBT sind englisch.

Kabelloses CarPlay (über eine kleine Linux-Platine am USB-Anschluss) und kabelloses Android Auto (über einen Adapter)
stammen aus Valentins Fork und wurden von diesem Projekt nicht getestet:
[../docs/WIRELESS-BRIDGE.md](../docs/WIRELESS-BRIDGE.md), [../docs/WIRELESS.md](../docs/WIRELESS.md).

## Die Knöpfe des Installers

- **Installieren / Aktualisieren:** schreibt das Paket. Bei einem Update bleiben die Einstellungen und die
  iPhone-Kopplung erhalten.
- **Deinstallieren:** entfernt genau die beiden installierten Ordner. Danach das NBT neu starten.
- **NBT neu starten:** schickt nach einer Rückfrage denselben Neustart wie „System neu starten“ auf der Seite, aber
  direkt vom Computer an das Gateway des Autos. Das geht auch, wenn nichts (mehr) auf dem NBT installiert ist, und
  braucht kein Passwort.
- **Diagnose-Logs speichern:** lädt die Protokolle als ZIP herunter, z. B. für Fehlermeldungen. Darin stehen auch die
  Software-Version und die Uhr des NBT (`versions.txt`).
- **Credits / Lizenzen:** zeigt, von wem welcher Teil stammt.

## Was auf das NBT geschrieben wird

| Ort | Inhalt |
|---|---|
| `/var/opt/hmi/data/rw/NbtAndroidAutoRT/` | Der Dienst und seine Programme, Zertifikate, `boot.sh`, `restart.sh`, die Einstellungsdateien der Seite, die Adresse des Gateways (`gateway`), die iPhone-Kopplung (`carplay/`), `logs/`, `snapshots/`, der Text von Valentins Erlaubnis |
| `/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/` | iDrive-Plugin (Menüeintrag und Seite) |

Jede Datei wird erst als `.tmp` geschrieben, zurückgelesen und Byte für Byte verglichen und erst dann umbenannt. Weitere
Systemdateien werden nicht verändert.

Danach liest der Installer jede geschriebene Datei noch einmal vom NBT und vergleicht ihre SHA-256 auf dem Computer. Stimmt
eine nicht, gilt die Installation als **fehlgeschlagen** (kein „Fertig“, kein Neustart-Vorschlag, keine automatische
Wiederholung): einfach noch einmal installieren. Erst zuletzt kommen `VERSION` und `installed-manifest.json` (die Liste
der installierten Dateien mit SHA-256) in den Ordner. Beim nächsten Installieren und mit `--cli check` vergleicht der
Installer die Dateien auf dem NBT damit und meldet fehlende, veränderte und Dateien einer anderen Version (z. B. nach
einem abgebrochenen Update). `--cli check` liest nur.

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
`--cli restart` (NBT neu starten), `--cli check` (prüft die Installation, ändert nichts), `--cli credits`;
`--gateway <ip>` setzt die Adresse des Gateways (und gilt als ausdrückliche Bestätigung, sie zu speichern).
„NBT neu starten“ vom Computer nutzt eine gefundene Adresse nur für diesen einen Neustart und speichert nichts.

## Für Entwickler

- `python installer/make_payload.py [version]` sammelt die Dateien des Builds in `installer/payload/`.
  Die Datei `manifest.json` enthält SHA-256 je Datei und den Vertrag des Pakets: `contract` (1), `source_commit`
  (`--source-commit <40 Hex>`, sonst `null`), `build` (`script`, `provenance` mit `--provenance <relativer Pfad>`),
  `distribution` (SHA-256 über die nach Ziel sortierten Zeilen „Ziel, Tab, Modus, Tab, sha256, Zeilenende“ aller Dateien) und
  `required` (Ziele, ohne die das Paket nicht läuft). Der Installer prüft das vor dem ersten Schreiben und weigert sich
  bei jeder Abweichung; Pakete im Format von 2026.12.08 ohne `contract` werden wie bisher installiert (das Protokoll
  sagt, dass sie keinen Vertrag tragen). Der Ordner wird nicht eingecheckt.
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

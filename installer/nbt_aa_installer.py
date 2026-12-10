#!/usr/bin/env python3
"""NBT Android Auto installer.

Writes the CarPlay / Android Auto package (service + iDrive entry "CarPlay / Android Auto" under ConnectedDrive) to a
BMW NBT head unit over SSH. The user only enters the head unit's IP address and the root password (and, if the search does
not find it, the address of the car's gateway); nothing is stored on the computer.

What it changes on the head unit (and nothing else):
  /var/opt/hmi/data/rw/NbtAndroidAutoRT/        service binaries, certificates, boot.sh, restart.sh, vid.dpi, gateway
                                                (the car's gateway address for "Restart system", if given or if a
                                                found one was confirmed), the
                                                settings files of the iDrive page, logs/, snapshots/,
                                                carplay/ (iPhone pairing)
  /var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/  HMI plugin (menu entry)
Every file is written as <name>.tmp, read back and compared byte by byte, and only then renamed into place, so a
running HMI never sees a half-written file. Afterwards every written file is read back once more and its SHA-256
compared on this computer (a mismatch fails the install), then VERSION and the installed-manifest record
(installed-manifest.json) are written last. Uninstall removes exactly these two directories.

GUI:  python3 nbt_aa_installer.py
CLI:  python3 nbt_aa_installer.py --cli install|uninstall|logs|restart|check [--host 169.254.199.99] [--gateway 169.254.x.x]
Needs: Python 3.8+ with tkinter (GUI) and paramiko (pip install paramiko). The release builds bundle both.
"""
import argparse
import getpass
import hashlib
import io
import ipaddress
import json
import locale
import os
import queue
import re
import socket
import struct
import sys
import threading
import time
import zipfile
from pathlib import Path

try:
    import paramiko
except ImportError:  # shown nicely by the GUI / CLI below
    paramiko = None

APP_NAME = 'NBT Android Auto Installer'
DEFAULT_HOST = '169.254.199.99'
RT_DIR = '/var/opt/hmi/data/rw/NbtAndroidAutoRT'
PLUGIN_DIR = '/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto'
PAYLOAD_OVERRIDE = None     # development: --payload <dir>


def payload_dir():
    if PAYLOAD_OVERRIDE:
        return Path(PAYLOAD_OVERRIDE)
    base = Path(getattr(sys, '_MEIPASS', Path(__file__).resolve().parent))
    return base / 'payload'


# --------------------------------------------------------------------------------------------------------------------
# texts
def _is_german():
    names = [os.environ.get(k, '') for k in ('LC_ALL', 'LC_MESSAGES', 'LANG')]
    try:
        names.append(locale.getlocale()[0] or '')
    except ValueError:
        pass
    if sys.platform == 'win32':
        try:
            import ctypes
            if ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3ff == 0x07:
                return True
        except Exception:
            pass
    return any(n.lower().startswith(('de', 'german')) for n in names)


GERMAN = _is_german()
T = {
    'host': ('IP-Adresse des NBT', 'NBT IP address'),
    'port': ('Port', 'Port'),
    'user': ('Benutzer', 'User'),
    'password': ('Passwort', 'Password'),
    'install': ('Installieren / Aktualisieren', 'Install / Update'),
    'uninstall': ('Deinstallieren', 'Uninstall'),
    'logs': ('Diagnose-Logs speichern', 'Save diagnostic logs'),
    'credits': ('Credits / Lizenzen', 'Credits / licenses'),
    'restart': ('NBT neu starten', 'Restart NBT'),
    'confirm_restart': ('Das NBT jetzt neu starten? Der Bildschirm wird kurz schwarz, Radio und Navigation sind etwa '
                        'eine Minute weg.',
                        'Restart the NBT now? The screen goes black for a moment, radio and navigation are gone for '
                        'about a minute.'),
    'ask_restart': ('Installiert. Der Menuepunkt erscheint erst nach einem Neustart des NBT. Jetzt neu starten?',
                    'Installed. The menu entry only appears after a restart of the NBT. Restart now?'),
    'ask_restart_removed': ('Entfernt. Der Menuepunkt verschwindet erst nach einem Neustart des NBT. Jetzt neu starten?',
                            'Removed. The menu entry only disappears after a restart of the NBT. Restart now?'),
    'restart_sending': ('Sende den Neustart direkt an das Gateway %s ...',
                        'Sending the restart straight to the gateway %s ...'),
    'restart_no_gateway': ('Das Gateway %s ist nicht erreichbar (%s). Stimmt die Adresse, ist die Zuendung an?',
                           'The gateway %s cannot be reached (%s). Is the address right, is the ignition on?'),
    'restart_refused': ('Das NBT hat den Neustart abgelehnt (Antwort 7F 11 %02X).',
                        'The NBT refused the restart (answer 7F 11 %02X).'),
    'restart_no_answer': ('Das Gateway %s hat den Neustart nicht bestaetigt.',
                          'The gateway %s did not confirm the restart.'),
    'done_restart': ('Das NBT startet neu.', 'The NBT is restarting.'),
    'guard_was': ('HINWEIS: Der Neustart-Schutz hatte den automatischen Start abgeschaltet (%s). Das NBT war mehrmals '
                  'kurz nach dem Start des Dienstes neu gestartet. Der Schutz ist jetzt zurueckgesetzt. Tritt es wieder '
                  'auf: Telefon abstecken und die Diagnose-Logs melden.',
                  'NOTE: the restart guard had switched the automatic start off (%s). The head unit had restarted '
                  'several times shortly after the service started. The guard is reset now. If it happens again: '
                  'unplug the phone and report the diagnostic logs.'),
    'version_unknown': ('unbekannt (steht nicht mehr im Systemlog; nach einem NBT-Neustart steht sie wieder drin)',
                        'unknown (no longer in the system log; it is there again after a restart of the NBT)'),
    'clock_wrong': ('WARNUNG: Die Uhr des NBT steht auf %s. Mit falschem Datum bricht Android Auto die Verbindung zum '
                    'Telefon ab. Bitte Datum und Uhrzeit im iDrive einstellen.',
                    'WARNING: the clock of the NBT is at %s. With a wrong date Android Auto drops the connection to '
                    'the phone. Please set the date and time in iDrive.'),
    'intro': ('Laptop per Ethernet (ENET) mit dem Auto verbinden, Zuendung an, IP und root-Passwort eingeben.',
              'Connect the laptop to the car via Ethernet (ENET), ignition on, enter IP and root password.'),
    'confirm_uninstall': ('Android Auto wirklich vom NBT entfernen?', 'Really remove Android Auto from the NBT?'),
    'old_package': ('Auf dem NBT liegt ein Paket von 2026.11.28 oder aelter (%s). Dieses Paket hat andere Dateien und '
                    'einen anderen Menueplatz: bitte zuerst "Deinstallieren", das NBT neu starten und dann noch einmal '
                    '"Installieren / Aktualisieren". Es wurde nichts geschrieben.',
                    'The head unit has a package of 2026.11.28 or older (%s). This package has other files and another '
                    'menu place: please click "Uninstall" first, restart the NBT and then click "Install / Update" '
                    'again. Nothing was written.'),
    'done_install': ('Fertig. Jetzt das NBT neu starten (Knopf "NBT neu starten"). Danach im iDrive: %s.',
                     'Done. Now restart the NBT ("Restart NBT" button). Then in iDrive: %s.'),
    'done_uninstall': ('Entfernt. Nach dem naechsten Neustart des NBT ist der Menuepunkt weg.',
                       'Removed. The menu entry is gone after the next restart of the NBT.'),
    'busy': ('Bitte warten ...', 'Please wait ...'),
    'gateway_found': ('Gateway des Autos gefunden und gespeichert (fuer "NBT neu starten"): %s',
                      'Found and stored the gateway of the car (for "Restart NBT"): %s'),
    'gateway_confirm': ('Im Auto wurde ein Gateway gefunden: %s\nDiese Adresse auf dem NBT speichern (fuer "NBT neu '
                        'starten" auf der Seite)? Ohne Ja wird nichts gespeichert; die Adresse kann auch von Hand ins '
                        'Feld "Gateway" geschrieben werden.',
                        'A gateway was found in the car: %s\nStore this address on the head unit (for "Restart NBT" '
                        'on the page)? Without a yes nothing is stored; the address can also be typed into the '
                        '"Gateway" field.'),
    'gateway_not_stored': ('Gateway %s gefunden, aber nicht gespeichert (keine Bestaetigung). "NBT neu starten" auf '
                           'der Seite geht erst, wenn die Adresse eingetragen ist.',
                           'Gateway %s found but not stored (not confirmed). "Restart NBT" on the page only works '
                           'once the address is set.'),
    'gateway_write_failed': ('Die Gateway-Adresse konnte nicht sicher gespeichert werden (%s). Der vorherige Zustand '
                             'der Datei %s wurde wiederhergestellt.',
                             'The gateway address could not be stored safely (%s). The previous state of the file %s '
                             'was restored.'),
    'gateway_rollback_failed': ('Die Gateway-Adresse konnte nicht sicher gespeichert werden (%s), und die Datei %s '
                                'konnte nicht auf den vorherigen Zustand zurueckgesetzt werden (%s). Bitte pruefen.',
                                'The gateway address could not be stored safely (%s), and the file %s could not be '
                                'put back to its previous state (%s). Please check it.'),
    'gateway_missing': ('Gateway des Autos nicht gefunden: "NBT neu starten" auf der Seite geht erst, wenn seine '
                        'IP-Adresse eingetragen ist. Dazu die Adresse oben ins Feld "Gateway" schreiben (zeigen z. B. '
                        'ISTA oder der SSH-Patcher an) und noch einmal installieren.',
                        'The gateway of the car was not found: "Restart NBT" on the page only works once its IP '
                        'address is set. Enter it in the "Gateway" field above (shown e.g. by ISTA or the SSH '
                        'patcher) and install again.'),
    'gateway': ('Gateway (fuer "NBT neu starten")', 'Gateway (for "Restart NBT")'),
    'gateway_search': ('Suchen', 'Search'),
    'gateway_searching': ('Suche das Gateway des Autos ...', 'Searching for the gateway of the car ...'),
    'gateway_search_found': ('Gateway gefunden: %s', 'Gateway found: %s'),
    'gateway_search_none': ('Kein Gateway gefunden. Ist das Kabel am Auto und die Zuendung an? Die Adresse kann auch '
                            'von Hand eingetragen werden.',
                            'No gateway found. Is the cable in the car and the ignition on? The address can also be '
                            'entered by hand.'),
    'gateway_bad': ('Die Gateway-Adresse ist keine IPv4-Adresse: %s', 'The gateway address is not an IPv4 address: %s'),
    'gateway_stored': ('Gateway gespeichert (fuer "NBT neu starten"): %s', 'Stored the gateway (for "Restart NBT"): %s'),
    'no_paramiko': ('Das Python-Paket "paramiko" fehlt: pip install paramiko',
                    'The Python package "paramiko" is missing: pip install paramiko'),
    'error': ('Fehler', 'Error'),
}


def tr(key):
    return T[key][0 if GERMAN else 1]


# Who wrote what. Valentin Radu's permission for binary releases wants his notice, the full text of the permission and
# the link to the source wherever the software shows such information: at the start and under "Credits".
SOURCE_URL = 'https://github.com/JayJay3071/nbt-android-auto'
CREDITS = ('Since 2026.12.08 this package is built on Valentin Radu\'s fork, https://github.com/valinet/nbt-android-auto: '
           'the picture (nbt_decoder), CarPlay (nbt_carplay), the sound through the car, calls, the instrument '
           'cluster\'s lists, the iDrive pages and the head unit reset (nbt_reset) are his work. '
           'Copyright (c) 2026 Valentin Radu <valentin.radu@valinet.ro>\n'
           'Android Auto core and controller code: NBT-AAD, Copyright (c) 2026 nanaisu, '
           'https://github.com/Sq00ky/Supra-iDrive6-Android-Auto\n'
           'Source of everything, licenses: ' + SOURCE_URL)


def credits_text():
    """CREDITS plus the full text of Valentin Radu's permission from the payload."""
    path = payload_dir() / 'rt' / 'PERMISSION-valinet-binary-releases.txt'
    try:
        permission = path.read_text(encoding='utf-8')
    except OSError:
        permission = '(PERMISSION-valinet-binary-releases.txt is missing in the payload; see %s)' % SOURCE_URL
    return ('%s\n\nRequired Notice: Copyright (c) 2026 Valentin Radu <valentin.radu@valinet.ro>\n\n%s\n'
            'Source: %s (his programs in source form under GPL-3.0-only)' % (CREDITS, permission, SOURCE_URL))


class InstallError(Exception):
    pass


# --------------------------------------------------------------------------------------------------------------------
# SSH access (exec channels only: the NBT's sshd has no reliable SFTP)
class Nbt:
    def __init__(self, host, port, user, password=None, key_file=None, log=print):
        self.log = log
        self.client = paramiko.SSHClient()
        # Lay users cannot verify host keys; the link is a direct cable to the car. The fingerprint is logged.
        self.client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
        try:
            pkey = paramiko.RSAKey.from_private_key_file(key_file) if key_file else None
            self.client.connect(host, port=port, username=user, password=password, pkey=pkey,
                                disabled_algorithms={'pubkeys': ['rsa-sha2-512', 'rsa-sha2-256']} if pkey else None,
                                look_for_keys=False, allow_agent=False, timeout=20, banner_timeout=60,
                                auth_timeout=60)
        except paramiko.AuthenticationException:
            raise InstallError('Login failed: wrong user or password.' if not GERMAN else
                               'Anmeldung fehlgeschlagen: Benutzer oder Passwort falsch.')
        except paramiko.SSHException as exc:
            if 'host key' in str(exc).lower():
                raise InstallError('The NBT only offers ssh-rsa host keys, which paramiko %s no longer supports. '
                                   'Use paramiko 3.x: pip install "paramiko>=3.4,<4"' % paramiko.__version__)
            raise InstallError('SSH error: %s' % exc)
        except (socket.timeout, OSError) as exc:
            raise InstallError(('No connection to %s:%d (%s). Cable, IP address and ignition?' if not GERMAN else
                                'Keine Verbindung zu %s:%d (%s). Kabel, IP-Adresse und Zuendung pruefen.')
                               % (host, port, exc))
        key = self.client.get_transport().get_remote_server_key()
        self.log('SSH %s@%s:%d  host key %s %s' % (user, host, port, key.get_name(),
                                                   hashlib.sha256(key.asbytes()).hexdigest()[:32]))
        self.client.get_transport().set_keepalive(15)

    def close(self):
        self.client.close()

    def run(self, command, stdin=b'', timeout=120, check=True):
        channel = self.client.get_transport().open_session(timeout=20)
        channel.settimeout(timeout)
        channel.exec_command(command)
        if stdin:
            view = memoryview(stdin)
            for offset in range(0, len(view), 32768):
                channel.sendall(view[offset:offset + 32768])
        channel.shutdown_write()
        out, err = bytearray(), bytearray()
        deadline = time.monotonic() + timeout
        while True:
            while channel.recv_ready():
                out.extend(channel.recv(65536))
            while channel.recv_stderr_ready():
                err.extend(channel.recv_stderr(65536))
            if channel.exit_status_ready() and not channel.recv_ready() and not channel.recv_stderr_ready():
                break
            if time.monotonic() > deadline:
                channel.close()
                raise InstallError('Timeout: ' + command)
            time.sleep(0.02)
        code = channel.recv_exit_status()
        channel.close()
        if check and code != 0:
            raise InstallError('Command failed (%d): %s\n%s' % (code, command, (err or out).decode('utf-8', 'replace')))
        return code, bytes(out), bytes(err)

    def put(self, data, target, mode):
        """Write data to target atomically: target.tmp, read back, compare, chmod, rename."""
        tmp = target + '.tmp'
        self.run("cat > '%s'" % tmp, stdin=data)
        _, back, _ = self.run("cat '%s'" % tmp)
        if back != data:
            self.run("rm -f '%s'" % tmp, check=False)
            raise InstallError('Read-back mismatch: ' + target)
        self.run("chmod %s '%s' && mv '%s' '%s'" % (mode, tmp, tmp, target))


# --------------------------------------------------------------------------------------------------------------------
CONTRACT_VERSION = 1                    # the distribution contract this installer understands (make_payload.py)
RECORD_NAME = 'installed-manifest.json'  # written last into RT_DIR, next to VERSION
_HEX64 = re.compile(r'[0-9a-f]{64}')
_TARGET = re.compile(r'(%s|%s)/[A-Za-z0-9._-]+' % (re.escape(RT_DIR), re.escape(PLUGIN_DIR)))


def valid_target(target):
    """A target the installer may put into a shell command: a plain file name directly in one of the two install
    folders (never '.', '..' or anything with quotes, spaces, separators or shell characters)."""
    return (isinstance(target, str) and _TARGET.fullmatch(target) is not None
            and target.rsplit('/', 1)[1] not in ('.', '..'))


def valid_mode(mode):
    return isinstance(mode, str) and re.fullmatch(r'[0-7]{3,4}', mode) is not None


def distribution_digest(entries):
    r"""SHA-256 over one line per file, sorted by target: "<target>\t<mode>\t<sha256>\n". Identifies exactly one set
    of files; the same text as make_payload.distribution_digest()."""
    text = ''.join('%s\t%s\t%s\n' % (e['target'], e['mode'], e['sha256'])
                   for e in sorted(entries, key=lambda e: e['target']))
    return hashlib.sha256(text.encode('utf-8')).hexdigest()


def check_contract(manifest, log):
    """Preflight of the package on this computer, before anything is written. A manifest without "contract" is an
    upstream-format package: unchanged behaviour, the log only says it carries no distribution contract. A manifest
    with one must be exactly consistent, else InstallError. (The distribution digest and "required" are mandatory once
    "contract" is there: a stripped digest would otherwise turn the check off.)"""
    files = manifest['files']
    if 'contract' not in manifest:
        log('Package carries no distribution contract (upstream format): files checked one by one only.')
        return
    if manifest['contract'] != CONTRACT_VERSION:
        raise InstallError('Package refused: unknown distribution contract %r (this installer knows %d).'
                           % (manifest['contract'], CONTRACT_VERSION))
    targets = [e['target'] for e in files]
    if len(set(targets)) != len(targets):
        raise InstallError('Package refused: a target appears twice in the file list.')
    for entry in files:
        if not isinstance(entry.get('size'), int) or entry['size'] != len(entry['data']):
            raise InstallError('Package refused: size of %s does not match the manifest.' % entry['source'])
        if not re.fullmatch(r'[0-7]{3,4}', str(entry['mode'])):
            raise InstallError('Package refused: invalid mode for %s.' % entry['source'])
    commit = manifest.get('source_commit', False)
    if commit is not None and not (isinstance(commit, str) and re.fullmatch(r'[0-9a-f]{40}', commit)):
        raise InstallError('Package refused: "source_commit" must be a 40-digit hex commit or null.')
    build = manifest.get('build')
    if not isinstance(build, dict) or not isinstance(build.get('script'), str) or \
            not (build.get('provenance') is None or isinstance(build.get('provenance'), str)):
        raise InstallError('Package refused: "build" is missing or malformed.')
    stored = manifest.get('distribution')
    if not isinstance(stored, str) or not _HEX64.fullmatch(stored):
        raise InstallError('Package refused: "distribution" is missing or malformed.')
    if distribution_digest(files) != stored:
        raise InstallError('Package refused: the files do not match the distribution digest of the manifest '
                           '(files, targets or modes were changed or mixed).')
    required = manifest.get('required')
    if not isinstance(required, list) or not all(isinstance(t, str) for t in required):
        raise InstallError('Package refused: "required" is missing or malformed.')
    missing = [t for t in required if t not in targets]
    if missing:
        raise InstallError('Package refused: required files missing from the package: ' +
                           ', '.join(t.split('/')[-1] for t in missing))
    log('Package contract %d: distribution %s, source commit %s, %d required files present.'
        % (CONTRACT_VERSION, stored[:12], commit[:12] if commit else 'unknown', len(required)))


def load_manifest(log=print):
    directory = payload_dir()
    manifest_path = directory / 'manifest.json'
    if not manifest_path.exists():
        raise InstallError('Payload missing: ' + str(manifest_path))
    try:
        manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
        for entry in manifest['files']:
            entry['source'], entry['target'], entry['mode'], entry['sha256']   # all of them must be there
    except (ValueError, KeyError, TypeError, AttributeError) as exc:
        raise InstallError('Payload manifest unreadable: %s: %s' % (type(exc).__name__, exc))
    for entry in manifest['files']:
        # target and mode go into shell commands on the head unit: checked for every package, before any command
        if not valid_target(entry['target']):
            raise InstallError('Package refused: invalid target %r (only plain file names in the two install '
                               'folders are allowed).' % (entry['target'],))
        if not valid_mode(entry['mode']):
            raise InstallError('Package refused: invalid mode %r for %s (octal digits only).'
                               % (entry['mode'], entry['target']))
    for entry in manifest['files']:
        try:
            data = (directory / entry['source']).read_bytes()
        except OSError as exc:
            raise InstallError('Payload file missing: %s (%s)' % (entry['source'], exc))
        if hashlib.sha256(data).hexdigest() != entry['sha256']:
            raise InstallError('Payload damaged: ' + entry['source'])
        entry['data'] = data
    check_contract(manifest, log)
    return manifest


def read_remote(nbt, path):
    """Content of a file on the head unit (the exec channel's cat), None if it cannot be read. Only reads."""
    code, out, _ = nbt.run("cat '%s'" % path, check=False)
    return out if code == 0 else None


def installed_record(manifest):
    """What is written next to VERSION when everything else is written and verified."""
    files = [{'target': e['target'], 'mode': e['mode'], 'size': len(e['data']), 'sha256': e['sha256']}
             for e in sorted(manifest['files'], key=lambda e: e['target'])]
    return {'record': 1, 'version': manifest.get('version', '?'), 'contract': manifest.get('contract'),
            'source_commit': manifest.get('source_commit'), 'distribution': distribution_digest(manifest['files']),
            'files': files}


def parse_record(raw):
    """The installed-manifest record as read from the head unit (untrusted: its targets go into shell commands)."""
    try:
        record = json.loads(raw.decode('utf-8'))
        if record['record'] != 1 or not isinstance(record['version'], str):
            raise ValueError('not a record of this installer')
        for entry in record['files']:
            if not valid_target(entry['target']) or not _HEX64.fullmatch(entry['sha256']):
                raise ValueError('invalid entry')
    except (ValueError, KeyError, TypeError, UnicodeDecodeError) as exc:
        raise ValueError(str(exc))
    return record


def inspect_installation(nbt, log, root='', manifest=None):
    """Reads only. Compares the files on the head unit with the installed-manifest record and reports missing,
    modified and other-version files (a file equal to the one in `manifest` while the record says otherwise: an
    interrupted update that left old and new files side by side). Returns a dict whose "status" is "none" (nothing
    installed), "unrecorded" (VERSION but no record: an older installer or an install that did not finish),
    "unreadable" (record damaged), "complete" or "damaged"."""
    rt = root + RT_DIR
    result = {'status': 'none', 'version': None, 'missing': [], 'modified': [], 'other_version': [], 'ok': 0,
              'version_file': None}
    version_raw = read_remote(nbt, rt + '/VERSION')
    result['version_file'] = version_raw.decode('ascii', 'replace').strip() if version_raw is not None else None
    raw = read_remote(nbt, rt + '/' + RECORD_NAME)
    if raw is None:
        if version_raw is not None:
            result['status'] = 'unrecorded'
            log('Installation check: VERSION %s but no installed-manifest record (installed by an older installer, '
                'or an install that did not finish); the files cannot be compared.' % result['version_file'])
        else:
            log('Installation check: nothing installed.')
        return result
    try:
        record = parse_record(raw)
    except ValueError as exc:
        result['status'] = 'unreadable'
        log('Installation check: the installed-manifest record is damaged (%s).' % exc)
        return result
    result['version'] = record['version']
    new = {e['target']: e['sha256'] for e in manifest['files']} if manifest else {}
    for entry in record['files']:
        data = read_remote(nbt, root + entry['target'])
        if data is None:
            result['missing'].append(entry['target'])
        elif hashlib.sha256(data).hexdigest() == entry['sha256']:
            result['ok'] += 1
        elif new.get(entry['target']) == hashlib.sha256(data).hexdigest():
            result['other_version'].append(entry['target'])
        else:
            result['modified'].append(entry['target'])
    version_differs = result['version_file'] != record['version']
    if result['missing'] or result['modified'] or result['other_version'] or version_differs:
        result['status'] = 'damaged'
        log('Installation check: record says %s (%d files); %d ok, %d missing, %d modified, %d from another version.'
            % (record['version'], len(record['files']), result['ok'], len(result['missing']),
               len(result['modified']), len(result['other_version'])))
        if version_differs:
            log('  VERSION says %s, the record says %s: the install did not finish.'
                % (result['version_file'] or '(missing)', record['version']))
        for label, key in (('missing', 'missing'), ('modified', 'modified'), ('other version', 'other_version')):
            for target in result[key]:
                log('  %-13s %s' % (label, target))
    else:
        result['status'] = 'complete'
        log('Installation check: version %s, all %d files match the record.' % (record['version'], result['ok']))
    return result


def verify_written(nbt, log, root, files):
    """After the last write: read every written target back and compare its SHA-256 on this computer. A mismatch
    is a failed install (never success); nothing is retried."""
    bad = []
    for entry in files:
        data = read_remote(nbt, root + entry['target'])
        if data is None:
            bad.append((entry['target'], 'cannot be read back'))
        elif hashlib.sha256(data).hexdigest() != entry['sha256']:
            bad.append((entry['target'], 'differs from the package after writing'))
    if bad:
        for target, why in bad:
            log('  VERIFY FAILED %s: %s' % (target, why))
        raise InstallError('Install failed: %d of %d files did not verify after writing (%s). The installation is '
                           'incomplete; do not restart the NBT, run the installation again.'
                           % (len(bad), len(files), ', '.join(t.split('/')[-1] for t, _ in bad)))
    log('Verified: all %d files read back with matching SHA-256.' % len(files))


def preflight(nbt, log, root):
    code, out, _ = nbt.run('uname -s; uname -m; uname -r', check=False)
    info = out.decode('utf-8', 'replace').split()
    log('System: ' + ' '.join(info))
    if not info or info[0] != 'QNX':
        raise InstallError('This is not a QNX head unit (uname: %s).' % ' '.join(info))
    checks = [
        ("test -d '%s/var/opt/hmi/data/rw'" % root, 'HMI data directory /var/opt/hmi/data/rw', True),
        ("test -x '%s/opt/mm/bin/NmeCmdLine'" % root, 'Cinemo NmeCmdLine (video decoder)', True),
        ("test -f '%s/opt/mm/lib/cinemo/cinemo_classes.xml'" % root, 'Cinemo configuration', True),
        ("test -f '%s/opt/sys/lib/libsys_dsi_colibry.so.3'" % root, 'DSI library (iDrive controller)', False),
        ("test -e '%s/dev/DisplayManager:0'" % root, 'DisplayManager', False),
    ]
    for command, what, required in checks:
        ok = nbt.run(command, check=False)[0] == 0
        log(('  ok      ' if ok else ('  MISSING ' if required else '  warning ')) + what)
        if required and not ok:
            raise InstallError('Unsupported head unit: %s not found. Only the original NBT is supported.' % what)
    if nbt.run('test -d /opt/hmi/ID5/data/ro/Plugins/NbtAad -o -d /var/opt/hmi/data/rw/Plugins/NbtAad',
               check=False)[0] == 0:
        log('  warning another Android Auto solution (NbtAad) is installed - do not run both at once')
    probe = root + RT_DIR + '/.write-test'
    nbt.run("mkdir -p '%s' '%s'" % (root + RT_DIR, root + PLUGIN_DIR))
    if nbt.run("touch '%s' && rm -f '%s'" % (probe, probe), check=False)[0] != 0:
        raise InstallError('The HMI data directory is read-only.')


def versions(nbt, log, root=''):
    """What the head unit is: software versions and its clock, logged and returned as text for the diagnostic zip.
    Only reads. Most "menu entry missing" reports came without the NBT version, and a clock at 1 January 2000 (two
    users) makes Android Auto's TLS fail."""
    _, out, _ = nbt.run("echo \"@date `date`\"; echo \"@year `date +%%Y`\"; echo '--- sloginfo: Application Version'; "
                        "sloginfo 2>/dev/null | grep 'Application Version' | sed 3q; "
                        "echo '--- %s/opt/hmi/data/ro/version.txt'; cat '%s/opt/hmi/data/ro/version.txt' 2>&1; "
                        "echo '--- ls %s/opt/hmi'; ls '%s/opt/hmi' 2>&1; echo '--- uname -a'; uname -a"
                        % (root, root, root, root), check=False)
    text = out.decode('utf-8', 'replace')
    found = re.search(r'Application Version:\s*(\S+)', text)
    hmi = re.search(r'version\.txt\n(.*?)\n--- ls', text, re.S)
    hmi = ' '.join(hmi.group(1).split())[:160] if hmi else '?'
    date = re.search(r'^@date (.*)$', text, re.M)
    year = re.search(r'^@year (\d{4})', text, re.M)
    lines = ['NBT version: ' + (found.group(1) if found else tr('version_unknown')),
             'HMI version: ' + hmi,
             'NBT clock:   ' + (date.group(1).strip() if date else '?')]
    if year and int(year.group(1)) < 2020:
        lines.append(tr('clock_wrong') % date.group(1).strip())
    for line in lines:
        log(line)
    return '\n'.join(lines) + '\n\n' + text


def reset_head_unit(gateway, timeout=5.0):
    """Restart of the head unit from this computer: UDS 11 01 (hardReset) to the head unit (0x63) through the HSFZ port
    6801 of the car's gateway. The same request as the page's "Restart NBT" (nbt_reset on the head unit,
    src/idrive/reboot/nbt_reset.c) and Tool32's STEUERGERAETE_RESET; nothing has to be installed on the head unit for
    it, and no login is needed. Never /sbin/shutdown: that locks the boot until the battery is disconnected."""
    def exact(sock, count):
        data = b''
        while len(data) < count:
            piece = sock.recv(count - len(data))
            if not piece:
                raise ConnectionError('connection closed')
            data += piece
        return data

    request = struct.pack('>IH', 4, 0x0001) + bytes((0xF4, 0x63, 0x11, 0x01))   # tester F4 -> head unit 63
    try:
        with socket.create_connection((gateway, 6801), timeout=timeout) as sock:
            sock.settimeout(timeout)
            sock.sendall(request)
            for _ in range(8):
                length, control = struct.unpack('>IH', exact(sock, 6))
                if length < 2 or length > 256:
                    break
                body = exact(sock, length)
                if control == 0x0002:                       # the gateway's ack of our request
                    continue
                if length >= 4 and body[2:4] == b'\x51\x01':
                    return                                  # accepted, the head unit reboots
                if length >= 5 and body[2:4] == b'\x7f\x11':
                    if body[4] == 0x78:                     # responsePending
                        continue
                    raise InstallError(tr('restart_refused') % body[4])
                break
    except OSError as exc:                                  # no route, refused, timeout, closed
        raise InstallError(tr('restart_no_gateway') % (gateway, exc))
    raise InstallError(tr('restart_no_answer') % gateway)


def stored_gateway(nbt, root=''):
    """The gateway address the installer stored on the head unit, '' if there is none."""
    _, out, _ = nbt.run("cat '%s/gateway'" % (root + RT_DIR), check=False)
    try:
        return checked_gateway(out.decode('ascii', 'replace'))
    except InstallError:
        return ''


def restart(host, log, gateway='', stored=None):
    """"Restart NBT": the gateway from the field, else searched from this computer, else stored() (the address kept
    on the head unit, which needs the login), then the reset straight to the gateway. Works with nothing installed."""
    if not gateway:
        log(tr('gateway_searching'))
        gateway = find_gateway(host)
    if not gateway and stored:
        gateway = stored()
    if not gateway:
        raise InstallError(tr('gateway_search_none'))
    log(tr('restart_sending') % gateway)
    reset_head_unit(gateway)
    log(tr('done_restart'))


def ask_gateway_dialog(messagebox, address, answer):
    """Runs on the window's thread: the yes/no question about storing a found gateway, default no. Always releases
    the install thread that waits for the answer; anything but an explicit yes is a no."""
    try:
        answer['value'] = messagebox.askyesno(APP_NAME, tr('gateway_confirm') % address,
                                              default=messagebox.NO) is True
    except Exception:
        answer['value'] = False
    finally:
        answer['event'].set()


def gui_gateway_confirm(post):
    """The confirm_gateway callback of the window: hands the question to the window's thread through post() and waits
    for the answer."""
    def confirm(address):
        answer = {'event': threading.Event(), 'value': False}
        post(('\0askgateway', address, answer))
        answer['event'].wait()
        return answer['value']
    return confirm


def cli_confirm(text):
    """Explicit confirmation on the terminal: only yes counts. There is deliberately no option to skip it, and
    without an answer (no terminal, end of input) the answer is no."""
    print(text)
    try:
        return input('[yes/no] ').strip().lower() in ('y', 'yes', 'j', 'ja')
    except EOFError:
        return False


def find_gateway(nbt_host, timeout=3.0):
    """IP address of the car's gateway (ZGW), or None: HSFZ vehicle identification, a UDP broadcast to port 6811 on
    the ENET link. The page's "Restart NBT" sends its reset through the gateway, and the head unit cannot find it
    itself (it has no route to the broadcast address), so the installer asks from the laptop."""
    try:
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe.connect((nbt_host, 9))            # no packet is sent: only picks the interface towards the car
        local = probe.getsockname()[0]
        probe.close()
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    except OSError:
        return None
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        sock.bind((local, 0))
        sock.sendto(struct.pack('>IH', 0, 0x0011),
                    ('169.254.255.255' if local.startswith('169.254.') else '255.255.255.255', 6811))
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            sock.settimeout(max(0.1, deadline - time.monotonic()))
            data, sender = sock.recvfrom(512)
            # the answer: u32 length, u16 control, then "DIAGADR..BMWMAC..BMWVIN.."
            if len(data) >= 6 and b'DIAGADR' in data and sender[0] != nbt_host:
                return sender[0]
    except OSError:                             # timeout, no route, blocked by a firewall
        pass
    finally:
        sock.close()
    return None


def write_gateway(nbt, log, path, address):
    """Stores address in the gateway file with rollback: the old content is restored (a file that did not exist is
    removed again) if the write or the read-back of the result fails. Raises InstallError in every failure case, so a
    failed write is never reported as done; the file is never left half written."""
    data = (address + '\n').encode('ascii')
    existed = nbt.run("test -e '%s'" % path, check=False)[0] == 0
    previous = nbt.run("cat '%s'" % path)[1] if existed else b''
    try:
        nbt.put(data, path, '644')                       # tmp file, read back, compare, rename
        _, back, _ = nbt.run("cat '%s'" % path)          # and the file itself, after the rename
        if back != data:
            raise InstallError('Read-back mismatch: ' + path)
    except (InstallError, OSError, EOFError) as exc:     # a lost connection (EOFError, OSError) is a failure too
        problem = str(exc) or type(exc).__name__
        try:
            nbt.run("rm -f '%s.tmp'" % path, check=False)
            if existed:
                nbt.put(previous, path, '644')
                _, back, _ = nbt.run("cat '%s'" % path)
                if back != previous:
                    raise InstallError('Read-back mismatch: ' + path)
            else:
                nbt.run("rm -f '%s'" % path)
                if nbt.run("test -e '%s'" % path, check=False)[0] == 0:
                    raise InstallError('still present: ' + path)
        except (InstallError, OSError, EOFError) as again:
            raise InstallError(tr('gateway_rollback_failed') % (problem, path, again))
        raise InstallError(tr('gateway_write_failed') % (problem, path))


def decide_gateway(nbt, log, gateway, confirm):
    """The gateway address install() may store, and whether the user gave it: (address, explicit). An address typed
    by the user (--gateway, the Gateway field) is explicit. A found address (HSFZ vehicle identification) is stored only
    if confirm(address) answers True; without confirm, or on a no, it is shown and not stored. A stored, non-empty
    file is kept and nothing is searched."""
    path = RT_DIR + '/gateway'
    if gateway:
        return gateway, True
    if nbt.run("test -s '%s'" % path, check=False)[0] == 0:
        return '', False
    found = find_gateway(nbt.client.get_transport().getpeername()[0])
    if not found:
        log(tr('gateway_missing'))
        return '', False
    if confirm is not None and confirm(found):
        return found, False
    log(tr('gateway_not_stored') % found)
    return '', False


def install(nbt, log, root='', gateway='', confirm_gateway=None):
    """confirm_gateway(address) -> bool: asked when the search finds the car's gateway and none is stored; the address
    is written only on True. No callback means no."""
    manifest = load_manifest(log)
    log('Package %s, %d files' % (manifest.get('version', '?'), len(manifest['files'])))
    preflight(nbt, log, root)
    versions(nbt, log, root)
    nbt.run("chmod 700 '%s'" % (root + RT_DIR))
    # The package up to 2026.11.28 (sound as a Bluetooth music device: iap.sh) has other programs, settings files and
    # another menu place. This one has only been installed on a head unit without it, so it does not go on top of it.
    if nbt.run("test -f '%s/iap.sh'" % (root + RT_DIR), check=False)[0] == 0:
        _, old, _ = nbt.run("cat '%s/VERSION'" % (root + RT_DIR), check=False)
        raise InstallError(tr('old_package') % (old.decode('ascii', 'replace').strip() or '?'))
    # what is on the head unit now, against its own installed-manifest record (reads only; the install below
    # rewrites every file of the package, so a mixed or incomplete installation is repaired, not refused)
    log('Checking the installed files (read only) ...')
    inspect_installation(nbt, log, root, manifest)
    # the manifest of the plugin goes last: the HMI must never see a half package
    files = sorted(manifest['files'], key=lambda e: e['target'].endswith('.manifest'))
    # the gateway (for "Restart NBT"): decided, with the user's answer if the address was only found, before the first
    # file is written; an address the user typed wins (it also replaces a stored one); else a stored one stays
    to_store, explicit = '', False
    if any(e['target'].endswith('/nbt_reset') for e in files) and not root:
        to_store, explicit = decide_gateway(nbt, log, gateway, confirm_gateway)
    for entry in files:
        target = root + entry['target']
        log('  write %-46s %8d bytes' % (entry['target'].split('/')[-1], len(entry['data'])))
        nbt.put(entry['data'], target, entry['mode'])
    dpi = root + RT_DIR + '/vid.dpi'
    nbt.run("test -f '%s' || echo 100 > '%s'" % (dpi, dpi))
    nbt.run("rm -f '%s/disabled'" % (root + RT_DIR))
    # the restart guard of boot.sh ("<fast starts> <starts skipped>"): an install / update gives it a fresh start
    _, guard, _ = nbt.run("cat '%s/boot.guard'" % (root + RT_DIR), check=False)
    guard = guard.decode('ascii', 'replace').split()
    if len(guard) == 2 and guard[1].isdigit() and int(guard[1]) > 0:
        log(tr('guard_was') % ' '.join(guard))
    nbt.run("rm -f '%s/boot.guard'" % (root + RT_DIR))
    if to_store:
        write_gateway(nbt, log, RT_DIR + '/gateway', to_store)
        log(tr('gateway_stored' if explicit else 'gateway_found') % to_store)
    # every written file is read back once more and compared on this computer before the version is declared; the
    # installed-manifest record goes last, so a missing or older record always means "did not finish"
    verify_written(nbt, log, root, files)
    nbt.put((str(manifest.get('version', '?')) + '\n').encode('utf-8'), root + RT_DIR + '/VERSION', '644')
    record = json.dumps(installed_record(manifest), indent=1, sort_keys=True) + '\n'
    nbt.put(record.encode('utf-8'), root + RT_DIR + '/' + RECORD_NAME, '644')
    _, out, _ = nbt.run("ls -l '%s' '%s'" % (root + RT_DIR, root + PLUGIN_DIR), check=False)
    log(out.decode('utf-8', 'replace').rstrip())
    log(tr('done_install') % menu_place(files))


def check_installation(nbt, log, root=''):
    """CLI "check": reads only. Fails (InstallError) unless the installation is complete and matches its record."""
    try:
        manifest = load_manifest(log)
    except InstallError as exc:      # no package next to the installer: the record alone is still checked
        log('(no package to compare with: %s)' % exc)
        manifest = None
    result = inspect_installation(nbt, log, root, manifest)
    if result['status'] != 'complete':
        raise InstallError('Installation check: %s.' % {
            'none': 'nothing is installed', 'unrecorded': 'no installed-manifest record, completeness unknown',
            'unreadable': 'the installed-manifest record is damaged',
            'damaged': 'missing %d, modified %d, from another version %d files%s' % (
                len(result['missing']), len(result['modified']), len(result['other_version']),
                '' if result['version_file'] == result['version'] else ', VERSION differs from the record')
        }[result['status']])
    return result


def menu_place(files):
    """Where iDrive shows the entry, from the plugin description in the package: its menu and its name."""
    for entry in files:
        if entry['target'].endswith('/NbtAndroidAuto.xml'):
            text = entry['data'].decode('utf-8', 'replace')
            found = re.search(r'<pluginApp applicationType="(\w+)"[^>]*\btext="([^"]+)"', text)
            if found:
                menu = {'OnlineServices': 'ConnectedDrive'}.get(found.group(1), found.group(1))
                return '%s -> %s' % (menu, found.group(2))
    return 'ConnectedDrive -> CarPlay / Android Auto'


def uninstall(nbt, log, root=''):
    """Removes the two folders. Returns the gateway address that was stored there ('' if none), for a restart."""
    preflight_root = root + '/var/opt/hmi/data/rw'
    if nbt.run("test -d '%s'" % preflight_root, check=False)[0] != 0:
        raise InstallError('HMI data directory not found.')
    gateway = stored_gateway(nbt, root)
    nbt.run("test -d '%s' && touch '%s/disabled'" % (root + RT_DIR, root + RT_DIR), check=False)
    if not root:
        log('  stopping the Android Auto service')
        nbt.run('slay -f -Q -s TERM native_service', check=False)
        nbt.run('slay -f -Q -s TERM nbt_cluster', check=False)     # hides its cluster graphics on exit
        time.sleep(3)
        # iPod-over-Bluetooth helpers (iap.sh ends them itself when the service is gone; this is the safety net)
        for name in ('nbt_aa_ipod', 'nbt_ipod_tap', 'nbt_a2i_play'):
            nbt.run('slay -f -Q -s KILL %s' % name, check=False)
    for directory in (PLUGIN_DIR, RT_DIR):
        nbt.run("rm -r '%s'" % (root + directory), check=False)
        still = nbt.run("test -e '%s'" % (root + directory), check=False)[0] == 0
        log('  %s %s' % ('NOT removed' if still else 'removed', directory))
        if still:
            raise InstallError('Could not remove ' + directory)
    log(tr('done_uninstall'))
    return gateway


def save_logs(nbt, log, target_zip, root=''):
    sources = []
    for directory in (root + RT_DIR + '/logs', root + RT_DIR + '/logs.prev', root + RT_DIR + '/snapshots'):
        code, out, _ = nbt.run("ls '%s'" % directory, check=False)
        if code == 0:
            sources += [directory + '/' + name for name in out.decode('utf-8', 'replace').split()]
    sources += ['/fs/ram3/nbt-aa-plugin.log', '/fs/ram3/nbt-aa-boot.log', '/fs/ram3/nbt-aa-state', '/fs/ram3/nbt-cluster.log',
                '/fs/ram3/nbt-aa-native/iap.log', '/fs/ram3/nbt-aa-native/btipod.log',
                '/fs/ram3/nbt-aa-native/sound.log', root + RT_DIR + '/iap.off',
                '/fs/ram3/nbt-aa-native/native.log', '/fs/ram3/nbt-a2i-shim.log', '/fs/ram3/nbt-cp-bt-mode',
                '/fs/ram3/nbt-aa-native/decoder.notes', '/fs/ram3/nbt-reboot.log', root + RT_DIR + '/gateway',
                root + RT_DIR + '/VERSION', root + RT_DIR + '/vid.dpi',
                root + RT_DIR + '/sessions.log', root + RT_DIR + '/sessions.log.1',
                root + RT_DIR + '/boot.guard', root + RT_DIR + '/boot.guard.log']
    count = 0
    with zipfile.ZipFile(target_zip, 'w', zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('versions.txt', versions(nbt, log, root))
        for path in sources:
            code, data, _ = nbt.run("cat '%s'" % path, check=False)
            if code == 0:
                archive.writestr(path.lstrip('/'), data)
                count += 1
        _, data, _ = nbt.run('uname -a; ls -l %s %s; pidin 2>&1 | grep -e native_service -e nbt_ -e NmeCmdLine'
                             % (root + RT_DIR, root + PLUGIN_DIR), check=False)
        archive.writestr('overview.txt', data)
    log('%d files saved: %s' % (count, target_zip))


def checked_gateway(text):
    """The gateway field as an IPv4 address, '' if empty; InstallError if it is something else (it goes into a file
    the head unit's page passes to a program)."""
    text = text.strip()
    if not text:
        return ''
    try:
        return str(ipaddress.IPv4Address(text))
    except ValueError:
        raise InstallError(tr('gateway_bad') % text)


# --------------------------------------------------------------------------------------------------------------------
def run_cli(args):
    if args.cli == 'credits':
        print(credits_text())
        return
    if args.cli == 'restart':
        def stored():   # only when the gateway is neither given nor found: ask the head unit, which needs the login
            if paramiko is None:
                return ''
            secret = None if args.key else getpass.getpass('%s %s@%s: ' % (tr('password'), args.user, args.host))
            nbt = Nbt(args.host, args.port, args.user, password=secret, key_file=args.key)
            try:
                return stored_gateway(nbt)
            finally:
                nbt.close()
        restart(args.host, print, checked_gateway(args.gateway), stored)
        return
    if paramiko is None:
        sys.exit(tr('no_paramiko'))
    password = None if args.key else getpass.getpass('%s %s@%s: ' % (tr('password'), args.user, args.host))
    nbt = Nbt(args.host, args.port, args.user, password=password, key_file=args.key)
    try:
        if args.cli == 'logs':
            save_logs(nbt, print, args.output or 'nbt-aa-logs-%s.zip' % time.strftime('%Y%m%d-%H%M%S'),
                      args.root)
        elif args.cli == 'install':
            install(nbt, print, args.root, checked_gateway(args.gateway),
                    lambda address: cli_confirm(tr('gateway_confirm') % address))
        elif args.cli == 'check':
            check_installation(nbt, print, args.root)
        else:
            uninstall(nbt, print, args.root)
    finally:
        nbt.close()


def run_gui(args):
    import tkinter as tk
    from tkinter import filedialog, messagebox, scrolledtext, ttk

    root = tk.Tk()
    root.title(APP_NAME)
    root.minsize(640, 460)
    frame = ttk.Frame(root, padding=12)
    frame.pack(fill='both', expand=True)
    ttk.Label(frame, text=tr('intro'), wraplength=600).grid(row=0, column=0, columnspan=4, sticky='w', pady=(0, 10))
    fields = {}
    for row, (key, default, show) in enumerate([('host', args.host, ''), ('port', str(args.port), ''),
                                                 ('user', args.user, ''), ('password', '', '*')], start=1):
        ttk.Label(frame, text=tr(key)).grid(row=row, column=0, sticky='w', pady=2)
        var = tk.StringVar(value=default)
        ttk.Entry(frame, textvariable=var, show=show, width=32).grid(row=row, column=1, sticky='w', pady=2)
        fields[key] = var
    # the car's gateway for the page's "Restart NBT": empty = the installer searches while installing and asks before it
    # stores what it found
    ttk.Label(frame, text=tr('gateway')).grid(row=5, column=0, sticky='w', pady=2)
    fields['gateway'] = tk.StringVar(value=args.gateway)
    ttk.Entry(frame, textvariable=fields['gateway'], width=32).grid(row=5, column=1, sticky='w', pady=2)
    buttons = ttk.Frame(frame)
    buttons.grid(row=6, column=0, columnspan=4, sticky='w', pady=10)
    output = scrolledtext.ScrolledText(frame, height=16, state='disabled', font=('Courier', 9))
    output.grid(row=7, column=0, columnspan=4, sticky='nsew')
    frame.rowconfigure(7, weight=1)
    frame.columnconfigure(3, weight=1)
    messages = queue.Queue()
    widgets = []

    def log(text):
        messages.put(str(text))

    def pump():
        while not messages.empty():
            item = messages.get()
            if isinstance(item, tuple):         # ('\0askgateway', address, answer)
                ask_gateway_dialog(messagebox, item[1], item[2])
                continue
            if item == '\0done':
                for widget in widgets:
                    widget.configure(state='normal')
                continue
            if item.startswith('\0gateway '):
                fields['gateway'].set(item.split(' ', 1)[1])
                continue
            if item.startswith('\0askrestart '):
                if messagebox.askyesno(APP_NAME, tr(item.split(' ', 1)[1])):
                    start('restart')
                continue
            output.configure(state='normal')
            output.insert('end', item + '\n')
            output.see('end')
            output.configure(state='disabled')
        root.after(100, pump)

    def start(action, extra=None):
        if paramiko is None and action != 'restart':
            messagebox.showerror(tr('error'), tr('no_paramiko'))
            return
        try:
            port = int(fields['port'].get())
        except ValueError:
            messagebox.showerror(tr('error'), 'Port?')
            return
        host, user, password = fields['host'].get().strip(), fields['user'].get().strip(), fields['password'].get()
        try:
            gateway = checked_gateway(fields['gateway'].get())
        except InstallError as exc:
            messagebox.showerror(tr('error'), str(exc))
            return
        for widget in widgets:
            widget.configure(state='disabled')
        log('--- ' + time.strftime('%H:%M:%S') + ' ' + tr('busy'))

        def stored():   # "Restart NBT" with no gateway given or found: the address kept on the head unit
            if paramiko is None or not (password or args.key):
                return ''
            try:
                connection = Nbt(host, port, user, password=password or None, key_file=args.key, log=log)
            except InstallError:
                return ''
            try:
                return stored_gateway(connection)
            finally:
                connection.close()

        def work():
            nbt = None
            ask = ''
            try:
                if action == 'restart':   # straight to the gateway: no login, nothing installed needed
                    restart(host, log, gateway, stored)
                    return
                nbt = Nbt(host, port, user, password=password or None, key_file=args.key, log=log)
                if action == 'logs':
                    save_logs(nbt, log, extra, args.root)
                elif action == 'install':
                    install(nbt, log, args.root, gateway, gui_gateway_confirm(messages.put))
                    ask = '' if args.root else 'ask_restart'
                else:
                    kept = uninstall(nbt, log, args.root)
                    if kept and not gateway:
                        messages.put('\0gateway ' + kept)   # the folder with it is gone: keep it in the field
                    ask = '' if args.root else 'ask_restart_removed'
            except InstallError as exc:
                log('%s: %s' % (tr('error'), exc))
            except Exception as exc:  # unexpected: show it instead of dying silently
                log('%s: %s: %s' % (tr('error'), type(exc).__name__, exc))
            finally:
                if nbt:
                    nbt.close()
                messages.put('\0done')
                if ask:
                    messages.put('\0askrestart ' + ask)

        threading.Thread(target=work, daemon=True).start()

    def do_search():
        host = fields['host'].get().strip()
        for widget in widgets:
            widget.configure(state='disabled')
        log(tr('gateway_searching'))

        def work():
            found = find_gateway(host)
            if found:
                messages.put('\0gateway ' + found)
                log(tr('gateway_search_found') % found)
            else:
                log(tr('gateway_search_none'))
            messages.put('\0done')

        threading.Thread(target=work, daemon=True).start()

    search = ttk.Button(frame, text=tr('gateway_search'), command=do_search)
    search.grid(row=5, column=2, sticky='w', padx=(8, 0), pady=2)
    widgets.append(search)

    def do_uninstall():
        if messagebox.askyesno(APP_NAME, tr('confirm_uninstall')):
            start('uninstall')

    def do_restart():
        if messagebox.askyesno(APP_NAME, tr('confirm_restart')):
            start('restart')

    def do_logs():
        target = filedialog.asksaveasfilename(defaultextension='.zip',
                                              initialfile='nbt-aa-logs-%s.zip' % time.strftime('%Y%m%d-%H%M%S'))
        if target:
            start('logs', target)

    for column, (key, command) in enumerate([('install', lambda: start('install')), ('uninstall', do_uninstall),
                                             ('restart', do_restart), ('logs', do_logs), ('credits', lambda: log(credits_text()))]):
        button = ttk.Button(buttons, text=tr(key), command=command)
        button.grid(row=0, column=column, padx=(0, 8))
        widgets.append(button)
    try:
        manifest = json.loads((payload_dir() / 'manifest.json').read_text(encoding='utf-8'))
        log('Package: %s (%d files)' % (manifest.get('version', '?'), len(manifest['files'])))
    except Exception as exc:
        log('%s: payload: %s' % (tr('error'), exc))
    log(CREDITS)
    if paramiko is None:
        log(tr('no_paramiko'))
    pump()
    root.mainloop()


def main():
    parser = argparse.ArgumentParser(description=APP_NAME)
    parser.add_argument('--cli', choices=['install', 'uninstall', 'logs', 'restart', 'credits', 'check'], help='run without a window')
    parser.add_argument('--host', default=DEFAULT_HOST)
    parser.add_argument('--port', type=int, default=22)
    parser.add_argument('--user', default='root')
    parser.add_argument('--output', help='logs: target zip file')
    parser.add_argument('--gateway', default='', help='install, restart: IP address of the car\'s gateway for "Restart NBT" '
                                                      '(default: searched)')
    parser.add_argument('--payload', help=argparse.SUPPRESS)
    # development only: key login and installing below a test directory (e.g. in a QNX build VM)
    parser.add_argument('--key', help=argparse.SUPPRESS)
    parser.add_argument('--root', default='', help=argparse.SUPPRESS)
    args = parser.parse_args()
    global PAYLOAD_OVERRIDE
    PAYLOAD_OVERRIDE = args.payload
    if args.cli:
        try:
            run_cli(args)
        except InstallError as exc:
            sys.exit('%s: %s' % (tr('error'), exc))
    else:
        run_gui(args)


if __name__ == '__main__':
    main()

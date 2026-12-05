#!/usr/bin/env python3
"""NBT Android Auto installer.

Writes the Android Auto package (service + iDrive "Android Auto" entry under Multimedia) to a BMW NBT head unit over
SSH. The user only enters the head unit's IP address and the root password; nothing is stored.

What it changes on the head unit (and nothing else):
  /var/opt/hmi/data/rw/NbtAndroidAutoRT/        service binaries, certificates, boot.sh, restart.sh, vid.dpi, logs/,
                                                snapshots/ (written by the "restart" button)
  /var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/  HMI plugin (menu entry)
Optional, only when asked for (checkbox "Car Panel" / --carpanel, docs/CARPANEL.md):
  /var/opt/hmi/data/rw/Plugins/NbtCarPanel/     second HMI plugin ("Car Panel" entry under Multimedia)
  .../NbtAndroidAutoRT/nbt_dtc, dtc-own.txt     the fault code reader and our own short texts
  .../NbtAndroidAutoRT/dtc-texts.txt            full texts, only built on this PC from the user's own ISTA / EDIABAS
                                                files (button "Fault code texts ..." / --cli dtc-texts)
Installing without the Car Panel removes an earlier one, so the car ends up with what was asked for.
Every file is written as <name>.tmp, read back and compared byte by byte, and only then renamed into place, so a
running HMI never sees a half-written file. Uninstall removes exactly these directories.

GUI:  python3 nbt_aa_installer.py
CLI:  python3 nbt_aa_installer.py --cli install|uninstall|logs|restart [--host 169.254.199.99] [--carpanel]
      python3 nbt_aa_installer.py --cli dtc-texts --diagdoc <DiagDocDb.sqlite> --prg <EDIABAS Ecu folder>
Needs: Python 3.8+ with tkinter (GUI) and paramiko (pip install "paramiko>=3.4,<4").
"""
import argparse
import getpass
import hashlib
import io
import json
import os
import queue
import re
import socket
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
CARPANEL_DIR = '/var/opt/hmi/data/rw/Plugins/NbtCarPanel'
CARPANEL_RT_FILES = ('nbt_dtc', 'dtc-own.txt', 'dtc-texts.txt')    # in RT_DIR, belong to the optional Car Panel
# JayJay3071's sound path: boot.sh switches it on when these are in RT_DIR, so stale ones from an older install must go
# (car 2026-11-30: leftovers of 2026-11-27 turned on the iPod mode and the head unit restarted when Android Auto started)
SOUND_RT_FILES = ('nbt_a2i_play', 'nbt_aa_wms', 'nbt_ipod_tap', 'nbt_aa_ipod', 'iap.sh', 'nbt_bt_inject', 'bt-inject.sh')


def payload_dir():
    base = Path(getattr(sys, '_MEIPASS', Path(__file__).resolve().parent))
    return base / 'payload'


# --------------------------------------------------------------------------------------------------------------------
# texts
T = {
    'host': 'NBT IP address',
    'port': 'Port',
    'user': 'User',
    'password': 'Password',
    'install': 'Install / Update',
    'uninstall': 'Uninstall',
    'logs': 'Save diagnostic logs',
    'intro': 'Connect the laptop to the car via Ethernet (ENET), ignition on, enter IP and root password.',
    'confirm_uninstall': 'Really remove Android Auto from the NBT?',
    'done_install': 'Done. Now restart iDrive (hold the power button for about 30 s). Then: Multimedia -> Android Auto.',
    'done_uninstall': 'Removed. The menu entry is gone after the next iDrive restart.',
    'busy': 'Please wait ...',
    'carpanel': 'Also install the Car Panel (optional: its own menu entry with car data and fault codes)',
    'carpanel_missing': 'This package has no Car Panel.',
    'carpanel_removed': 'Car Panel not selected: one installed earlier was removed.',
    'carpanel_hint': 'Car Panel: Multimedia -> Car Panel (after the NBT restart). Reading fault codes works without a '
                     'cable in the car for the head unit (NBT) and the engine computer (DME); every control unit only '
                     'through the gateway.',
    'carpanel_notexts': 'Fault codes show our own short texts for common codes. For BMW\'s full texts use '
                        '"Fault code texts ..." with your own ISTA and EDIABAS files (docs/CARPANEL.md).',
    'dtc': 'Fault code texts ...',
    'dtc_pick_db': 'Pick ISTA\'s DiagDocDb.sqlite',
    'dtc_pick_ecu': 'Pick the EDIABAS "Ecu" folder (with t_grtb.prg)',
    'dtc_no_carpanel': 'Install the Car Panel first: the fault code reader (nbt_dtc) is not on the head unit.',
    'dtc_done': 'Fault code texts are on the head unit. Read the fault codes again in the Car Panel.',
    'no_paramiko': 'The Python package "paramiko" is missing: pip install paramiko',
    'error': 'Error',
    'version_unknown': 'unknown (not in the system log)',
    'clock_wrong': 'WARNING: the NBT clock says %s. Android Auto needs the right date: set it in iDrive first.',
    'restart_not_installed': 'Restart NBT needs the package on the head unit (nbt_reset): install first.',
    'restart_sending': 'Restart NBT: sending the diagnostic reset (nbt_reset) ...',
    'restart_dropped': 'The connection dropped: the head unit is restarting.',
    'restart_failed': 'nbt_reset failed: see the lines above.',
    'done_restart': 'Restart sent. The head unit is back after about a minute.',
    'restart': 'Restart NBT',
    'confirm_restart': 'Really restart the head unit now?',
    'sound_hint': 'Sound: Android Auto shows up under Multimedia as Apple device "Android Auto" (title, cover, skip). '
                  'Plug the phone in by USB, then connect it by Bluetooth. If Bluetooth was connected before: switch '
                  'Bluetooth on the phone off and on once.',
}


def tr(key):
    return T[key]


class InstallError(Exception):
    pass


def validate_provenance(provenance, plugin_data):
    keys = {'schema', 'toolchain', 'hmi_link', 'build_id', 'plugin_sha256'}
    if not isinstance(provenance, dict) or set(provenance) != keys or \
            type(provenance['schema']) is not int or provenance['schema'] != 1:
        raise InstallError('Invalid or unsupported build provenance')
    modes = {'qnx-sdp': ('real', 'stubs', 'missing'),
             'open-experimental': ('real', 'stubs', 'reused', 'missing')}
    toolchain, mode = provenance['toolchain'], provenance['hmi_link']
    if not isinstance(toolchain, str) or not isinstance(mode, str) or \
            toolchain not in modes or mode not in modes[toolchain] or \
            not isinstance(provenance['build_id'], str) or not provenance['build_id'].strip():
        raise InstallError('Invalid build provenance fields')
    digest = provenance['plugin_sha256']
    if mode == 'missing':
        if digest is not None or plugin_data is not None:
            raise InstallError('Build provenance does not match the HMI plugin')
    elif not isinstance(digest, str) or not re.fullmatch(r'[0-9a-f]{64}', digest) or \
            not plugin_data or hashlib.sha256(plugin_data).hexdigest() != digest:
        raise InstallError('Build provenance does not match the HMI plugin')
    return provenance


def is_qnx_hmi_stub(manifest):
    provenance = manifest.get('build_provenance')
    return bool(provenance and provenance['toolchain'] == 'qnx-sdp' and provenance['hmi_link'] == 'stubs')


def check_install_allowed(manifest, allow_qnx_hmi_stubs=False):
    if is_qnx_hmi_stub(manifest) and not allow_qnx_hmi_stubs:
        raise InstallError('QNX SDP HMI stub-linked payload requires --allow-qnx-hmi-stubs or GUI confirmation')


def confirm_gui_install(manifest, confirm):
    if is_qnx_hmi_stub(manifest):
        return confirm('This QNX SDP payload uses HMI link stubs. '
                       'Vehicle compatibility is not established by the build. Install anyway?')
    return True


# --------------------------------------------------------------------------------------------------------------------
# SSH access (exec channels only: the NBT's sshd has no reliable SFTP)
class Nbt:
    def __init__(self, host, port, user, password=None, key_file=None, log=print, known_hosts=None):
        self.log = log
        self.client = paramiko.SSHClient()
        if known_hosts:
            try:
                self.client.load_host_keys(str(known_hosts))
            except (OSError, ValueError, paramiko.SSHException) as exc:
                raise InstallError('Cannot load SSH known-hosts file: %s' % exc) from exc
            self.client.set_missing_host_key_policy(paramiko.RejectPolicy())
        else:
            self.client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
        try:
            pkey = paramiko.RSAKey.from_private_key_file(key_file) if key_file else None
            self.client.connect(host, port=port, username=user, password=password, pkey=pkey,
                                disabled_algorithms={'pubkeys': ['rsa-sha2-512', 'rsa-sha2-256']} if pkey else None,
                                look_for_keys=False, allow_agent=False, timeout=20, banner_timeout=60,
                                auth_timeout=60)
        except paramiko.AuthenticationException:
            self.client.close()
            raise InstallError('Login failed: wrong user or password.')
        except paramiko.BadHostKeyException as exc:
            self.client.close()
            raise InstallError('SSH host key mismatch for %s.' % host) from exc
        except paramiko.SSHException as exc:
            self.client.close()
            if not known_hosts and 'host key' in str(exc).lower():
                raise InstallError('The NBT only offers ssh-rsa host keys, which paramiko %s no longer supports. '
                                   'Use paramiko 3.x: pip install "paramiko>=3.4,<4"' % paramiko.__version__)
            raise InstallError('SSH error: %s' % exc)
        except (socket.timeout, OSError) as exc:
            self.client.close()
            raise InstallError('No connection to %s:%d (%s). Cable, IP address and ignition?' % (host, port, exc))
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
def _crc_table():
    table = []
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7) if c & 0x80000000 else (c << 1)
        table.append(c & 0xFFFFFFFF)
    return table


_CRC_TABLE = _crc_table()


def posix_cksum(data):
    """The POSIX cksum CRC (what `cksum` prints first): CRC-32/CKSUM over the data and its length."""
    crc = 0
    for b in data:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ _CRC_TABLE[((crc >> 24) ^ b) & 0xFF]
    n = len(data)
    while n:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ _CRC_TABLE[((crc >> 24) ^ (n & 0xFF)) & 0xFF]
        n >>= 8
    return (~crc) & 0xFFFFFFFF


def installed_sums(nbt, targets):
    """{target: (crc, size)} of the files already on the head unit, from one `cksum` call. Empty when the head unit has
    no cksum or its output is not the POSIX form: then every file is written, as before."""
    code, out, _ = nbt.run('cksum ' + ' '.join("'%s'" % t for t in targets) + ' 2>/dev/null', check=False)
    sums = {}
    for line in out.decode('utf-8', 'replace').splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0].isdigit() and parts[1].isdigit():
            sums[parts[2]] = (int(parts[0]), int(parts[1]))
    return sums


def load_manifest():
    directory = payload_dir()
    manifest_path = directory / 'manifest.json'
    if not manifest_path.exists():
        raise InstallError('Payload missing: ' + str(manifest_path))
    try:
        manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
        if not isinstance(manifest, dict) or not isinstance(manifest.get('files'), list):
            raise InstallError('Invalid payload manifest')
        for entry in manifest['files']:
            data = (directory / entry['source']).read_bytes()
            if hashlib.sha256(data).hexdigest() != entry['sha256']:
                raise InstallError('Payload damaged: ' + entry['source'])
            entry['data'] = data
        if 'build_provenance' in manifest:
            plugins = [entry for entry in manifest['files'] if entry['source'] == 'plugin/libNbtAndroidAuto.so']
            if len(plugins) != 1 or plugins[0]['target'] != PLUGIN_DIR + '/libNbtAndroidAuto.so':
                raise InstallError('Build provenance requires exactly one HMI plugin at its expected target')
            validate_provenance(manifest['build_provenance'], plugins[0]['data'])
    except (OSError, ValueError, KeyError, TypeError) as exc:
        raise InstallError('Invalid payload manifest or files: %s' % exc) from exc
    return manifest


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
    Only reads. A clock at 1 January 2000 makes Android Auto's TLS fail (JayJay3071, 2026-11-28)."""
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


def restart(nbt, log, root=''):
    """Restart of the head unit as the page's "Restart system" does it: nbt_reset from the package sends the diagnostic
    reset to the head unit's own diagnostic port. Never /sbin/shutdown: that locks the boot until the battery is
    disconnected."""
    tool = RT_DIR + '/nbt_reset'
    if root or nbt.run("test -x '%s'" % tool, check=False)[0] != 0:
        raise InstallError(tr('restart_not_installed'))
    log(tr('restart_sending'))
    try:
        code, out, err = nbt.run("cd '%s' && LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib ./nbt_reset 127.0.0.1" % RT_DIR,
                                 timeout=30, check=False)
    except (InstallError, paramiko.SSHException, EOFError, OSError):
        log(tr('restart_dropped'))
        return
    log((out + err).decode('utf-8', 'replace').rstrip())
    if code != 0:
        raise InstallError(tr('restart_failed'))
    log(tr('done_restart'))


def install(nbt, log, root='', force=False, restart=False, allow_qnx_hmi_stubs=False, carpanel=False):
    manifest = load_manifest()
    check_install_allowed(manifest, allow_qnx_hmi_stubs)
    if carpanel and not any(e.get('component') == 'carpanel' for e in manifest['files']):
        raise InstallError(tr('carpanel_missing'))
    manifest['files'] = [e for e in manifest['files'] if e.get('component') != 'carpanel' or carpanel]
    log('Package %s, %d files%s' % (manifest.get('version', '?'), len(manifest['files']),
                                   ', with the Car Panel' if carpanel else ''))
    if 'build_provenance' in manifest:
        provenance = manifest['build_provenance']
        log('Build: %s, HMI link: %s (%s)' %
            (provenance['toolchain'], provenance['hmi_link'], provenance['build_id']))
    preflight(nbt, log, root)
    versions(nbt, log, root)
    nbt.run("chmod 700 '%s'" % (root + RT_DIR))
    # the manifest of the plugin goes last: the HMI must never see a half package
    files = sorted(manifest['files'], key=lambda e: e['target'].endswith('.manifest'))
    for directory in sorted({(root + e['target']).rsplit('/', 1)[0] for e in files}):
        nbt.run("mkdir -p '%s'" % directory)     # every target directory exists before the first write
    # files whose content is already on the head unit are not written again (same CRC and size as `cksum` reports;
    # --force writes everything)
    sums = {} if force else installed_sums(nbt, [root + e['target'] for e in files])
    skipped = 0
    plugin_updated = False
    for entry in files:
        target = root + entry['target']
        name = entry['target'].split('/')[-1]
        if sums.get(target) == (posix_cksum(entry['data']), len(entry['data'])):
            nbt.run("chmod %s '%s'" % (entry['mode'], target))
            log('  same  %-46s %8d bytes' % (name, len(entry['data'])))
            skipped += 1
            continue
        log('  write %-46s %8d bytes' % (name, len(entry['data'])))
        nbt.put(entry['data'], target, entry['mode'])
        if name == 'libNbtAndroidAuto.so':
            plugin_updated = True
    log('  %d of %d files unchanged, not written again' % (skipped, len(files)))
    if carpanel:
        log(tr('carpanel_hint'))
        if not any(e['target'].endswith('/dtc-texts.txt') for e in files) and \
                nbt.run("test -s '%s/dtc-texts.txt'" % (root + RT_DIR), check=False)[0] != 0:
            log(tr('carpanel_notexts'))
    elif not root:
        had = nbt.run("test -e '%s'" % CARPANEL_DIR, check=False)[0] == 0
        nbt.run("rm -rf '%s'" % CARPANEL_DIR, check=False)
        nbt.run("rm -f %s" % ' '.join("'%s/%s'" % (RT_DIR, name) for name in CARPANEL_RT_FILES), check=False)
        if had:
            log(tr('carpanel_removed'))
    if not root:
        shipped = {e['target'].rsplit('/', 1)[1] for e in files if e['target'].startswith(RT_DIR + '/')}
        stale = [name for name in SOUND_RT_FILES if name not in shipped]
        if stale:
            nbt.run("rm -f %s" % ' '.join("'%s/%s'" % (RT_DIR, name) for name in stale), check=False)
    dpi = root + RT_DIR + '/vid.dpi'
    nbt.run("test -f '%s' || echo 100 > '%s'" % (dpi, dpi))
    nbt.run("rm -f '%s/disabled'" % (root + RT_DIR))
    if any(e['target'].endswith('/iap.sh') for e in files):
        # JayJay's "iPod over Bluetooth": on with every install (off: touch iap.off on the NBT)
        nbt.run("rm -f '%s/iap.off'" % (root + RT_DIR))
        log(tr('sound_hint'))
    nbt.run("echo '%s' > '%s/VERSION'" % (manifest.get('version', '?'), root + RT_DIR))
    _, out, _ = nbt.run("ls -l '%s' '%s'" % (root + RT_DIR, root + PLUGIN_DIR), check=False)
    log(out.decode('utf-8', 'replace').rstrip())
    if restart and not root:
        log('  restarting Android Auto runtime (restart.sh)')
        nbt.run("'%s/restart.sh'" % RT_DIR)
        if plugin_updated:
            log('  note: libNbtAndroidAuto.so changed; restart iDrive to load the updated HMI plugin')
        else:
            log('Done. Android Auto runtime restarted.')
        return
    log(tr('done_install'))


def upload_dtc_texts(nbt, log, diagdoc, prg, root=''):
    """Builds dtc-texts.txt from the user's own ISTA / EDIABAS files on this PC and writes it to the head unit. BMW's
    texts, so they only go from the user's PC to the user's car. Kept by later installs with the Car Panel."""
    from dtc_texts import DtcTextsError, build
    if nbt.run("test -x '%s/nbt_dtc'" % (root + RT_DIR), check=False)[0] != 0:
        raise InstallError(tr('dtc_no_carpanel'))
    try:
        text, summary = build(diagdoc, prg, log)
    except DtcTextsError as exc:
        raise InstallError(str(exc)) from exc
    data = text.encode('utf-8')
    log('%s, %d KB' % (summary, len(data) // 1024))
    nbt.put(data, root + RT_DIR + '/dtc-texts.txt', '644')
    log(tr('dtc_done'))


def uninstall(nbt, log, root=''):
    preflight_root = root + '/var/opt/hmi/data/rw'
    if nbt.run("test -d '%s'" % preflight_root, check=False)[0] != 0:
        raise InstallError('HMI data directory not found.')
    nbt.run("test -d '%s' && touch '%s/disabled'" % (root + RT_DIR, root + RT_DIR), check=False)
    if not root:
        log('  stopping the Android Auto service')
        nbt.run('slay -f -Q -s TERM native_service', check=False)
        nbt.run('slay -f -Q -s TERM nbt_cluster', check=False)     # hides its cluster graphics on exit
        time.sleep(3)
        # iPod-over-Bluetooth helpers (iap.sh ends them itself when the service is gone; this is the safety net)
        for name in ('nbt_aa_ipod', 'nbt_ipod_tap', 'nbt_a2i_play'):
            nbt.run('slay -f -Q -s KILL %s' % name, check=False)
    for directory in (PLUGIN_DIR, CARPANEL_DIR, RT_DIR):
        nbt.run("rm -r '%s'" % (root + directory), check=False)
        still = nbt.run("test -e '%s'" % (root + directory), check=False)[0] == 0
        log('  %s %s' % ('NOT removed' if still else 'removed', directory))
        if still:
            raise InstallError('Could not remove ' + directory)
    log(tr('done_uninstall'))


def save_logs(nbt, log, target_zip, root=''):
    sources = []
    for directory in (root + RT_DIR + '/logs', root + RT_DIR + '/logs.prev', root + RT_DIR + '/snapshots'):
        code, out, _ = nbt.run("ls '%s'" % directory, check=False)
        if code == 0:
            sources += [directory + '/' + name for name in out.decode('utf-8', 'replace').split()]
    sources += ['/fs/ram3/nbt-aa-plugin.log', '/fs/ram3/nbt-aa-boot.log', '/fs/ram3/nbt-aa-state', '/fs/ram3/nbt-cluster.log',
                '/fs/ram3/nbt-aa-native/iap.log', '/fs/ram3/nbt-aa-native/btipod.log', '/fs/ram3/nbt-aa-native/sound.log',
                root + RT_DIR + '/sessions.log', root + RT_DIR + '/sessions.log.1',
                root + RT_DIR + '/VERSION', root + RT_DIR + '/vid.dpi']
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


ACTIONS = {'install': install, 'uninstall': uninstall, 'restart': restart}


# --------------------------------------------------------------------------------------------------------------------
def run_cli(args):
    if args.cli == 'install':
        check_install_allowed(load_manifest(), args.allow_qnx_hmi_stubs)
    if args.cli == 'dtc-texts' and not (args.diagdoc and args.prg):
        sys.exit('dtc-texts needs --diagdoc <DiagDocDb.sqlite> and --prg <EDIABAS Ecu folder>')
    if paramiko is None:
        sys.exit(tr('no_paramiko'))
    password = None if args.key else getpass.getpass('%s %s@%s: ' % (tr('password'), args.user, args.host))
    nbt = Nbt(args.host, args.port, args.user, password=password, key_file=args.key,
              known_hosts=args.known_hosts)
    try:
        if args.cli == 'logs':
            save_logs(nbt, print, args.output or 'nbt-aa-logs-%s.zip' % time.strftime('%Y%m%d-%H%M%S'),
                      args.root)
        elif args.cli == 'dtc-texts':
            upload_dtc_texts(nbt, print, args.diagdoc, args.prg, args.root)
        else:
            if args.cli == 'install':
                install(nbt, print, args.root, force=args.force, restart=args.restart,
                        allow_qnx_hmi_stubs=args.allow_qnx_hmi_stubs, carpanel=args.carpanel)
            else:
                ACTIONS[args.cli](nbt, print, args.root)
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
    carpanel_var = tk.BooleanVar(value=args.carpanel)
    carpanel_box = ttk.Checkbutton(frame, text=tr('carpanel'), variable=carpanel_var)
    carpanel_box.grid(row=5, column=0, columnspan=4, sticky='w', pady=(6, 0))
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
            if item == '\0done':
                for widget in widgets:
                    widget.configure(state='normal')
                continue
            output.configure(state='normal')
            output.insert('end', item + '\n')
            output.see('end')
            output.configure(state='disabled')
        root.after(100, pump)

    def start(action, extra=None):
        allow_stubs = False
        if action == 'install':
            try:
                manifest = load_manifest()
                if not confirm_gui_install(manifest, lambda text: messagebox.askyesno(APP_NAME, text)):
                    return
                allow_stubs = is_qnx_hmi_stub(manifest)
                check_install_allowed(manifest, allow_stubs)
            except (InstallError, OSError, ValueError, KeyError) as exc:
                messagebox.showerror(tr('error'), str(exc))
                return
        if paramiko is None:
            messagebox.showerror(tr('error'), tr('no_paramiko'))
            return
        try:
            port = int(fields['port'].get())
        except ValueError:
            messagebox.showerror(tr('error'), 'Port?')
            return
        host, user, password = fields['host'].get().strip(), fields['user'].get().strip(), fields['password'].get()
        carpanel = bool(carpanel_var.get())
        for widget in widgets:
            widget.configure(state='disabled')
        log('--- ' + time.strftime('%H:%M:%S') + ' ' + tr('busy'))

        def work():
            nbt = None
            try:
                nbt = Nbt(host, port, user, password=password or None, key_file=args.key, log=log,
                          known_hosts=args.known_hosts)
                if action == 'logs':
                    save_logs(nbt, log, extra, args.root)
                elif action == 'dtc':
                    upload_dtc_texts(nbt, log, extra[0], extra[1], args.root)
                else:
                    if action == 'install':
                        install(nbt, log, args.root, allow_qnx_hmi_stubs=allow_stubs, carpanel=carpanel)
                    else:
                        ACTIONS[action](nbt, log, args.root)
            except InstallError as exc:
                log('%s: %s' % (tr('error'), exc))
            except Exception as exc:  # unexpected: show it instead of dying silently
                log('%s: %s: %s' % (tr('error'), type(exc).__name__, exc))
            finally:
                if nbt:
                    nbt.close()
                messages.put('\0done')

        threading.Thread(target=work, daemon=True).start()

    def do_uninstall():
        if messagebox.askyesno(APP_NAME, tr('confirm_uninstall')):
            start('uninstall')

    def do_logs():
        target = filedialog.asksaveasfilename(defaultextension='.zip',
                                              initialfile='nbt-aa-logs-%s.zip' % time.strftime('%Y%m%d-%H%M%S'))
        if target:
            start('logs', target)

    def do_restart():
        if messagebox.askyesno(APP_NAME, tr('confirm_restart')):
            start('restart')

    def do_dtc():
        diagdoc = filedialog.askopenfilename(title=tr('dtc_pick_db'),
                                             filetypes=[('DiagDocDb', '*.sqlite'), ('*', '*')])
        if not diagdoc:
            return
        prg = filedialog.askdirectory(title=tr('dtc_pick_ecu'))
        if prg:
            start('dtc', (diagdoc, prg))

    for column, (key, command) in enumerate([('install', lambda: start('install')), ('uninstall', do_uninstall),
                                             ('logs', do_logs), ('restart', do_restart), ('dtc', do_dtc)]):
        button = ttk.Button(buttons, text=tr(key), command=command)
        button.grid(row=0, column=column, padx=(0, 8))
        widgets.append(button)
    widgets.append(carpanel_box)
    try:
        manifest = json.loads((payload_dir() / 'manifest.json').read_text(encoding='utf-8'))
        log('Package: %s (%d files)' % (manifest.get('version', '?'), len(manifest['files'])))
        if not any(e.get('component') == 'carpanel' for e in manifest['files']):
            carpanel_var.set(False)
            carpanel_box.configure(state='disabled')     # not built into this package
            widgets.remove(carpanel_box)
            log(tr('carpanel_missing'))
    except Exception as exc:
        log('%s: payload: %s' % (tr('error'), exc))
    if paramiko is None:
        log(tr('no_paramiko'))
    pump()
    root.mainloop()


def main():
    parser = argparse.ArgumentParser(description=APP_NAME)
    parser.add_argument('--cli', choices=['install', 'uninstall', 'logs', 'restart', 'dtc-texts'],
                        help='run without a window')
    parser.add_argument('--host', default=DEFAULT_HOST)
    parser.add_argument('--port', type=int, default=22)
    parser.add_argument('--user', default='root')
    parser.add_argument('--output', help='logs: target zip file')
    parser.add_argument('--force', action='store_true', help='install: write every file, also the unchanged ones')
    parser.add_argument('--restart', action='store_true',
                        help='install: run restart.sh after verifying so runtime updates take effect immediately')
    parser.add_argument('--allow-qnx-hmi-stubs', action='store_true',
                        help='install: explicitly allow a QNX SDP HMI stub-linked payload')
    parser.add_argument('--known-hosts', help='verify the SSH host key against this known_hosts file')
    parser.add_argument('--carpanel', action='store_true',
                        help='install: also install the optional Car Panel (menu entry with car data and fault codes); '
                             'without it an earlier Car Panel is removed')
    parser.add_argument('--diagdoc', help='dtc-texts: ISTA\'s DiagDocDb.sqlite (your own copy)')
    parser.add_argument('--prg', help='dtc-texts: the EDIABAS Ecu folder with the .prg files')
    # development only: key login and installing below a test directory (e.g. in a QNX build VM)
    parser.add_argument('--key', help=argparse.SUPPRESS)
    parser.add_argument('--root', default='', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.cli:
        try:
            run_cli(args)
        except InstallError as exc:
            sys.exit('%s: %s' % (tr('error'), exc))
    else:
        run_gui(args)


if __name__ == '__main__':
    main()

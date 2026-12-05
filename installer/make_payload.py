"""Collect build outputs into installer/payload (+ manifest.json with provenance and SHA-256 per file).
Usage: python installer/make_payload.py [version] --built build/qnx-build-<time> [--pem-dir <folder>]
The payload contains binaries and the head-unit TLS identity; it is not committed (see .gitignore) but bundled into the
release builds. Rebuild libNbtAndroidAuto.so in the QNX VM after any change to src/idrive/aa_entry_plugin.cpp first.
--built takes the programs and plugin files from a scripts/build_all.py run instead of the developer's build folders,
plus nbt_reset ("Restart system" on the Android Auto page);
the PEM files (public NBT-AAD head-unit identity) then come from --pem-dir (default: rt/ of an existing payload,
e.g. unpacked from a release ZIP).
--sign-key (or NBT_UPDATE_KEY) signs manifest.json into manifest.json.sig (ECDSA P-256, openssl): the head unit's
"Install update from phone" only installs a package with a valid signature (src/android_auto/aa_update.c).
"""
import argparse
import hashlib
import io
import json
import os
import shutil
import subprocess
import time
import zipfile
from pathlib import Path

from nbt_aa_installer import InstallError, validate_provenance

REPO = Path(__file__).resolve().parent.parent
OUT = REPO / 'installer' / 'payload'
RT = '/var/opt/hmi/data/rw/NbtAndroidAutoRT'
PLUGIN = '/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto'
CARPANEL = '/var/opt/hmi/data/rw/Plugins/NbtCarPanel'
# (payload name, target path on the car, mode)
FILES = [
    ('rt/native_service', RT + '/native_service', '700'),
    ('rt/nbt_android_auto', RT + '/nbt_android_auto', '700'),
    ('rt/nbt_knob', RT + '/nbt_knob', '700'),
    ('rt/nbt_hwvideo', RT + '/nbt_hwvideo', '700'),
    ('rt/decode_runner', RT + '/decode_runner', '700'),
    ('rt/nbt_cluster', RT + '/nbt_cluster', '700'),
    ('rt/audioconn', RT + '/audioconn', '700'),
    ('rt/accessory_window', RT + '/accessory_window', '700'),
    ('rt/fifo_http', RT + '/fifo_http', '700'),
    ('rt/cert.pem', RT + '/cert.pem', '600'),
    ('rt/key.pem', RT + '/key.pem', '600'),
    ('rt/ca.pem', RT + '/ca.pem', '600'),
    ('rt/boot.sh', RT + '/boot.sh', '700'),
    ('rt/restart.sh', RT + '/restart.sh', '700'),
    ('rt/incident.sh', RT + '/incident.sh', '700'),
    ('rt/logs.sh', RT + '/logs.sh', '700'),
    ('plugin/libNbtAndroidAuto.so', PLUGIN + '/libNbtAndroidAuto.so', '755'),
    ('plugin/NbtAndroidAuto.xml', PLUGIN + '/NbtAndroidAuto.xml', '644'),
    ('plugin/NbtAndroidAuto_ALL_Texts.zip', PLUGIN + '/NbtAndroidAuto_ALL_Texts.zip', '644'),
    ('plugin/NbtAndroidAuto_ALL_Images.zip', PLUGIN + '/NbtAndroidAuto_ALL_Images.zip', '644'),
    ('plugin/NbtAndroidAuto.manifest', PLUGIN + '/NbtAndroidAuto.manifest', '644'),
    ('carpanel/libNbtCarPanel.so', CARPANEL + '/libNbtCarPanel.so', '755'),
    ('carpanel/NbtCarPanel.xml', CARPANEL + '/NbtCarPanel.xml', '644'),
    ('carpanel/NbtCarPanel_ALL_Texts.zip', CARPANEL + '/NbtCarPanel_ALL_Texts.zip', '644'),
    ('carpanel/NbtCarPanel_ALL_Images.zip', CARPANEL + '/NbtCarPanel_ALL_Images.zip', '644'),
    ('carpanel/NbtCarPanel.manifest', CARPANEL + '/NbtCarPanel.manifest', '644'),
]


def built_files(built, pem_dir):
    """Resolve payload sources from a scripts/build_all.py output folder."""
    programs, resources = built / 'programs', built / 'plugin-resources'
    result = []
    for name, target, mode in FILES:
        leaf = Path(name).name
        if leaf.endswith('.pem'):
            source = pem_dir / leaf
        elif name.startswith(('plugin/', 'carpanel/')) and not leaf.endswith('.so'):
            source = resources / leaf
        elif leaf in ('boot.sh', 'restart.sh', 'incident.sh', 'logs.sh'):
            source = REPO / 'scripts' / ('nbt-aa-' + leaf)
        else:
            source = programs / leaf
        result.append((source, name, target, mode))
    # "Restart system" on the Android Auto page (src/idrive/reboot); the car-specific "gateway" file next to it is left as
    # it is on the car
    result.append((programs / 'nbt_reset', 'rt/nbt_reset', RT + '/nbt_reset', '700'))
    result.append((programs / 'nbt_dtc', 'rt/nbt_dtc', RT + '/nbt_dtc', '700'))   # Car Panel: fault codes
    result.append((REPO / 'src' / 'idrive' / 'dtc' / 'dtc-own-texts.txt', 'rt/dtc-own.txt', RT + '/dtc-own.txt', '644'))
    return result


def with_version_text(data, version):
    """The texts zip with text 47 (the version line on iDrive's Android Auto page) set to this package's version."""
    out = io.BytesIO()
    try:
        src = zipfile.ZipFile(io.BytesIO(data))
    except zipfile.BadZipFile:
        return data   # test fixtures carry placeholder bytes
    with src, zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as dst:
        for info in src.infolist():
            lines = [l for l in src.read(info).decode('utf-8').splitlines() if not l.startswith('47=')]
            dst.writestr(info.filename, '\n'.join(lines + ['47=Version ' + version]) + '\n')
    return out.getvalue()


def latest_build(build_root=None):
    """Return the newest build/qnx-build-* folder containing programs/."""
    root = build_root or (REPO / 'build')
    candidates = sorted(p for p in root.glob('qnx-build-*') if (p / 'programs').is_dir())
    if not candidates:
        raise SystemExit('No build/qnx-build-* folder with programs/ found; pass --built <folder>')
    return candidates[-1]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('version', nargs='?', default=time.strftime('%Y.%m.%d'))
    parser.add_argument('--built', type=Path,
                        help='output folder of scripts/build_all.py (default: newest build/qnx-build-*)')
    parser.add_argument('--pem-dir', type=Path, default=OUT / 'rt', help='folder with cert.pem, key.pem, ca.pem')
    parser.add_argument('--decoder', type=Path,
                        help='nbt_decoder to include (decoder mode). Default: the one --built has '
                             '(src/android_auto/decoder/nbt_decoder.c)')
    parser.add_argument('--dtc-texts', type=Path,
                        help='BMW fault code texts (tools/build_dtc_texts.py) for a payload for your own car only: '
                             'never for a release')
    parser.add_argument('--sign-key', type=Path, default=os.environ.get('NBT_UPDATE_KEY'),
                        help='private EC key (PEM) that signs manifest.json for the update from the phone '
                             '(default: $NBT_UPDATE_KEY)')
    args = parser.parse_args()
    version = args.version
    built = args.built.resolve() if args.built else latest_build().resolve()
    files = built_files(built, args.pem_dir.resolve())
    decoder = args.decoder or built / 'programs' / 'nbt_decoder'
    if decoder.is_file():
        files.append((decoder, 'rt/nbt_decoder', RT + '/nbt_decoder', '700'))
        print('including', decoder, '(decoder mode, used unless decoder.off is on the car)')
    carplay = built / 'programs' / 'nbt_carplay'
    if carplay.is_file():
        files.append((carplay, 'rt/nbt_carplay', RT + '/nbt_carplay', '700'))
        print('including', carplay, '(CarPlay mode, used unless carplay.off is on the car)')
    # JayJay's sound path, only when built (build_open.py --programs ...): boot.sh then uses it instead of the session's
    # own sound; with nbt_aa_wms + nbt_ipod_tap + nbt_aa_ipod + iap.sh it is "iPod over Bluetooth"
    sound = [n for n in ('nbt_a2i_play', 'nbt_aa_wms', 'nbt_ipod_tap', 'nbt_aa_ipod', 'nbt_bt_inject')
             if (built / 'programs' / n).is_file()]
    for name in sound:
        files.append((built / 'programs' / name, 'rt/' + name, RT + '/' + name, '700'))
    if {'nbt_aa_wms', 'nbt_ipod_tap', 'nbt_aa_ipod'} <= set(sound):
        files.append((REPO / 'scripts' / 'nbt-aa-iap.sh', 'rt/iap.sh', RT + '/iap.sh', '700'))
    if 'nbt_bt_inject' in sound:
        files.append((REPO / 'scripts' / 'nbt-aa-bt-inject.sh', 'rt/bt-inject.sh', RT + '/bt-inject.sh', '700'))
    if sound:
        print('including JayJay\'s sound path:', ' '.join(sound))
    # Valentin Radu's permission for binary releases wants its full text next to his programs (NOTICE.md)
    files.append((REPO / 'PERMISSION-valinet-binary-releases.txt', 'rt/PERMISSION-valinet-binary-releases.txt',
                  RT + '/PERMISSION-valinet-binary-releases.txt', '644'))
    if args.dtc_texts:   # BMW's texts: only in a payload for the user's own car
        files.append((args.dtc_texts, 'rt/dtc-texts.txt', RT + '/dtc-texts.txt', '644'))
        print('including', args.dtc_texts, '(BMW fault code texts: do not publish this payload)')
    try:
        provenance = json.loads((built / 'build-provenance.json').read_text(encoding='utf-8'))
        data_by_name = {name: source.read_bytes() for source, name, _, _ in files}
        validate_provenance(provenance, data_by_name['plugin/libNbtAndroidAuto.so'])
    except (OSError, ValueError, InstallError) as exc:
        raise SystemExit('Cannot package build: %s' % exc) from exc
    texts = 'plugin/NbtAndroidAuto_ALL_Texts.zip'
    data_by_name[texts] = with_version_text(data_by_name[texts], version)
    if OUT.exists():
        shutil.rmtree(OUT)
    entries = []
    for source, name, target, mode in files:
        data = data_by_name[name]
        if name.endswith('.sh'):
            data = data.replace(b'\r\n', b'\n')     # the car's shell does not accept CR
        destination = OUT / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(data)
        entry = {'source': name, 'target': target, 'mode': mode, 'size': len(data),
                 'sha256': hashlib.sha256(data).hexdigest()}
        optional = name.startswith('carpanel/') or name in ('rt/nbt_dtc', 'rt/dtc-own.txt', 'rt/dtc-texts.txt')
        if optional:
            entry['component'] = 'carpanel'     # written only with --carpanel / the installer's checkbox
        entries.append(entry)
        print('%-42s %8d%s' % (name, len(data), '  (optional: Car Panel)' if optional else ''))
    (OUT / 'manifest.json').write_text(json.dumps({'version': version, 'files': entries,
                                                  'build_provenance': provenance}, indent=2), encoding='utf-8')
    if args.sign_key:
        subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(args.sign_key), '-out',
                        str(OUT / 'manifest.json.sig'), str(OUT / 'manifest.json')], check=True)
        print('signed: manifest.json.sig (update from the phone)')
    else:
        print('not signed (no --sign-key): "Install update from phone" will refuse this package')
    print('payload', version, '->', OUT)


if __name__ == '__main__':
    main()

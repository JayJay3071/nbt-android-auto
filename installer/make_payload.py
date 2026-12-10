r"""Collect the car-tested build outputs into installer/payload (+ manifest.json with SHA-256 per file).
Usage: python installer/make_payload.py [version]
       python installer/make_payload.py [version] --built build/qnx-build-<time> [--pem-dir <folder>]
The payload contains binaries and the head-unit TLS identity; it is not committed (see .gitignore) but bundled into the
release builds. Rebuild libNbtAndroidAuto.so in the QNX VM after any change to src/idrive/aa_entry_plugin.cpp first.
--source-commit <40 hex> records the commit the programs were built from (default: unknown = null), --provenance
<relative path> the build's provenance record. manifest.json carries the distribution contract: "contract", "source_commit",
"build", "distribution" (SHA-256 over the sorted "<target>\t<mode>\t<sha256>\n" lines of all files) and "required" (targets
the installer insists on); the installer checks them before it writes anything.
--built takes the programs and plugin files from a scripts/build_all.py run instead of the developer's build folders,
plus nbt_reset ("Restart system" on the Android Auto page);
the PEM files (public NBT-AAD head-unit identity) then come from --pem-dir (default: rt/ of an existing payload,
e.g. unpacked from a release ZIP).
"""
import argparse
import hashlib
import json
import re
import shutil
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
OUT = REPO / 'installer' / 'payload'
RT = '/var/opt/hmi/data/rw/NbtAndroidAutoRT'
PLUGIN = '/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto'
ENTRY = REPO / 'build' / 'aa-entry-20261106'
PROTO = REPO / 'build' / 'native-prototype-20261106' / 'package'
CONTRACT_VERSION = 1
BUILD_SCRIPT = 'scripts/build_all.py'
# files a package may lack without losing function: the driver's own icon and the read-only parking-screen test tool
OPTIONAL_TARGETS = (RT + '/carplay.oem-icon.png', RT + '/nbt_hmi_peek')
# (local source, payload name, target path on the car, mode)
FILES = [
    (ENTRY / 'native_service', 'rt/native_service', RT + '/native_service', '700'),
    (ENTRY / 'oneplus_native', 'rt/oneplus_native', RT + '/oneplus_native', '700'),
    (ENTRY / 'nbt_knob', 'rt/nbt_knob', RT + '/nbt_knob', '700'),
    (ENTRY / 'nbt_hwvideo', 'rt/nbt_hwvideo', RT + '/nbt_hwvideo', '700'),
    (ENTRY / 'decode_runner', 'rt/decode_runner', RT + '/decode_runner', '700'),
    (ENTRY / 'nbt_cluster', 'rt/nbt_cluster', RT + '/nbt_cluster', '700'),
    (PROTO / 'accessory_window', 'rt/accessory_window', RT + '/accessory_window', '700'),
    (PROTO / 'fifo_http', 'rt/fifo_http', RT + '/fifo_http', '700'),
    (PROTO / 'cert.pem', 'rt/cert.pem', RT + '/cert.pem', '600'),
    (PROTO / 'key.pem', 'rt/key.pem', RT + '/key.pem', '600'),
    (PROTO / 'ca.pem', 'rt/ca.pem', RT + '/ca.pem', '600'),
    (REPO / 'scripts' / 'nbt-aa-boot.sh', 'rt/boot.sh', RT + '/boot.sh', '700'),
    (REPO / 'scripts' / 'nbt-aa-restart.sh', 'rt/restart.sh', RT + '/restart.sh', '700'),
    (REPO / 'scripts' / 'nbt-gpu-watch.sh', 'rt/gpu-watch.sh', RT + '/gpu-watch.sh', '700'),
    (REPO / 'scripts' / 'nbt-a2i-shim.sh', 'rt/a2i-shim.sh', RT + '/a2i-shim.sh', '700'),
    # Valentin Radu's permission for binary releases: its conditions want the full text in every binary release, so it
    # is part of the payload (and of what is written to the car); the installer shows it under "Credits / licenses"
    (REPO / 'PERMISSION-valinet-binary-releases.txt', 'rt/PERMISSION-valinet-binary-releases.txt',
     RT + '/PERMISSION-valinet-binary-releases.txt', '644'),
    (ENTRY / 'NbtAndroidAuto' / 'libNbtAndroidAuto.so', 'plugin/libNbtAndroidAuto.so', PLUGIN + '/libNbtAndroidAuto.so', '755'),
    (ENTRY / 'NbtAndroidAuto' / 'NbtAndroidAuto.xml', 'plugin/NbtAndroidAuto.xml', PLUGIN + '/NbtAndroidAuto.xml', '644'),
    (ENTRY / 'NbtAndroidAuto' / 'NbtAndroidAuto_ALL_Texts.zip', 'plugin/NbtAndroidAuto_ALL_Texts.zip',
     PLUGIN + '/NbtAndroidAuto_ALL_Texts.zip', '644'),
    (ENTRY / 'NbtAndroidAuto' / 'NbtAndroidAuto_ALL_Images.zip', 'plugin/NbtAndroidAuto_ALL_Images.zip',
     PLUGIN + '/NbtAndroidAuto_ALL_Images.zip', '644'),
    (ENTRY / 'NbtAndroidAuto' / 'NbtAndroidAuto.manifest', 'plugin/NbtAndroidAuto.manifest',
     PLUGIN + '/NbtAndroidAuto.manifest', '644'),
]


def built_files(built, pem_dir):
    """FILES with the sources replaced by a scripts/build_all.py output folder."""
    programs, resources = built / 'programs', built / 'plugin-resources'
    result = []
    for source, name, target, mode in FILES:
        leaf = Path(name).name
        if leaf.endswith('.pem'):
            source = pem_dir / leaf
        elif name.startswith('plugin/') and leaf != 'libNbtAndroidAuto.so':
            source = resources / leaf
        elif leaf.endswith('.sh') or leaf.endswith('.txt'):
            pass  # boot.sh, restart.sh, gpu-watch.sh: straight from scripts/; the permission text from the repository
        else:
            source = programs / leaf
        result.append((source, name, target, mode))
    # "Restart system" on the Android Auto page (src/idrive/reboot); the car-specific "gateway" file next to it is written
    # by the installer itself (its Gateway field or the HSFZ search), not part of the payload
    result.append((programs / 'nbt_reset', 'rt/nbt_reset', RT + '/nbt_reset', '700'))
    # read-only test tool for the parking screen analysis (docs/PARKING-RETURN.md)
    result.append((programs / 'nbt_hmi_peek', 'rt/nbt_hmi_peek', RT + '/nbt_hmi_peek', '700'))
    return result


def distribution_digest(entries):
    r"""SHA-256 over one line per file, sorted by target: "<target>\t<mode>\t<sha256>\n". Identifies exactly one set
    of files (same text as the installer's distribution_digest())."""
    text = ''.join('%s\t%s\t%s\n' % (e['target'], e['mode'], e['sha256'])
                   for e in sorted(entries, key=lambda e: e['target']))
    return hashlib.sha256(text.encode('utf-8')).hexdigest()


def check_contract_arguments(source_commit, provenance):
    if source_commit is not None and not re.fullmatch(r'[0-9a-f]{40}', source_commit):
        raise ValueError('source commit must be 40 lowercase hex digits: %r' % (source_commit,))
    if provenance is not None and (Path(provenance).is_absolute() or provenance.startswith(('/', '\\'))
                                   or '..' in Path(provenance).parts):
        raise ValueError('provenance must be a relative path: %r' % (provenance,))


def build_manifest(version, entries, source_commit=None, provenance=None):
    """manifest.json content: upstream's {version, files} plus the distribution contract (installer/README.md)."""
    check_contract_arguments(source_commit, provenance)
    targets = [e['target'] for e in entries]
    if len(set(targets)) != len(targets):
        raise ValueError('duplicate target in the file list')
    return {'version': version,
            'contract': CONTRACT_VERSION,
            'source_commit': source_commit,
            'build': {'script': BUILD_SCRIPT, 'provenance': provenance},
            'distribution': distribution_digest(entries),
            'required': [t for t in targets if t not in OPTIONAL_TARGETS],
            'files': entries}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('version', nargs='?', default=time.strftime('%Y.%m.%d'))
    parser.add_argument('--built', type=Path, help='output folder of scripts/build_all.py')
    parser.add_argument('--pem-dir', type=Path, default=OUT / 'rt', help='folder with cert.pem, key.pem, ca.pem')
    parser.add_argument('--decoder', type=Path,
                        help='nbt_decoder to include (decoder mode). Default: the one --built has '
                             '(src/android_auto/decoder/nbt_decoder.c)')
    parser.add_argument('--source-commit', help='40-hex commit the programs were built from (default: unknown)')
    parser.add_argument('--provenance', help='relative path of the build provenance record inside the release')
    args = parser.parse_args()
    try:
        check_contract_arguments(args.source_commit, args.provenance)   # before anything is replaced
    except ValueError as exc:
        sys.exit(str(exc))
    version = args.version
    if args.built:
        files = built_files(args.built.resolve(), args.pem_dir.resolve())
        pems = {}
        for source, name, _, _ in files:   # read the PEMs before OUT is replaced (they may live in it)
            if name.endswith('.pem'):
                pems[name] = source.read_bytes()
    else:
        files, pems = FILES, {}
        plugin_src = REPO / 'src' / 'idrive' / 'aa_entry_plugin.cpp'
        plugin_bin = ENTRY / 'NbtAndroidAuto' / 'libNbtAndroidAuto.so'
        if plugin_bin.stat().st_mtime < plugin_src.stat().st_mtime:
            sys.exit('libNbtAndroidAuto.so is older than aa_entry_plugin.cpp: rebuild it in the QNX VM first.')
    if not args.decoder and args.built:
        args.decoder = args.built.resolve() / 'programs' / 'nbt_decoder'
    if args.decoder and args.decoder.is_file():
        files = list(files) + [(args.decoder, 'rt/nbt_decoder', RT + '/nbt_decoder', '700')]
        print('including', args.decoder, '(decoder mode, used unless decoder.off is on the car)')
    carplay = args.built.resolve() / 'programs' / 'nbt_carplay' if args.built else None
    if carplay and carplay.is_file():
        files = list(files) + [(carplay, 'rt/nbt_carplay', RT + '/nbt_carplay', '700')]
        print('including', carplay, '(CarPlay mode, used unless carplay.off is on the car)')
    # CarPlay's car icon (2026-12-03): local/carplay.oem-icon.png, the driver's own picture (local/ is not committed),
    # goes to the package when it is there; nbt_carplay takes it before the car's own logo (cp_airplay.c, oem_icon)
    icon = REPO / 'local' / 'carplay.oem-icon.png'
    if icon.is_file():
        files = list(files) + [(icon, 'rt/carplay.oem-icon.png', RT + '/carplay.oem-icon.png', '644')]
        print('including', icon, "(CarPlay's car icon)")
    shim = args.built.resolve() / 'programs' / 'libnbt_a2i_shim.so' if args.built else None
    if shim and shim.is_file():
        files = list(files) + [(shim, 'rt/libnbt_a2i_shim.so', RT + '/libnbt_a2i_shim.so', '755')]
    if OUT.exists():
        shutil.rmtree(OUT)
    entries = []
    for source, name, target, mode in files:
        data = pems[name] if name in pems else source.read_bytes()
        if name.endswith('.sh'):
            data = data.replace(b'\r\n', b'\n')     # the car's shell does not accept CR
        destination = OUT / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(data)
        entries.append({'source': name, 'target': target, 'mode': mode, 'size': len(data),
                        'sha256': hashlib.sha256(data).hexdigest()})
        print('%-42s %8d' % (name, len(data)))
    try:
        manifest = build_manifest(version, entries, args.source_commit, args.provenance)
    except ValueError as exc:
        sys.exit(str(exc))
    if manifest['source_commit'] is None:
        print('source commit unknown (developer build): recorded as null')
    (OUT / 'manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
    print('distribution', manifest['distribution'])
    print('payload', version, '->', OUT)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""phone_update.c on the PC against a simulated NBT Updater (test_phone_update_harness.c), in a fake head unit: slot A
runs, slot B holds an older version (proven, with a program this package no longer has).
  - a release is installed into B as the PC installer does it: files and modes, the stale program gone, version, no
    mark and no "proven", the slot file B, the loader and the manifest swapped in, the package folder's file, the
    running slot's mark gone; slot A untouched. Sizes around SHA-256's 64-byte blocks check its SHA-256 against Python's;
  - installed again with B running: into A, the unchanged plugin folder not swapped;
  - a damaged file: nothing changed at all (no slot touched, nothing staged left);
  - targets outside the new slot, Plugins/NbtAndroidAuto and the package folder, a package from before the slots and a
    head unit with no slot running: refused.
Needs gcc.   python3 src/android_auto/phone/test_phone_update.py"""
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent


def main():
    t = Path(tempfile.mkdtemp())
    car = t / 'car'
    rt, plugin, link = car / 'rt', car / 'plugin', car / 'slot-link'
    defs = ['-DRT_DIR="%s"' % rt, '-DPLUGIN_DIR="%s"' % plugin, '-DSTATUS_FILE="%s/status"' % car,
            '-DSLOT_INFO="%s/slot-info"' % car, '-DSLOT_LINK="%s"' % link]
    subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-I' + str(HERE), *defs,
                    str(HERE / 'phone_update.c'), str(HERE / 'test_phone_update_harness.c'), '-o', str(t / 'h')],
                   check=True)

    def fresh_car():
        shutil.rmtree(car, ignore_errors=True)
        for d in (rt / 'slot-a', rt / 'slot-b', plugin, link):
            d.mkdir(parents=True)
        (rt / 'slot-a/native_service').write_text('running version')
        (rt / 'slot-a/version').write_text('1.0\n')
        (rt / 'slot-b/native_service').write_text('old')
        (rt / 'slot-b/nbt_gone').write_text('a program the new package does not have')
        (rt / 'slot-b/proven').write_text('')
        (rt / 'slot').write_text('a\n')
        (plugin / 'libNbtAndroidAuto.so').write_text('old loader')
        (plugin / 'NbtAndroidAuto.manifest').write_text('old manifest')
        (link / 'unproven').write_text('')
        (car / 'slot-info').write_text('running=a\nselected=a\n')

    payload = t / 'payload'
    files = {   # source: (target, mode, data)
        'slot/native_service': ('{slot}/native_service', '700', os.urandom(100000)),
        'slot/boot.sh': ('{slot}/boot.sh', '700', b'#!/bin/sh\n' + b'x' * 45),   # 55 bytes: padding in one block
        'slot/cert.pem': ('{slot}/cert.pem', '600', b'c' * 56),                  # 56: padding needs a second block
        'slot/NbtAndroidAuto_ALL_Images.zip': ('{slot}/NbtAndroidAuto_ALL_Images.zip', '644', b'i' * 64),
        'slot/empty': ('{slot}/empty', '644', b''),
        'plugin/libNbtAndroidAuto.so': ('%s/libNbtAndroidAuto.so' % plugin, '755', b'new loader'),
        'plugin/NbtAndroidAuto.manifest': ('%s/NbtAndroidAuto.manifest' % plugin, '644', b'new manifest'),
        'rt/carplay.oem-icon.png': ('%s/carplay.oem-icon.png' % rt, '644', b'png'),
    }

    def write_payload(layout='slots', override=None):
        shutil.rmtree(payload, ignore_errors=True)
        entries = []
        for source, (target, mode, data) in files.items():
            (payload / source).parent.mkdir(parents=True, exist_ok=True)
            (payload / source).write_bytes(data)
            entries.append({'source': source, 'target': target, 'mode': mode, 'size': len(data),
                            'sha256': hashlib.sha256(data).hexdigest()})
        if override:
            entries[0].update(override)
        (payload / 'manifest.json').write_text(json.dumps({'version': '9.9', 'layout': layout, 'files': entries}, indent=1))

    def install():
        return subprocess.run([str(t / 'h'), str(payload)], capture_output=True, text=True)

    def mode(p):
        return '%o' % (p.stat().st_mode & 0o777)

    # 1. into slot B
    fresh_car()
    write_payload()
    r = install()
    assert r.returncode == 0 and 'END OK 9.9' in r.stdout, r.stdout
    for source, (target, m, data) in files.items():
        path = Path(target.replace('{slot}', str(rt / 'slot-b')))
        assert path.read_bytes() == data and mode(path) == m, (source, mode(path))
    b = rt / 'slot-b'
    assert not (b / 'nbt_gone').exists() and not (b / 'unproven').exists() and not (b / 'proven').exists(), os.listdir(b)
    assert (b / 'version').read_text() == '9.9\n' and (rt / 'slot').read_text() == 'b\n'
    assert sorted(os.listdir(plugin)) == ['NbtAndroidAuto.manifest', 'libNbtAndroidAuto.so']
    assert not (rt / 'plugin.new').exists() and not (rt / 'plugin.old').exists()
    assert not (link / 'unproven').exists(), 'the running slot keeps its mark: the reboot would count as a crash'
    assert (rt / 'slot-a/native_service').read_text() == 'running version' and (rt / 'slot-a/version').read_text() == '1.0\n'
    assert not [n for n in os.listdir(b) if n.endswith(('.new', '.tmp'))], os.listdir(b)

    # 2. again, B running: into A; the plugin folder is the same and stays
    (car / 'slot-info').write_text('running=b\n')
    before = (plugin / 'libNbtAndroidAuto.so').stat().st_ino
    r = install()
    assert r.returncode == 0 and 'into slot A (B is in use)' in r.stdout, r.stdout
    assert (rt / 'slot').read_text() == 'a\n' and (rt / 'slot-a/version').read_text() == '9.9\n'
    assert (plugin / 'libNbtAndroidAuto.so').stat().st_ino == before, 'the unchanged plugin folder was swapped'

    # 3. a damaged file: nothing changes
    fresh_car()
    write_payload()
    (payload / 'slot/cert.pem').write_bytes(b'd' * 56)
    r = install()
    assert r.returncode == 6 and 'nothing installed' in r.stdout, r.stdout
    assert (rt / 'slot').read_text() == 'a\n' and (rt / 'slot-b/proven').exists() and (rt / 'slot-b/nbt_gone').exists()
    assert (rt / 'slot-b/native_service').read_text() == 'old' and not (rt / 'slot-b/unproven').exists()
    assert (plugin / 'libNbtAndroidAuto.so').read_text() == 'old loader' and not (rt / 'plugin.new').exists()
    assert not [n for n in os.listdir(rt / 'slot-b') if n.endswith('.new')] and (link / 'unproven').exists()

    # 4. refused: targets elsewhere, the package folder's own control files, an old layout, no slot running
    for bad in ({'target': '{slot}/../slot-a/native_service'}, {'target': '/etc/passwd'},
                {'target': '%s/slot' % rt}, {'target': '%s/slot-a/x' % rt}, {'target': '{slot}/proven'},
                {'source': '../secret'}):
        fresh_car()
        write_payload(override=bad)
        r = install()
        assert r.returncode == 5 and 'END ERR bad manifest' in r.stdout, (bad, r.stdout)
        assert (rt / 'slot').read_text() == 'a\n' and (rt / 'slot-b/native_service').read_text() == 'old', bad
    fresh_car()
    write_payload(layout='flat')
    r = install()
    assert r.returncode == 5, r.stdout
    fresh_car()
    (car / 'slot-info').unlink()
    write_payload()
    r = install()
    assert r.returncode == 4 and 'no slot running' in r.stdout, r.stdout

    shutil.rmtree(t)
    print('phone_update: install into the other slot, again, damaged file, refused targets / layout / no slot: OK')


if __name__ == '__main__':
    main()

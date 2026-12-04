#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
"""Unit tests for scripts/validate_payload.py (stdlib unittest only).

Run from the repository root:

    python -I scripts/test_validate_payload.py -v

All fixtures are synthetic. Minimal ELF32 files are generated in memory by make_elf32(), PEM files are
seeded random bytes, and every tree or ZIP archive lives in a tempfile.TemporaryDirectory that is removed
afterwards. Nothing is written into the repository, and no network or subprocess is used. The only
repository files read are the committed installer/validation JSON files, and only by the real-baseline
tests, which are skipped when the local release copy under .local/ is absent.
"""

import contextlib
import copy
import hashlib
import importlib.util
import io
import json
import os
import random
import struct
import sys
import tempfile
import unittest
import warnings
import zipfile
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(HERE)
MODULE_PATH = os.path.join(HERE, 'validate_payload.py')

_spec = importlib.util.spec_from_file_location('validate_payload', MODULE_PATH)
vp = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(vp)

REAL_PAYLOAD = os.path.join(REPO_ROOT, '.local', 'release', 'v2026.11.28', 'extracted',
                            'NBT-AndroidAuto-Python-2026.11.28', 'payload')
REAL_BASELINE = os.path.join(REPO_ROOT, 'installer', 'validation', 'baseline-v2026.11.28.json')
REAL_POLICY = os.path.join(REPO_ROOT, 'installer', 'validation', 'policy-experimental-3file.json')

BASE_VERSION = '2026.11.28'
CAND_VERSION = '2026.11.28-sleep.abcdef1'
CAND_COMMIT = 'abcdef1' + '0' * 33
RELEASE_COMMIT = '1234567' + '8' * 33
PLUGIN = 'plugin/libNbtAndroidAuto.so'
PROGRAMS = ('rt/nbt_knob', 'rt/nbt_cluster', 'rt/nbt_hwvideo')
CHANGED = (PLUGIN, 'rt/nbt_knob', 'rt/nbt_cluster')
PEMS = ('rt/cert.pem', 'rt/key.pem', 'rt/ca.pem')
PAYLOAD_PREFIX = 'NBT-AndroidAuto-Python-2026.11.28/payload/'
DISCLAIMER_TEXT = 'PASSING CHECKS DO NOT PROVE VEHICLE COMPATIBILITY'
FILE_MODES = {'rt/nbt_knob': '700', 'rt/nbt_cluster': '700', 'rt/nbt_hwvideo': '700', PLUGIN: '755',
              'rt/cert.pem': '600', 'rt/key.pem': '600', 'rt/ca.pem': '600', 'rt/notes.txt': '644'}
PROGRAM_NEEDED = {'rt/nbt_knob': ('libcpp.so.4', 'libc.so.3'),
                  'rt/nbt_cluster': ('libm.so.2', 'libcpp.so.4', 'libc.so.3'),
                  'rt/nbt_hwvideo': ('libcpp.so.4', 'libc.so.3')}
PLUGIN_NEEDED = ('libAppFramework.A.so', 'libCoreFramework.A.so', 'libcpp-ne.so.4', 'libc.so.3')
PROGRAM_IMPORTS = ('printf', 'memcpy')
PLUGIN_IMPORTS = ('_ZN3bmw9PluginApp4postEPNS_8RunnableEj', 'memcpy')
PROGRAM_SYMBOLS = (('main', 'FUNC', 'GLOBAL', 16),)
PLUGIN_SYMBOLS = (('pluginAppInfo', 'OBJECT', 'GLOBAL', 20), ('plugin_entry', 'FUNC', 'GLOBAL', 32))
HMI_A_SHA = hashlib.sha256(b'synthetic HMI library A').hexdigest()
HMI_C_SHA = hashlib.sha256(b'synthetic HMI library C').hexdigest()
STUB_BYTES = b'synthetic stub library'
STUB_SHA = hashlib.sha256(STUB_BYTES).hexdigest()
DENYLIST = [r'^libAppFramework', r'^libCoreFramework', r'^libsys_dsi_colibry', r'^libwal_nvidia', r'^libKD',
            r'^libnmsdk', r'^libNmeVideoDevice', r'^libc\.so', r'^libcpp', r'^libstdc\+\+', r'^ld-linux',
            r'^libm\.so', r'^libsocket\.so', r'^libusbdi\.so']

SHT_PROGBITS, SHT_STRTAB, SHT_HASH, SHT_DYNAMIC, SHT_DYNSYM = 1, 3, 5, 6, 11
SHF_WRITE, SHF_ALLOC, SHF_EXEC = 1, 2, 4
DT_NULL, DT_NEEDED, DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT = 0, 1, 4, 5, 6, 10, 11
DT_SONAME, DT_RPATH, DT_DEBUG, DT_RUNPATH = 14, 15, 21, 29
HASH_NBUCKET = 7
TYPE_CODE = {'NOTYPE': 0, 'OBJECT': 1, 'FUNC': 2}
BIND_CODE = {'LOCAL': 0, 'GLOBAL': 1, 'WEAK': 2}
PROGRAM_TEXT = b'\x55\x89\xe5' + b'\x90' * 61

_DEFAULT = object()


# ================================================================ synthetic ELF32 builder
def _align4(value):
    return (value + 3) & ~3


def _elf_hash(name):
    value = 0
    for char in name.encode('latin-1'):
        value = ((value << 4) + char) & 0xffffffff
        high = value & 0xf0000000
        if high:
            value ^= high >> 24
        value &= ~high & 0xffffffff
    return value


def make_elf32(etype='EXEC', interp=None, needed=(), soname=None, rpath=None, runpath=None,
               defined=None, undefined=(), comment=('GCC: (GNU) 4.4.2',), text=None,
               machine=3, ei_class=1, ei_data=1, hash_nchain=None, extra_dyn=0,
               extra_nonalloc=(), corrupt=(), extra_tags=(), extra_loads=()):
    """Build a minimal loader-consistent ELF32 little-endian i386 image in memory.

    etype 'EXEC' (ET_EXEC) or 'DYN' (ET_DYN). defined: (name, type, bind, size[, shndx]) tuples; shndx
    overrides the section index (for example 0xfff1 for SHN_ABS). undefined: imported names. corrupt knobs,
    each breaking one property: text_missing, phnum_big, phentsize, ehsize, phdr_oob,
    shdr_oob, section_oob, no_sections, interp_shdr, dynamic_shdr, dynstr_shdr, strtab_outside,
    entry_outside, no_hash. hash_nchain overrides the DT_HASH nchain field, extra_dyn adds DT_DEBUG entries,
    extra_nonalloc is a list of (name, bytes) non-allocated sections, extra_tags is a list of (tag, value)
    dynamic entries inserted before DT_NULL, extra_loads is a list of (vaddr, memsz, flags) additional
    PT_LOAD program headers (they do not change the bytes of the image).
    """
    corrupt = frozenset(corrupt)
    base = 0x08048000 if etype == 'EXEC' else 0
    e_type = 2 if etype == 'EXEC' else 3
    if defined is None:
        defined = PROGRAM_SYMBOLS if etype == 'EXEC' else PLUGIN_SYMBOLS
    if text is None:
        text = PROGRAM_TEXT

    dynstr = bytearray(b'\x00')

    def add_str(value):
        offset = len(dynstr)
        dynstr.extend(value.encode('latin-1') + b'\x00')
        return offset

    needed_offs = [add_str(name) for name in needed]
    soname_off = add_str(soname) if soname is not None else None
    rpath_off = add_str(rpath) if rpath is not None else None
    runpath_off = add_str(runpath) if runpath is not None else None
    symbols = [(item[0], TYPE_CODE[item[1]], BIND_CODE[item[2]], item[3], item[4] if len(item) > 4 else None, True)
               for item in defined]
    symbols += [(name, 0, BIND_CODE['GLOBAL'], 0, None, False) for name in undefined]
    sym_name_offs = [add_str(sym[0]) for sym in symbols]
    dynstr = bytes(dynstr)
    nsym = len(symbols) + 1
    interp_bytes = interp.encode('latin-1') + b'\x00' if interp is not None else None
    comment_blob = b''.join(b'\x00' + item.encode('latin-1') for item in comment) + b'\x00' if comment else b''
    text_name = '.tex' if 'text_missing' in corrupt else '.text'
    extras = list(extra_nonalloc)

    def dynamic_entries(hash_va, sym_va, str_va):
        entries = [(DT_NEEDED, off) for off in needed_offs]
        if soname_off is not None:
            entries.append((DT_SONAME, soname_off))
        if rpath_off is not None:
            entries.append((DT_RPATH, rpath_off))
        if runpath_off is not None:
            entries.append((DT_RUNPATH, runpath_off))
        entries.extend([(DT_DEBUG, 0)] * extra_dyn)
        if 'no_hash' not in corrupt:
            entries.append((DT_HASH, hash_va))
        entries.extend([(DT_STRTAB, str_va), (DT_STRSZ, len(dynstr)), (DT_SYMTAB, sym_va),
                        (DT_SYMENT, 16)])
        entries.extend(extra_tags)
        entries.append((DT_NULL, 0))
        return entries

    names = ['.interp'] if interp_bytes is not None else []
    names += ['.hash', '.dynsym', '.dynstr', text_name, '.dynamic', '.comment']
    names += [name for name, _blob in extras]
    names.append('.shstrtab')
    shstr = bytearray(b'\x00')
    name_offs = {}
    for name in names:
        name_offs[name] = len(shstr)
        shstr.extend(name.encode('latin-1') + b'\x00')
    shstr = bytes(shstr)
    sizes = {'.hash': 4 * (2 + HASH_NBUCKET + nsym), '.dynsym': 16 * nsym, '.dynstr': len(dynstr),
             text_name: len(text), '.dynamic': 8 * len(dynamic_entries(0, 0, 0)),
             '.comment': len(comment_blob), '.shstrtab': len(shstr)}
    if interp_bytes is not None:
        sizes['.interp'] = len(interp_bytes)
    for name, blob in extras:
        sizes[name] = len(blob)

    phnum = (3 if interp_bytes is not None else 2) + len(extra_loads)
    cursor = 52 + 32 * phnum
    offsets = {}
    for name in names:
        cursor = _align4(cursor)
        offsets[name] = cursor
        cursor += sizes[name]
    body_end = cursor
    if 'no_sections' in corrupt:
        shnum, shoff, total = 0, 0, body_end
    else:
        shnum = len(names) + 1
        shoff = _align4(body_end)
        total = shoff + 40 * shnum
    index_of = dict((name, position + 1) for position, name in enumerate(names))

    buckets = [0] * HASH_NBUCKET
    chains = [0] * nsym
    for index, sym in enumerate(symbols, start=1):
        slot = _elf_hash(sym[0]) % HASH_NBUCKET
        chains[index] = buckets[slot]
        buckets[slot] = index
    header_nchain = nsym if hash_nchain is None else hash_nchain
    hash_bytes = (struct.pack('<II', HASH_NBUCKET, header_nchain)
                  + struct.pack('<%dI' % HASH_NBUCKET, *buckets)
                  + struct.pack('<%dI' % nsym, *chains))
    text_index = index_of[text_name]
    sym_table = bytearray(16)
    for index, (sym, name_off) in enumerate(zip(symbols, sym_name_offs), start=1):
        _name, type_code, bind_code, size, shndx_override, defined_here = sym
        shndx = text_index if defined_here else 0
        if shndx_override is not None:
            shndx = shndx_override
        value = 4 * index if defined_here else 0
        sym_table.extend(struct.pack('<IIIBBH', name_off, value, size,
                                     (bind_code << 4) | type_code, 0, shndx))

    str_va = base + offsets['.dynstr']
    if 'strtab_outside' in corrupt:
        str_va = base + total + 0x1000
    dyn_entries = dynamic_entries(base + offsets['.hash'], base + offsets['.dynsym'], str_va)
    dyn_bytes = b''.join(struct.pack('<II', tag, value) for tag, value in dyn_entries)

    bodies = {'.hash': hash_bytes, '.dynsym': bytes(sym_table), '.dynstr': dynstr, text_name: text,
              '.dynamic': dyn_bytes, '.comment': comment_blob, '.shstrtab': shstr}
    if interp_bytes is not None:
        bodies['.interp'] = interp_bytes
    for name, blob in extras:
        bodies[name] = blob
    image = bytearray(total)
    for name in names:
        blob = bodies[name]
        image[offsets[name]:offsets[name] + len(blob)] = blob

    load_size = total + (100 if 'phdr_oob' in corrupt else 0)
    phdrs = b''
    if interp_bytes is not None:
        off = offsets['.interp']
        phdrs += struct.pack('<IIIIIIII', 3, off, base + off, base + off,
                             len(interp_bytes), len(interp_bytes), 4, 1)
    phdrs += struct.pack('<IIIIIIII', 1, 0, base, base, load_size, load_size, 5, 0x1000)
    dyn_off = offsets['.dynamic']
    phdrs += struct.pack('<IIIIIIII', 2, dyn_off, base + dyn_off, base + dyn_off,
                         len(dyn_bytes), len(dyn_bytes), 6, 4)
    for vaddr, memsz, flags in extra_loads:
        # p_offset == p_vaddr keeps (p_vaddr - p_offset) % p_align == 0 for the 0x1000 alignment.
        phdrs += struct.pack('<IIIIIIII', 1, vaddr, vaddr, vaddr, memsz, memsz, flags, 0x1000)

    entry = base + offsets[text_name]
    if 'entry_outside' in corrupt:
        entry = base + total + 0x100
    ident = b'\x7fELF' + bytes([ei_class, ei_data, 1, 0]) + b'\x00' * 8
    e_shoff = total + 0x1000 if 'shdr_oob' in corrupt else shoff
    header = struct.pack('<16sHHIIIIIHHHHHH', ident, e_type, machine, 1, entry, 52, e_shoff, 0,
                         60 if 'ehsize' in corrupt else 52,
                         56 if 'phentsize' in corrupt else 32,
                         65 if 'phnum_big' in corrupt else phnum,
                         40, shnum, index_of['.shstrtab'] if shnum else 0)
    image[0:52] = header
    image[52:52 + len(phdrs)] = phdrs

    if shnum:
        specs = {'.interp': (SHT_PROGBITS, SHF_ALLOC, None, 0, 0),
                 '.hash': (SHT_HASH, SHF_ALLOC, '.dynsym', 0, 4),
                 '.dynsym': (SHT_DYNSYM, SHF_ALLOC, '.dynstr', 1, 16),
                 '.dynstr': (SHT_STRTAB, SHF_ALLOC, None, 0, 0),
                 text_name: (SHT_PROGBITS, SHF_ALLOC | SHF_EXEC, None, 0, 0),
                 '.dynamic': (SHT_DYNAMIC, SHF_ALLOC | SHF_WRITE, '.dynstr', 0, 8),
                 '.comment': (SHT_PROGBITS, 0, None, 0, 0),
                 '.shstrtab': (SHT_STRTAB, 0, None, 0, 0)}
        for name, _blob in extras:
            specs[name] = (SHT_PROGBITS, 0, None, 0, 0)
        table = bytearray(40)
        for name in names:
            sh_type, flags, link_name, info, entsize = specs[name]
            offset, size = offsets[name], sizes[name]
            if name == '.interp' and 'interp_shdr' in corrupt:
                offset += 1
            if name == '.dynamic' and 'dynamic_shdr' in corrupt:
                offset += 8
            if name == '.dynstr' and 'dynstr_shdr' in corrupt:
                size += 1
            if name == text_name and 'section_oob' in corrupt:
                size = 0x100000
            addr = base + offsets[name] if flags & SHF_ALLOC else 0
            link = index_of[link_name] if link_name else 0
            table.extend(struct.pack('<IIIIIIIIII', name_offs[name], sh_type, flags, addr,
                                     offset, size, link, info, 4, entsize))
        image[shoff:shoff + len(table)] = table
    return bytes(image)


def make_program(**kwargs):
    kwargs.setdefault('interp', vp.INTERPRETER)
    return make_elf32('EXEC', **kwargs)


def make_plugin(**kwargs):
    return make_elf32('DYN', **kwargs)


# ================================================================ synthetic release and candidate
def sha(data):
    return hashlib.sha256(data).hexdigest()


def json_bytes(obj):
    return (json.dumps(obj, indent=2, sort_keys=True) + '\n').encode('ascii')


def write_bytes(path, data):
    parent = os.path.dirname(path)
    if parent and not os.path.isdir(parent):
        os.makedirs(parent)
    with open(path, 'wb') as handle:
        handle.write(data)
    return path


def write_tree(root, files):
    for name, data in files.items():
        write_bytes(os.path.join(root, *name.split('/')), data)
    return root


def snapshot(path):
    entries = []
    for dirpath, dirnames, filenames in os.walk(path):
        for name in dirnames + filenames:
            entries.append(os.path.relpath(os.path.join(dirpath, name), path))
    return sorted(entries)


def text_for(label):
    return hashlib.sha256(label.encode('utf-8')).digest() * 2


def _fake_pem(rng, size):
    blob = bytes(rng.randrange(256) for _ in range(size))
    if blob[:4] == b'\x7fELF':
        blob = b'\x00' + blob[1:]
    return blob


def _program_bytes(name, variant=None, **overrides):
    if variant is None:
        variant = name in CHANGED
    kwargs = dict(needed=PROGRAM_NEEDED[name], undefined=PROGRAM_IMPORTS,
                  text=text_for(name + ('#v2' if variant else '')))
    kwargs.update(overrides)
    return make_program(**kwargs)


def _plugin_bytes(variant=True, **overrides):
    kwargs = dict(needed=PLUGIN_NEEDED, undefined=PLUGIN_IMPORTS,
                  text=text_for(PLUGIN + ('#v2' if variant else '')))
    kwargs.update(overrides)
    return make_plugin(**kwargs)


def build_payload(candidate=False):
    files = {}
    for name in PROGRAMS:
        files[name] = _program_bytes(name, variant=candidate and name in CHANGED)
    files[PLUGIN] = _plugin_bytes(variant=candidate)
    rng = random.Random(20261204)
    for name, size in zip(PEMS, (300, 500, 400)):
        files[name] = _fake_pem(rng, size)
    files['rt/notes.txt'] = b'synthetic data file for validator tests\n'
    return files


def target_for(source):
    if source == PLUGIN:
        return vp.PLUGIN_ROOT + 'libNbtAndroidAuto.so'
    return vp.RT_ROOT + source.split('/')[-1]


def manifest_for(files, version=BASE_VERSION):
    entries = []
    for source in sorted(files):
        if source == 'manifest.json':
            continue
        data = files[source]
        entries.append({'source': source, 'target': target_for(source),
                        'mode': FILE_MODES.get(source, '644'), 'size': len(data), 'sha256': sha(data)})
    return {'version': version, 'files': entries}


def manifest_entry(manifest, source):
    for item in manifest['files']:
        if item['source'] == source:
            return item
    raise KeyError(source)


def make_policy():
    return {
        'schema': 1, 'name': 'experimental-3file', 'baseline_version': BASE_VERSION,
        'allowed_changed': list(CHANGED), 'require_changed': list(CHANGED), 'allowed_new_files': [],
        'version_pattern': r'^2026\.11\.28-sleep\.[0-9a-f]{7}$', 'version_must_differ_from_baseline': True,
        'extra_needed': {}, 'stub_name_denylist': list(DENYLIST),
        'stub_sha256': [{'name': 'synthetic-stub', 'sha256': STUB_SHA, 'origin': 'synthetic test fixture'}],
        'compiler_comment_policy': {'production': 'fail', 'compile-check': 'warn'},
        'expected_comment': ['GCC: (GNU) 4.4.2'],
        'plugin_app_info': {'name': 'pluginAppInfo', 'type': 'OBJECT', 'bind': 'GLOBAL', 'size': 20},
        'size_ratio': {'min': 0.5, 'max': 2.0},
        'authorized_hmi_sha256': {'libAppFramework.A.so': [HMI_A_SHA], 'libCoreFramework.A.so': [HMI_C_SHA]},
        'warnings_fail_production': True, 'acknowledged_warnings': [],
    }


def make_provenance(files, meta, version=CAND_VERSION, commit=CAND_COMMIT):
    outputs = {}
    for name in CHANGED:
        data = files.get(name, b'')
        outputs[name] = {'sha256': sha(data), 'size': len(data)}
    return {
        'schema': 1, 'kind': 'production-build', 'version': version,
        'source': {'commit': commit, 'tree_clean': True},
        'release_baseline': {'tag': 'v' + BASE_VERSION, 'commit': meta['commit'],
                             'zip_sha256': meta['zip_sha256']},
        'toolchain': {'qcc_version_output': 'qcc -V: gcc_ntox86 version 4.4.2 (synthetic fixture)',
                      'sdp_version': '6.5.0'},
        'build_commands': ['qcc -o build/libNbtAndroidAuto.so plugin/main.cpp',
                           'qcc -o build/nbt_knob rt/knob.c',
                           'qcc -o build/nbt_cluster rt/cluster.c'],
        'hmi_libraries': {'libAppFramework.A.so': HMI_A_SHA, 'libCoreFramework.A.so': HMI_C_SHA},
        'outputs': outputs, 'optional': {},
    }


def make_zip(members):
    """members: list of (name, data, external_attr or None). Names are written verbatim."""
    buffer = io.BytesIO()
    with warnings.catch_warnings():
        warnings.simplefilter('ignore')
        with zipfile.ZipFile(buffer, 'w', zipfile.ZIP_DEFLATED) as archive:
            for name, data, attr in members:
                info = zipfile.ZipInfo('placeholder')
                info.filename = name
                info.compress_type = zipfile.ZIP_DEFLATED
                if attr is not None:
                    info.external_attr = attr
                archive.writestr(info, data)
    return buffer.getvalue()


def zip_members(files, prefix=PAYLOAD_PREFIX):
    return [(prefix + name, data, None) for name, data in sorted(files.items())]


def encrypt_flag(blob):
    """Set general-purpose bit 0 (encrypted) in every local and central header of a ZIP blob."""
    out = bytearray(blob)
    for signature, offset in ((b'PK\x03\x04', 6), (b'PK\x01\x02', 8)):
        index = out.find(signature)
        while index >= 0:
            out[index + offset] |= 0x01
            index = out.find(signature, index + 4)
    return bytes(out)


class Fixture(object):
    """Synthetic release, baseline, policy, candidate and provenance, written once per test module."""

    def __init__(self, root):
        self.root = root
        self.release_payload = build_payload()
        self.release_all = dict(self.release_payload)
        self.release_all['manifest.json'] = json_bytes(manifest_for(self.release_payload))
        self.release_dir = write_tree(os.path.join(root, 'release', 'payload'), self.release_all)
        self.release_zip = make_zip(zip_members(self.release_all))
        self.zip_path = write_bytes(os.path.join(root, 'release.zip'), self.release_zip)
        self.sums_path = write_bytes(os.path.join(root, 'SHA256SUMS'), b'synthetic sha256sums')
        raw_manifest = self.release_all['manifest.json']
        self.meta = {'tag': 'v' + BASE_VERSION, 'commit': RELEASE_COMMIT, 'zip_name': 'synthetic-release.zip',
                     'zip_size': len(self.release_zip), 'zip_sha256': sha(self.release_zip),
                     'sha256sums_sha256': sha(b'synthetic sha256sums'), 'manifest_sha256': sha(raw_manifest),
                     'manifest_size': len(raw_manifest)}
        self.base = vp.build_baseline(self.release_dir, self.meta)
        self.base_path = write_bytes(os.path.join(root, 'baseline.json'), json_bytes(self.base))
        self.policy = make_policy()
        self.policy_path = write_bytes(os.path.join(root, 'policy.json'), json_bytes(self.policy))
        self.cand_payload = build_payload(candidate=True)
        self.cand_files = dict(self.cand_payload)
        self.cand_files['manifest.json'] = json_bytes(manifest_for(self.cand_payload, CAND_VERSION))
        self.prov = make_provenance(self.cand_files, self.meta)
        self.prov_path = write_bytes(os.path.join(root, 'provenance.json'), json_bytes(self.prov))
        self.cand_dir = write_tree(os.path.join(root, 'candidate', 'payload'), self.cand_files)
        self._counter = 0

    def new_dir(self):
        self._counter += 1
        path = os.path.join(self.root, 'work-%04d' % self._counter)
        os.makedirs(path)
        return path


FX = None
_TMP = None
# Real pinned anchor captured before the test seam is swapped in.
REAL_PINNED = dict(vp.PINNED_RELEASE)
_ORIG_PINNED = None


def setUpModule():
    global FX, _TMP, _ORIG_PINNED
    _TMP = tempfile.TemporaryDirectory(prefix='validate-payload-tests-')
    FX = Fixture(_TMP.name)
    # Test seam: the pinned release anchor is the synthetic release metadata.
    _ORIG_PINNED = vp.PINNED_RELEASE
    vp.PINNED_RELEASE = dict(FX.meta)


def tearDownModule():
    vp.PINNED_RELEASE = _ORIG_PINNED
    _TMP.cleanup()


# ================================================================ run helpers
def candidate(changes=None, drop=(), extra=None, manifest_edit=None, version=CAND_VERSION):
    """Candidate file map: the valid candidate with edits. drop removes files from the map only
    (the manifest still lists them); extra adds files that the manifest does not list."""
    payload = dict(FX.cand_payload)
    payload.update(changes or {})
    manifest = manifest_for(payload, version)
    if manifest_edit is not None:
        manifest_edit(manifest)
    files = dict(payload)
    for name in drop:
        files.pop(name, None)
    files.update(extra or {})
    files['manifest.json'] = json_bytes(manifest)
    return files


def prov_for(files, meta=None):
    return make_provenance(files, FX.meta if meta is None else meta)


def run(files, mode='production', base=None, policy=_DEFAULT, prov=_DEFAULT, release_dir=_DEFAULT,
        strict=None, release_zip=_DEFAULT, provenance_sha256=None):
    payload = vp.Payload('candidate', 'dir', files, [])
    return vp.validate(FX.base if base is None else base,
                       FX.policy if policy is _DEFAULT else policy,
                       payload,
                       FX.prov if prov is _DEFAULT else prov,
                       mode,
                       release_dir=FX.release_dir if release_dir is _DEFAULT else release_dir,
                       strict=strict,
                       release_zip=FX.zip_path if release_zip is _DEFAULT else release_zip,
                       provenance_sha256=provenance_sha256)


def fail_ids(rep):
    return set(f.id for f in rep.findings if f.level == 'FAIL')


def warn_ids(rep):
    return set(f.id for f in rep.findings if f.level == 'WARN')


def finding_paths(rep, check_id, level='FAIL'):
    return [f.path for f in rep.findings if f.id == check_id and f.level == level]


def details(rep):
    return '\n'.join('[%s] %s %s: %s' % (f.level, f.id, f.path or '', f.message)
                     for f in rep.findings if f.level != 'INFO')


def run_main(argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = vp.main(argv)
    return code, out.getvalue(), err.getvalue()


class ValidatorTestCase(unittest.TestCase):
    def assertRejectedWith(self, rep, check_id):
        self.assertEqual(rep.verdict, vp.REJECTED, details(rep))
        self.assertEqual(rep.exit_code, vp.EXIT_FAIL)
        self.assertIn(check_id, fail_ids(rep), details(rep))

    def assertWarnedWith(self, rep, check_id):
        self.assertIn(check_id, warn_ids(rep), details(rep))


# ================================================================ positive path
class PositiveTests(ValidatorTestCase):
    def test_candidate_accepted_in_production(self):
        rep = run(FX.cand_files)
        self.assertEqual(rep.verdict, vp.ACCEPTED, details(rep))
        self.assertEqual(rep.exit_code, 0)
        self.assertEqual(fail_ids(rep), set())
        self.assertEqual(warn_ids(rep), set())

    def test_candidate_accepted_through_main(self):
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path, '--provenance', FX.prov_path]
        code, out, _err = run_main(argv)
        self.assertEqual(code, 0, out)
        self.assertIn('VERDICT: ACCEPTED', out)

    def test_zip_candidate_accepted_and_outside_member_counted(self):
        members = zip_members(FX.cand_files) + [('README.txt', b'outside the payload root', None)]
        path = write_bytes(os.path.join(FX.new_dir(), 'candidate.zip'), make_zip(members))
        candidate_obj = vp.load_candidate(path)
        rep = vp.validate(FX.base, FX.policy, candidate_obj, FX.prov, 'production',
                          release_dir=FX.release_dir, release_zip=FX.zip_path)
        self.assertEqual(rep.verdict, vp.ACCEPTED, details(rep))
        self.assertEqual(rep.facts.get('zip_members_outside_payload_root'), 1)

    def test_disk_directory_candidate_accepted(self):
        candidate_obj = vp.load_candidate(FX.cand_dir)
        rep = vp.validate(FX.base, FX.policy, candidate_obj, FX.prov, 'production',
                          release_dir=FX.release_dir, release_zip=FX.zip_path)
        self.assertEqual(rep.verdict, vp.ACCEPTED, details(rep))

    def test_compile_check_passes_structure_but_is_never_accepted(self):
        rep = run(FX.cand_files, mode='compile-check', release_dir=None)
        self.assertEqual(rep.verdict, vp.COMPILE_CHECK_VERDICT)
        self.assertNotIn('ACCEPTED', rep.verdict)
        self.assertEqual(rep.exit_code, 0, details(rep))
        self.assertTrue(rep.structural_ok)

    def test_report_mode_never_accepts_and_classifies_changed_files(self):
        rep = run(FX.cand_files, mode='report', policy=None)
        self.assertEqual(rep.verdict, vp.REPORT_VERDICT)
        self.assertEqual(rep.exit_code, 0)
        statuses = dict((record['path'], record['status']) for record in rep.files)
        self.assertEqual(statuses[PLUGIN], 'DIFFERENT')
        self.assertEqual(statuses['rt/nbt_knob'], 'DIFFERENT')
        self.assertEqual(statuses['rt/nbt_hwvideo'], 'SAME')
        self.assertEqual(statuses['rt/cert.pem'], 'SAME')

    def test_report_mode_on_release_itself_is_all_same(self):
        rep = run(FX.release_all, mode='report', policy=None, release_dir=FX.release_dir, release_zip=FX.zip_path)
        statuses = set(record['status'] for record in rep.files)
        self.assertEqual(statuses, set(['SAME']))

    def test_report_mode_same_stripped_when_only_nonalloc_content_differs(self):
        files = dict(FX.cand_files)
        files['rt/nbt_hwvideo'] = _program_bytes('rt/nbt_hwvideo', variant=False,
                                                 extra_nonalloc=[('.note.synthetic', b'synthetic note')])
        rep = run(files, mode='report', policy=None, release_dir=FX.release_dir, release_zip=FX.zip_path)
        statuses = dict((record['path'], record['status']) for record in rep.files)
        self.assertEqual(statuses['rt/nbt_hwvideo'], 'SAME-STRIPPED')


# ================================================================ V01 manifest schema
class V01ManifestSchemaTests(ValidatorTestCase):
    def test_manifest_must_be_an_object(self):
        files = candidate()
        files['manifest.json'] = b'[]\n'
        self.assertRejectedWith(run(files), 'V01')

    def test_version_key_missing(self):
        def edit(manifest):
            del manifest['version']
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V01')

    def test_entry_missing_sha256(self):
        def edit(manifest):
            del manifest_entry(manifest, 'rt/nbt_knob')['sha256']
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V01')

    def test_source_with_parent_traversal(self):
        def edit(manifest):
            manifest_entry(manifest, 'rt/nbt_knob')['source'] = '../nbt_knob'
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V01')

    def test_target_outside_runtime_roots(self):
        def edit(manifest):
            manifest_entry(manifest, 'rt/nbt_knob')['target'] = '/etc/passwd'
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V01')

    def test_mode_not_octal(self):
        def edit(manifest):
            manifest_entry(manifest, PLUGIN)['mode'] = 'rwx'
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V01')

    def test_files_not_a_list(self):
        def edit(manifest):
            manifest['files'] = {}
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V01')


# ================================================================ V02 missing file
class V02MissingFileTests(ValidatorTestCase):
    def test_missing_plugin_is_flagged_by_path(self):
        rep = run(candidate(drop=(PLUGIN,)))
        self.assertRejectedWith(rep, 'V02')
        self.assertIn(PLUGIN, finding_paths(rep, 'V02'))

    def test_missing_program_is_rejected(self):
        self.assertRejectedWith(run(candidate(drop=('rt/nbt_knob',))), 'V02')


# ================================================================ V03 unexpected file
class V03UnexpectedFileTests(ValidatorTestCase):
    def test_file_neither_in_manifest_nor_baseline(self):
        rep = run(candidate(extra={'rt/extra_tool': b'synthetic tool'}))
        self.assertRejectedWith(rep, 'V03')
        self.assertIn('rt/extra_tool', finding_paths(rep, 'V03'))

    def test_unlisted_elf_binary_is_v13_and_v03(self):
        rep = run(candidate(extra={'rt/helper_bin': make_program()}))
        self.assertRejectedWith(rep, 'V03')
        self.assertIn('V13', fail_ids(rep))


# ================================================================ V04 unexpected change
class V04UnexpectedChangeTests(ValidatorTestCase):
    def test_protected_hwvideo_changed(self):
        changes = {'rt/nbt_hwvideo': _program_bytes('rt/nbt_hwvideo', variant=True)}
        rep = run(candidate(changes=changes))
        self.assertRejectedWith(rep, 'V04')
        self.assertIn('rt/nbt_hwvideo', finding_paths(rep, 'V04'))

    def test_unlisted_data_file_changed(self):
        rep = run(candidate(changes={'rt/notes.txt': b'changed notes\n'}))
        self.assertRejectedWith(rep, 'V04')

    def test_pem_changed_is_reported_as_v08(self):
        # A PEM change is reported under V08 only; no V04 finding is expected for PEM files.
        changes = {'rt/cert.pem': b'-changed-' + FX.release_payload['rt/cert.pem'][8:]}
        rep = run(candidate(changes=changes))
        self.assertRejectedWith(rep, 'V08')
        self.assertIn('rt/cert.pem', finding_paths(rep, 'V08'))


# ================================================================ V05 manifest integrity
class V05ManifestIntegrityTests(ValidatorTestCase):
    def test_manifest_sha256_does_not_match_bytes(self):
        def edit(manifest):
            manifest_entry(manifest, 'rt/nbt_hwvideo')['sha256'] = '0' * 64
        rep = run(candidate(manifest_edit=edit))
        self.assertRejectedWith(rep, 'V05')
        self.assertIn('rt/nbt_hwvideo', finding_paths(rep, 'V05'))

    def test_manifest_size_does_not_match_bytes(self):
        def edit(manifest):
            manifest_entry(manifest, PLUGIN)['size'] += 1
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V05')


# ================================================================ V06 version string
class V06VersionTests(ValidatorTestCase):
    def test_version_equal_to_baseline(self):
        self.assertRejectedWith(run(candidate(version=BASE_VERSION)), 'V06')

    def test_version_equal_to_baseline_even_if_pattern_allows_it(self):
        policy = dict(FX.policy, version_pattern=r'^.*$')
        self.assertRejectedWith(run(candidate(version=BASE_VERSION), policy=policy), 'V06')

    def test_version_with_non_hex_suffix(self):
        self.assertRejectedWith(run(candidate(version='2026.11.28-sleep.XYZXYZX')), 'V06')

    def test_version_with_plus_separator(self):
        self.assertRejectedWith(run(candidate(version='2026.11.28+sleep.abcdef1')), 'V06')

    def test_short_sha_mismatch_is_reported_by_v28(self):
        # A short commit prefix that does not match is reported under V28 (commit prefix binding), not V06.
        files = candidate(version='2026.11.28-sleep.1234567')
        rep = run(files)
        self.assertRejectedWith(rep, 'V28')
        self.assertNotIn('V06', fail_ids(rep))


# ================================================================ V07 modes
class V07ModeTests(ValidatorTestCase):
    def test_plugin_mode_differs_from_baseline(self):
        def edit(manifest):
            manifest_entry(manifest, PLUGIN)['mode'] = '700'
        rep = run(candidate(manifest_edit=edit))
        self.assertRejectedWith(rep, 'V07')
        self.assertIn(PLUGIN, finding_paths(rep, 'V07'))


# ================================================================ V08 PEM identity
class V08PemTests(ValidatorTestCase):
    def test_unexpected_pem_file(self):
        rep = run(candidate(extra={'rt/extra.pem': b'x' * 40}))
        self.assertRejectedWith(rep, 'V08')
        self.assertIn('rt/extra.pem', finding_paths(rep, 'V08'))

    def test_pem_content_changed_is_detected_by_size_and_hash(self):
        changes = {'rt/key.pem': b'-changed-' + FX.release_payload['rt/key.pem'][8:]}
        rep = run(candidate(changes=changes))
        self.assertRejectedWith(rep, 'V08')
        self.assertIn('rt/key.pem', finding_paths(rep, 'V08'))


def _with(name, **overrides):
    """Candidate with one program or the plugin rebuilt using overrides (everything else stays valid)."""
    if name == PLUGIN:
        return candidate(changes={PLUGIN: _plugin_bytes(**overrides)})
    return candidate(changes={name: _program_bytes(name, **overrides)})


# ================================================================ V09 ELF identity
class V09ElfIdentityTests(ValidatorTestCase):
    def test_elf64_is_rejected_with_explicit_message(self):
        rep = run(_with('rt/nbt_knob', ei_class=2))
        self.assertRejectedWith(rep, 'V09')
        self.assertTrue(any('ELF64' in f.message for f in rep.findings if f.id == 'V09'))

    def test_x86_64_machine_is_wrong_architecture(self):
        rep = run(_with('rt/nbt_knob', machine=62))
        self.assertRejectedWith(rep, 'V09')
        self.assertTrue(any('wrong architecture' in f.message for f in rep.findings if f.id == 'V09'))

    def test_big_endian_is_rejected(self):
        rep = run(_with('rt/nbt_knob', ei_data=2))
        self.assertRejectedWith(rep, 'V09')
        self.assertTrue(any('big-endian' in f.message for f in rep.findings if f.id == 'V09'))


# ================================================================ V10 ELF type
class V10ElfTypeTests(ValidatorTestCase):
    def test_program_built_as_dyn(self):
        dyn_program = make_elf32('DYN', needed=PROGRAM_NEEDED['rt/nbt_knob'], undefined=PROGRAM_IMPORTS,
                                 defined=PROGRAM_SYMBOLS)
        self.assertRejectedWith(run(candidate(changes={'rt/nbt_knob': dyn_program})), 'V10')

    def test_plugin_built_as_exec(self):
        exec_plugin = make_elf32('EXEC', interp=vp.INTERPRETER, needed=PLUGIN_NEEDED,
                                 undefined=PLUGIN_IMPORTS, defined=PLUGIN_SYMBOLS)
        self.assertRejectedWith(run(candidate(changes={PLUGIN: exec_plugin})), 'V10')


# ================================================================ V11 interpreter
class V11InterpreterTests(ValidatorTestCase):
    def test_glibc_loader_as_interpreter(self):
        rep = run(_with('rt/nbt_knob', interp='/lib64/ld-linux-x86-64.so.2'))
        self.assertRejectedWith(rep, 'V11')

    def test_program_without_interpreter(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', interp=None)), 'V11')

    def test_plugin_with_interpreter(self):
        self.assertRejectedWith(run(_with(PLUGIN, interp=vp.INTERPRETER)), 'V11')


# ================================================================ V12 runtime dependencies
class V12NeededTests(ValidatorTestCase):
    def test_extra_needed_libc6(self):
        needed = PROGRAM_NEEDED['rt/nbt_knob'] + ('libc.so.6',)
        self.assertRejectedWith(run(_with('rt/nbt_knob', needed=needed)), 'V12')

    def test_extra_needed_inside_global_list_but_not_in_baseline(self):
        needed = PROGRAM_NEEDED['rt/nbt_knob'] + ('libAppFramework.A.so',)
        self.assertRejectedWith(run(_with('rt/nbt_knob', needed=needed)), 'V12')

    def test_dropped_needed_entry(self):
        # A dropped needed entry is a FAIL (decision D5), not a WARN.
        needed = ('libc.so.3',)
        self.assertRejectedWith(run(_with('rt/nbt_knob', needed=needed)), 'V12')

    def test_needed_order_change_is_only_a_warning_but_rejects_production(self):
        reordered = ('libc.so.3', 'libcpp.so.4', 'libm.so.2')
        files = candidate(changes={'rt/nbt_cluster': _program_bytes('rt/nbt_cluster', needed=reordered)})
        rep = run(files, prov=prov_for(files))
        self.assertWarnedWith(rep, 'V12')
        self.assertNotIn('V12', fail_ids(rep))
        self.assertEqual(rep.verdict, vp.REJECTED, details(rep))

    def test_plugin_needs_libstdcxx(self):
        needed = PLUGIN_NEEDED + ('libstdc++.so.6',)
        self.assertRejectedWith(run(_with(PLUGIN, needed=needed)), 'V12')


# ================================================================ V13 stock and stub packaging
class V13StockStubTests(ValidatorTestCase):
    def test_extra_shared_object_packaged(self):
        self.assertRejectedWith(run(candidate(extra={'plugin/libfoo.so': b'\x7fELF-synthetic'})), 'V13')

    def test_bmw_named_library_packaged(self):
        self.assertRejectedWith(run(candidate(extra={'rt/libAppFramework.A.so': b'data'})), 'V13')

    def test_static_library_packaged(self):
        self.assertRejectedWith(run(candidate(extra={'rt/libnbt_aa_core.a': b'!<arch>\n'})), 'V13')

    def test_file_with_stub_hash_packaged(self):
        rep = run(candidate(extra={'rt/stub_blob': STUB_BYTES}))
        self.assertRejectedWith(rep, 'V13')
        self.assertTrue(any('stub denylist' in f.message for f in rep.findings if f.id == 'V13'))

    def test_plugin_soname_on_denylist(self):
        self.assertRejectedWith(run(_with(PLUGIN, soname='libAppFramework.A.so')), 'V13')


# ================================================================ V14 structure: .text, main, FUNC
class V14StructureTests(ValidatorTestCase):
    def test_plugin_without_text_section(self):
        self.assertRejectedWith(run(_with(PLUGIN, corrupt=('text_missing',))), 'V14')

    def test_program_without_text_section(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('text_missing',))), 'V14')

    def test_program_without_main(self):
        rep = run(_with('rt/nbt_knob', defined=(('other_entry', 'FUNC', 'GLOBAL', 16),)))
        self.assertRejectedWith(rep, 'V14')

    def test_plugin_without_any_function(self):
        rep = run(_with(PLUGIN, defined=(('pluginAppInfo', 'OBJECT', 'GLOBAL', 20),)))
        self.assertRejectedWith(rep, 'V14')


# ================================================================ V15 header bounds and sanity
class V15BoundsTests(ValidatorTestCase):
    def test_truncated_to_header_plus_few_bytes(self):
        files = candidate(changes={PLUGIN: FX.cand_payload[PLUGIN][:60]})
        self.assertRejectedWith(run(files), 'V15')

    def test_truncated_inside_elf_header(self):
        files = candidate(changes={PLUGIN: FX.cand_payload[PLUGIN][:30]})
        self.assertRejectedWith(run(files), 'V15')

    def test_program_header_extends_past_eof(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('phdr_oob',))), 'V15')

    def test_section_header_table_past_eof(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('shdr_oob',))), 'V15')

    def test_section_size_past_eof(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('section_oob',))), 'V15')

    def test_program_header_count_over_limit(self):
        rep = run(_with('rt/nbt_knob', corrupt=('phnum_big',)))
        self.assertRejectedWith(rep, 'V15')
        self.assertTrue(any('program header count' in f.message for f in rep.findings if f.id == 'V15'))

    def test_ehsize_not_52(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('ehsize',))), 'V15')


# ================================================================ V16 plugin export policy
class V16PluginExportTests(ValidatorTestCase):
    def test_plugin_app_info_missing(self):
        rep = run(_with(PLUGIN, defined=(('plugin_entry', 'FUNC', 'GLOBAL', 32),)))
        self.assertRejectedWith(rep, 'V16')

    def test_plugin_app_info_size_24(self):
        rep = run(_with(PLUGIN, defined=(('pluginAppInfo', 'OBJECT', 'GLOBAL', 24), PLUGIN_SYMBOLS[1])))
        self.assertRejectedWith(rep, 'V16')

    def test_plugin_app_info_is_function_not_object(self):
        rep = run(_with(PLUGIN, defined=(('pluginAppInfo', 'FUNC', 'GLOBAL', 20), PLUGIN_SYMBOLS[1])))
        self.assertRejectedWith(rep, 'V16')

    def test_plugin_app_info_local_bind(self):
        rep = run(_with(PLUGIN, defined=(('pluginAppInfo', 'OBJECT', 'LOCAL', 20), PLUGIN_SYMBOLS[1])))
        self.assertRejectedWith(rep, 'V16')

    def test_new_export_is_warning_that_rejects_production(self):
        defined = PLUGIN_SYMBOLS + (('foo_bar', 'FUNC', 'GLOBAL', 8),)
        files = candidate(changes={PLUGIN: _plugin_bytes(defined=defined)})
        rep = run(files, prov=prov_for(files))
        self.assertWarnedWith(rep, 'V16')
        self.assertNotIn('V16', fail_ids(rep))
        self.assertEqual(rep.verdict, vp.REJECTED, details(rep))

    def test_local_symbol_is_not_an_export(self):
        defined = PLUGIN_SYMBOLS + (('hidden_helper', 'FUNC', 'LOCAL', 8),)
        files = candidate(changes={PLUGIN: _plugin_bytes(defined=defined)})
        rep = run(files, prov=prov_for(files))
        self.assertNotIn('V16', fail_ids(rep))
        self.assertFalse(any('hidden_helper' in f.message for f in rep.findings if f.id == 'V16'))


NEW_IMPORT = '_ZN3bmw9NewThing4callEv'


def _new_import_candidate():
    return candidate(changes={PLUGIN: _plugin_bytes(undefined=PLUGIN_IMPORTS + (NEW_IMPORT,))})


def _ack(**overrides):
    # Default match is 16 characters, the minimum accepted by the module (ACK_MATCH_MIN).
    entry = {'id': 'V17', 'path': PLUGIN, 'match_kind': 'substring', 'match': 'new undefined dy',
             'reason': 'synthetic acknowledgement for a unit test'}
    entry.update(overrides)
    return entry


# ================================================================ V17 imports (WARN, D3)
class V17ImportTests(ValidatorTestCase):
    def test_new_import_is_warning_and_rejects_production(self):
        files = _new_import_candidate()
        rep = run(files, prov=prov_for(files))
        self.assertWarnedWith(rep, 'V17')
        self.assertEqual(fail_ids(rep), set(), details(rep))
        self.assertEqual(rep.verdict, vp.REJECTED)

    def test_acknowledged_new_import_is_accepted(self):
        files = _new_import_candidate()
        acks = [_ack(), _ack(match='new BMW ABI symb')]
        policy = dict(FX.policy, acknowledged_warnings=acks)
        rep = run(files, policy=policy, prov=prov_for(files))
        self.assertEqual(rep.verdict, vp.ACCEPTED, details(rep))
        infos = [f for f in rep.findings if f.id == 'V17' and f.level == 'INFO']
        self.assertTrue(infos)
        self.assertTrue(all(f.message.startswith('acknowledged:') for f in infos))


# ================================================================ V18 compiler .comment
class V18CommentTests(ValidatorTestCase):
    def test_wrong_comment_fails_production(self):
        rep = run(_with('rt/nbt_knob', comment=('GCC: (GNU) 4.5.0',)))
        self.assertRejectedWith(rep, 'V18')

    def test_missing_comment_fails_production(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', comment=())), 'V18')

    def test_wrong_comment_is_warning_in_compile_check(self):
        rep = run(_with('rt/nbt_knob', comment=('GCC: (GNU) 4.5.0',)), mode='compile-check')
        self.assertWarnedWith(rep, 'V18')
        self.assertEqual(rep.exit_code, 1)


# ================================================================ V19 size ratio (WARN)
class V19SizeRatioTests(ValidatorTestCase):
    def test_oversized_changed_plugin_is_warning(self):
        files = candidate(changes={PLUGIN: _plugin_bytes(text=b'\x90' * 4096)})
        rep = run(files, prov=prov_for(files))
        self.assertWarnedWith(rep, 'V19')
        self.assertEqual(fail_ids(rep), set(), details(rep))
        self.assertEqual(rep.verdict, vp.REJECTED)


# ================================================================ V20 directory safety
class V20DirectoryTests(ValidatorTestCase):
    def test_symlink_inside_candidate_directory(self):
        root = FX.new_dir()
        write_tree(os.path.join(root, 'payload'), FX.cand_files)
        link = os.path.join(root, 'payload', 'rt', 'link')
        try:
            os.symlink(FX.release_dir, link)
        except (OSError, NotImplementedError) as exc:
            self.skipTest('symbolic links unavailable here (%s)' % type(exc).__name__)
        candidate_obj = vp.load_candidate(os.path.join(root, 'payload'))
        rep = vp.validate(FX.base, FX.policy, candidate_obj, FX.prov, 'production', release_dir=FX.release_dir, release_zip=FX.zip_path)
        self.assertRejectedWith(rep, 'V20')

    def test_case_folded_names_in_candidate_directory(self):
        root = FX.new_dir()
        write_tree(os.path.join(root, 'payload'), FX.cand_files)
        write_bytes(os.path.join(root, 'payload', 'rt', 'NBT_KNOB'), b'other bytes')
        listing = os.listdir(os.path.join(root, 'payload', 'rt'))
        if 'NBT_KNOB' not in listing or 'nbt_knob' not in listing:
            self.skipTest('file system is case-insensitive; cannot create both names')
        candidate_obj = vp.load_candidate(os.path.join(root, 'payload'))
        rep = vp.validate(FX.base, FX.policy, candidate_obj, FX.prov, 'production', release_dir=FX.release_dir, release_zip=FX.zip_path)
        self.assertRejectedWith(rep, 'V20')

    def test_case_folded_manifest_sources(self):
        def edit(manifest):
            clone = dict(manifest_entry(manifest, 'rt/nbt_knob'))
            clone['source'] = 'RT/NBT_KNOB'
            manifest['files'].append(clone)
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V24')


# ================================================================ V21 policy consistency and acknowledgements
class V21PolicyTests(ValidatorTestCase):
    def test_unknown_policy_key(self):
        self.assertRejectedWith(run(FX.cand_files, policy=dict(FX.policy, surprise_key=True)), 'V21')

    def test_allowed_changed_entry_not_in_baseline(self):
        policy = dict(FX.policy, allowed_changed=list(CHANGED) + ['rt/unknown'])
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_require_changed_differs_from_allowed(self):
        self.assertRejectedWith(run(FX.cand_files, policy=dict(FX.policy, require_changed=[PLUGIN])), 'V21')

    def test_extra_needed_not_empty(self):
        policy = dict(FX.policy, extra_needed={'rt/nbt_knob': ['libAppFramework.A.so']})
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_version_pattern_not_anchored(self):
        policy = dict(FX.policy, version_pattern=r'2026\.11\.28-sleep\.[0-9a-f]{7}')
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_version_must_differ_flag_false(self):
        self.assertRejectedWith(run(FX.cand_files, policy=dict(FX.policy, version_must_differ_from_baseline=False)),
                                'V21')

    def test_plugin_app_info_size_19(self):
        expected = dict(FX.policy['plugin_app_info'], size=19)
        self.assertRejectedWith(run(FX.cand_files, policy=dict(FX.policy, plugin_app_info=expected)), 'V21')

    def test_authorized_hmi_hash_overlaps_stub_list(self):
        policy = dict(FX.policy, authorized_hmi_sha256={'libAppFramework.A.so': [STUB_SHA],
                                                        'libCoreFramework.A.so': [HMI_C_SHA]})
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_production_compiler_policy_not_fail(self):
        policy = dict(FX.policy, compiler_comment_policy={'production': 'warn', 'compile-check': 'warn'})
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_invalid_stub_name_regex(self):
        policy = dict(FX.policy, stub_name_denylist=['(unclosed'])
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_warnings_fail_production_false_is_rejected(self):
        policy = dict(FX.policy, warnings_fail_production=False)
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_missing_policy_key_is_input_error(self):
        policy = dict(FX.policy)
        del policy['size_ratio']
        with self.assertRaises(vp.InputError):
            run(FX.cand_files, policy=policy)

    def test_production_is_strict_even_when_strict_argument_is_false(self):
        files = _new_import_candidate()
        rep = run(files, prov=prov_for(files), strict=False)
        self.assertTrue(rep.strict)
        self.assertEqual(rep.verdict, vp.REJECTED)
        self.assertWarnedWith(rep, 'V17')

    def test_compile_check_warning_fails_only_with_strict_or_policy(self):
        files = _new_import_candidate()
        policy = dict(FX.policy, warnings_fail_production=False)
        lenient = run(files, mode='compile-check', policy=policy, prov=prov_for(files), strict=False)
        self.assertEqual(lenient.exit_code, 0, details(lenient))
        strict = run(files, mode='compile-check', policy=policy, prov=prov_for(files), strict=True)
        self.assertEqual(strict.exit_code, 1, details(strict))

    def test_acknowledgement_outside_allowed_changed(self):
        policy = dict(FX.policy, acknowledged_warnings=[_ack(path='rt/nbt_hwvideo')])
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_acknowledgement_with_unknown_key(self):
        policy = dict(FX.policy, acknowledged_warnings=[dict(_ack(), severity='INFO')])
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_acknowledgement_bad_regex(self):
        policy = dict(FX.policy, acknowledged_warnings=[_ack(match_kind='regex', match='(')])
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_acknowledgement_empty_reason(self):
        policy = dict(FX.policy, acknowledged_warnings=[_ack(reason='   ')])
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_acknowledgement_malformed_id(self):
        policy = dict(FX.policy, acknowledged_warnings=[_ack(id='V1')])
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V21')

    def test_acknowledgement_cannot_suppress_a_fail(self):
        files = candidate(drop=(PLUGIN,))
        policy = dict(FX.policy, acknowledged_warnings=[_ack(id='V02', path=PLUGIN,
                                                             match='libNbtAndroidAuto.so is missing')])
        rep = run(files, policy=policy)
        self.assertRejectedWith(rep, 'V02')

    def test_acknowledgement_matching_nothing_is_info(self):
        policy = dict(FX.policy, acknowledged_warnings=[_ack(match='matches nothing!')])
        rep = run(FX.cand_files, policy=policy)
        self.assertEqual(rep.verdict, vp.ACCEPTED, details(rep))
        self.assertTrue(any(f.id == 'V21' and f.level == 'INFO' for f in rep.findings))


def _prov(**changes):
    prov = copy.deepcopy(FX.prov)
    for key, value in changes.items():
        prov[key] = value
    return prov


# ================================================================ V22 provenance record
class V22ProvenanceTests(ValidatorTestCase):
    def test_missing_provenance_rejected_in_production(self):
        rep = run(FX.cand_files, prov=None)
        self.assertRejectedWith(rep, 'V22')
        self.assertIn('V23', fail_ids(rep))

    def test_open_toolchain_string_rejected(self):
        prov = _prov(toolchain={'qcc_version_output': 'i486-pc-nto-qnx6.5.0 gcc_ntox86 4.4.2',
                                'sdp_version': '6.5.0'})
        self.assertRejectedWith(run(FX.cand_files, prov=prov), 'V22')

    def test_qcc_output_without_4_4_2(self):
        prov = _prov(toolchain={'qcc_version_output': 'gcc_ntox86 version 5.0.0', 'sdp_version': '6.5.0'})
        self.assertRejectedWith(run(FX.cand_files, prov=prov), 'V22')

    def test_tree_not_clean(self):
        prov = _prov(source={'commit': CAND_COMMIT, 'tree_clean': False})
        self.assertRejectedWith(run(FX.cand_files, prov=prov), 'V22')

    def test_empty_build_commands(self):
        self.assertRejectedWith(run(FX.cand_files, prov=_prov(build_commands=[])), 'V22')

    def test_wrong_sdp_version(self):
        prov = _prov(toolchain={'qcc_version_output': 'gcc_ntox86 4.4.2', 'sdp_version': '6.4.0'})
        self.assertRejectedWith(run(FX.cand_files, prov=prov), 'V22')

    def test_provenance_key_missing(self):
        prov = copy.deepcopy(FX.prov)
        del prov['optional']
        self.assertRejectedWith(run(FX.cand_files, prov=prov), 'V22')

    def test_compile_check_kind_rejected_by_v30(self):
        # A kind other than production-build is reported under V30, not V22.
        rep = run(FX.cand_files, prov=_prov(kind='compile-check'))
        self.assertRejectedWith(rep, 'V30')


# ================================================================ V23 HMI authorization and stub hashes
class V23HmiTests(ValidatorTestCase):
    def test_hmi_hash_not_authorized(self):
        hmi = dict(FX.prov['hmi_libraries'], **{'libAppFramework.A.so': sha(b'unauthorized build')})
        self.assertRejectedWith(run(FX.cand_files, prov=_prov(hmi_libraries=hmi)), 'V23')

    def test_hmi_hash_present_in_stub_list(self):
        hmi = dict(FX.prov['hmi_libraries'], **{'libAppFramework.A.so': STUB_SHA})
        rep = run(FX.cand_files, prov=_prov(hmi_libraries=hmi))
        self.assertRejectedWith(rep, 'V23')
        self.assertTrue(any('stub denylist' in f.message for f in rep.findings if f.id == 'V23'))

    def test_empty_authorized_list_fails_v23(self):
        policy = dict(FX.policy, authorized_hmi_sha256={'libAppFramework.A.so': [],
                                                        'libCoreFramework.A.so': []})
        self.assertRejectedWith(run(FX.cand_files, policy=policy), 'V23')

    def test_hmi_record_missing_one_library(self):
        hmi = {'libAppFramework.A.so': HMI_A_SHA}
        self.assertRejectedWith(run(FX.cand_files, prov=_prov(hmi_libraries=hmi)), 'V23')


# ================================================================ V24 manifest mapping and duplicates
class V24MappingTests(ValidatorTestCase):
    def test_target_changed_for_known_source(self):
        def edit(manifest):
            manifest_entry(manifest, 'rt/nbt_knob')['target'] = vp.RT_ROOT + 'renamed'
        rep = run(candidate(manifest_edit=edit))
        self.assertRejectedWith(rep, 'V24')

    def test_duplicate_source(self):
        def edit(manifest):
            manifest['files'].append(dict(manifest_entry(manifest, 'rt/nbt_knob')))
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V24')

    def test_duplicate_target(self):
        def edit(manifest):
            manifest_entry(manifest, 'rt/nbt_cluster')['target'] = manifest_entry(manifest, 'rt/nbt_knob')['target']
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V24')

    def test_baseline_entry_removed_from_manifest(self):
        def edit(manifest):
            manifest['files'] = [item for item in manifest['files'] if item['source'] != 'rt/notes.txt']
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V24')


# ================================================================ V25 duplicate JSON keys
class V25DuplicateKeyTests(ValidatorTestCase):
    def test_duplicate_key_in_manifest(self):
        files = candidate()
        files['manifest.json'] = b'{"version": "2026.11.28-sleep.abcdef1", "version": "x", "files": []}'
        self.assertRejectedWith(run(files), 'V25')

    def test_duplicate_key_in_provenance_file_via_main(self):
        path = write_bytes(os.path.join(FX.new_dir(), 'prov.json'), b'{"schema": 1, "schema": 1}')
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path, '--provenance', path]
        code, out, _err = run_main(argv)
        self.assertEqual(code, 1)
        self.assertIn('V25', out)

    def test_duplicate_key_in_policy_file_is_input_error(self):
        path = write_bytes(os.path.join(FX.new_dir(), 'policy.json'), b'{"schema": 1, "schema": 1}')
        argv = ['--baseline', FX.base_path, '--policy', path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path]
        code, _out, err = run_main(argv)
        self.assertEqual(code, 2)
        self.assertIn('duplicate', err)

    def test_duplicate_key_in_baseline_file_is_input_error(self):
        path = write_bytes(os.path.join(FX.new_dir(), 'baseline.json'), b'{"schema": 1, "schema": 1}')
        argv = ['--baseline', path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path]
        self.assertEqual(run_main(argv)[0], 2)

    def test_load_json_strict_reports_v25(self):
        with self.assertRaises(vp.DuplicateKeyError) as ctx:
            vp.load_json_strict(b'{"a": 1, "a": 2}')
        self.assertEqual(ctx.exception.check_id, 'V25')


# ================================================================ V34 JSON validity
class V34JsonTests(ValidatorTestCase):
    def test_nan_and_infinity_rejected(self):
        for raw in (b'{"a": NaN}', b'{"a": Infinity}', b'{"a": -Infinity}'):
            with self.subTest(raw=raw):
                with self.assertRaises(vp.JsonInputError):
                    vp.load_json_strict(raw)

    def test_bom_rejected(self):
        with self.assertRaises(vp.JsonInputError):
            vp.load_json_strict(b'\xef\xbb\xbf{}')

    def test_invalid_utf8_rejected(self):
        with self.assertRaises(vp.JsonInputError):
            vp.load_json_strict(b'{"a": "\xff"}')

    def test_syntax_error_rejected(self):
        with self.assertRaises(vp.JsonInputError):
            vp.load_json_strict(b'{')

    def test_deep_nesting_rejected(self):
        with self.assertRaises(vp.JsonInputError):
            vp.load_json_strict(b'[' * 100000 + b']' * 100000)

    def test_json_error_inside_candidate_manifest_is_v34(self):
        files = candidate()
        files['manifest.json'] = b'{"version": '
        self.assertRejectedWith(run(files), 'V34')


# ================================================================ V26 RPATH / RUNPATH
class V26RpathTests(ValidatorTestCase):
    def test_rpath_on_program(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', rpath='/opt/synthetic')), 'V26')

    def test_runpath_on_plugin(self):
        self.assertRejectedWith(run(_with(PLUGIN, runpath='$ORIGIN')), 'V26')


# ================================================================ V27 header, section and loader consistency
class V27ConsistencyTests(ValidatorTestCase):
    def test_interp_section_offset_differs_from_pt_interp(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('interp_shdr',))), 'V27')

    def test_dynamic_section_differs_from_pt_dynamic(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('dynamic_shdr',))), 'V27')

    def test_dynstr_section_size_differs_from_dt_strsz(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('dynstr_shdr',))), 'V27')

    def test_hash_nchain_differs_from_dynsym_count(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', hash_nchain=2)), 'V27')

    def test_entry_point_outside_executable_load(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('entry_outside',))), 'V27')

    def test_section_headers_absent(self):
        self.assertRejectedWith(run(_with('rt/nbt_knob', corrupt=('no_sections',))), 'V27')


# ================================================================ V35 loader view unresolvable (parser level)
class V35LoaderTests(unittest.TestCase):
    def test_dt_strtab_outside_pt_load(self):
        info = vp.parse_elf(make_program(corrupt=('strtab_outside',)))
        self.assertFalse(info.loader_ok)
        self.assertIn('V35', [check for check, _msg in info.errors])

    def test_dt_hash_missing(self):
        info = vp.parse_elf(make_program(corrupt=('no_hash',)))
        self.assertIn('V35', [check for check, _msg in info.errors])

    def test_dynamic_table_over_limit(self):
        info = vp.parse_elf(make_program(extra_dyn=4100))
        self.assertIn('V35', [check for check, _msg in info.errors])
        self.assertTrue(any('dynamic table exceeds' in msg for _c, msg in info.errors))

    def test_symbol_count_over_limit(self):
        info = vp.parse_elf(make_program(hash_nchain=70000))
        self.assertIn('V35', [check for check, _msg in info.errors])

    def test_string_of_512_bytes_is_allowed(self):
        info = vp.parse_elf(make_program(needed=('a' * 512,)))
        self.assertEqual(info.errors, [])
        self.assertEqual(info.needed, ['a' * 512])

    def test_string_of_513_bytes_is_rejected(self):
        info = vp.parse_elf(make_program(needed=('a' * 513,)))
        self.assertIn('V35', [check for check, _msg in info.errors])


# ================================================================ V28 provenance binding
class V28ProvenanceBindingTests(ValidatorTestCase):
    def test_commit_prefix_differs_from_version_suffix(self):
        prov = _prov(source={'commit': 'fedcba9' + '0' * 33, 'tree_clean': True})
        self.assertRejectedWith(run(FX.cand_files, prov=prov), 'V28')

    def test_release_baseline_zip_hash_differs(self):
        prov = _prov(release_baseline={'tag': 'v' + BASE_VERSION, 'commit': RELEASE_COMMIT,
                                       'zip_sha256': '0' * 64})
        self.assertRejectedWith(run(FX.cand_files, prov=prov), 'V28')

    def test_recorded_output_hash_differs_from_candidate(self):
        outputs = copy.deepcopy(FX.prov['outputs'])
        outputs[PLUGIN]['sha256'] = '0' * 64
        self.assertRejectedWith(run(FX.cand_files, prov=_prov(outputs=outputs)), 'V28')

    def test_provenance_version_differs_from_manifest(self):
        self.assertRejectedWith(run(FX.cand_files, prov=_prov(version='2026.11.28-sleep.abcdef2')), 'V28')


def zip_validate(blob, prefix=None):
    """Write a ZIP blob into a fresh directory, load it through load_candidate and validate in production."""
    path = write_bytes(os.path.join(FX.new_dir(), 'candidate.zip'), blob)
    candidate_obj = vp.load_candidate(path, prefix)
    return vp.validate(FX.base, FX.policy, candidate_obj, FX.prov, 'production', release_dir=FX.release_dir,
                       release_zip=FX.zip_path)


def _hostile(*members):
    return list(members) + zip_members(FX.cand_files)


# ================================================================ V29 ZIP safety
class V29ZipSafetyTests(ValidatorTestCase):
    def test_absolute_member_name(self):
        self.assertRejectedWith(zip_validate(make_zip(_hostile(('/etc/synthetic', b'x', None)))), 'V29')

    def test_parent_directory_component(self):
        self.assertRejectedWith(zip_validate(make_zip(_hostile(('../escape', b'x', None)))), 'V29')

    def test_backslash_separator(self):
        blob = make_zip(_hostile(('rt\\evil', b'x', None)))
        if 'rt\\evil' not in [info.filename for info in zipfile.ZipFile(io.BytesIO(blob)).infolist()]:
            self.skipTest('zipfile normalises backslashes on this platform')
        self.assertRejectedWith(zip_validate(blob), 'V29')

    def test_drive_letter_member_name(self):
        self.assertRejectedWith(zip_validate(make_zip(_hostile(('C:/evil', b'x', None)))), 'V29')

    def test_symbolic_link_member(self):
        self.assertRejectedWith(zip_validate(make_zip(_hostile(('rt/link', b'/etc/passwd', 0o120777 << 16)))),
                                'V29')

    def test_duplicate_member_name(self):
        name = PAYLOAD_PREFIX + 'manifest.json'
        self.assertRejectedWith(zip_validate(make_zip(_hostile((name, b'{}', None)))), 'V29')

    def test_encrypted_member_flag(self):
        self.assertRejectedWith(zip_validate(encrypt_flag(make_zip(zip_members(FX.cand_files)))), 'V29')

    def test_case_folded_duplicate_member(self):
        self.assertRejectedWith(zip_validate(make_zip(_hostile((PAYLOAD_PREFIX + 'RT/NBT_KNOB', b'x', None)))),
                                'V29')

    def test_directory_member_carrying_data(self):
        self.assertRejectedWith(zip_validate(make_zip(_hostile((PAYLOAD_PREFIX + 'rt/', b'data', None)))), 'V29')

    def test_two_payload_roots_need_zip_prefix(self):
        blob = make_zip(zip_members(FX.cand_files) + [('other/manifest.json', b'{}', None)])
        self.assertRejectedWith(zip_validate(blob), 'V29')

    def test_zip_prefix_without_manifest(self):
        path = write_bytes(os.path.join(FX.new_dir(), 'candidate.zip'), make_zip(zip_members(FX.cand_files)))
        with self.assertRaises(vp.InputError):
            vp.load_candidate(path, 'no-such-root')
        rep = vp.validate(FX.base, FX.policy, vp.load_candidate(path, 'no-such-root/'), FX.prov, 'production',
                          release_dir=FX.release_dir, release_zip=FX.zip_path)
        self.assertRejectedWith(rep, 'V29')

    def test_crc_failure_on_stored_member(self):
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, 'w', zipfile.ZIP_STORED) as archive:
            archive.writestr(PAYLOAD_PREFIX + 'manifest.json', FX.cand_files['manifest.json'])
            archive.writestr(PAYLOAD_PREFIX + 'rt/notes.txt', b'synthetic data file')
        blob = bytearray(buffer.getvalue())
        index = blob.find(b'synthetic data file')
        blob[index] ^= 0xff
        self.assertRejectedWith(zip_validate(bytes(blob)), 'V29')

    def test_zip_members_are_never_extracted(self):
        work = FX.new_dir()
        path = write_bytes(os.path.join(work, 'candidate.zip'),
                           make_zip(_hostile(('../escape', b'x', None), ('/etc/synthetic', b'y', None))))
        before = snapshot(work)
        candidate_obj = vp.load_candidate(path)
        vp.validate(FX.base, FX.policy, candidate_obj, FX.prov, 'production', release_dir=FX.release_dir, release_zip=FX.zip_path)
        self.assertEqual(snapshot(work), before)


# ================================================================ V33 resource limits
class V33LimitTests(ValidatorTestCase):
    def test_zip_with_too_many_members(self):
        filler = [(PAYLOAD_PREFIX + 'filler%03d.txt' % index, b'x', None) for index in range(257)]
        self.assertRejectedWith(zip_validate(make_zip(filler + zip_members(FX.cand_files))), 'V33')

    def test_zip_compression_ratio_bomb(self):
        bomb = [(PAYLOAD_PREFIX + 'rt/bomb.bin', b'\x00' * (2 << 20), None)]
        self.assertRejectedWith(zip_validate(make_zip(_hostile(*bomb))), 'V33')

    def test_zip_member_over_size_limit(self):
        with mock.patch.object(vp, 'MAX_FILE_BYTES', 4096):
            blob = make_zip(_hostile((PAYLOAD_PREFIX + 'rt/big.bin', b'y' * 8192, None)))
            self.assertRejectedWith(zip_validate(blob), 'V33')

    def test_directory_file_over_size_limit(self):
        files = candidate(extra={'rt/oversized.bin': b'z' * 2000})
        path = write_tree(os.path.join(FX.new_dir(), 'payload'), files)
        with mock.patch.object(vp, 'MAX_FILE_BYTES', 1000):
            candidate_obj = vp.load_candidate(path)
        self.assertRejectedWith(vp.validate(FX.base, FX.policy, candidate_obj, FX.prov, 'production',
                                            release_dir=FX.release_dir, release_zip=FX.zip_path), 'V33')

    def test_manifest_with_too_many_entries(self):
        def edit(manifest):
            manifest['files'] = [manifest_entry(manifest, 'rt/nbt_knob')] * 201
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V33')

    def test_json_node_limit_on_manifest_is_reported_as_v34(self):
        # The JSON node limit is reported under V34 (JsonInputError), not V33.
        files = candidate()
        files['manifest.json'] = b'[' + b','.join([b'0'] * 200001) + b']'
        self.assertRejectedWith(run(files), 'V34')

    def test_json_byte_limit(self):
        with self.assertRaises(vp.JsonInputError):
            vp.load_json_strict(b' ' * (vp.MAX_JSON_BYTES + 1))

    def test_oversized_baseline_file_is_input_error(self):
        path = write_bytes(os.path.join(FX.new_dir(), 'huge.json'), b' ' * (vp.MAX_JSON_BYTES + 1))
        argv = ['--baseline', path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path]
        self.assertEqual(run_main(argv)[0], 2)


# ================================================================ V30 mode separation
class V30ModeTests(ValidatorTestCase):
    def test_compile_check_provenance_rejected_in_production(self):
        self.assertRejectedWith(run(FX.cand_files, prov=_prov(kind='compile-check')), 'V30')

    def test_production_verdict_is_never_report_text(self):
        rep = run(FX.cand_files)
        self.assertNotEqual(rep.verdict, vp.REPORT_VERDICT)
        self.assertFalse(rep.to_dict()['not_an_acceptance'])

    def test_report_document_is_marked_as_not_an_acceptance(self):
        rep = run(FX.cand_files, mode='report', policy=None)
        self.assertTrue(rep.to_dict()['not_an_acceptance'])
        self.assertEqual(rep.exit_code, 0)


# ================================================================ V31 baseline versus release directory
class V31ReleaseBindingTests(ValidatorTestCase):
    def test_tampered_release_file_is_rejected(self):
        tampered = dict(FX.release_all)
        tampered['rt/nbt_hwvideo'] = FX.release_all['rt/nbt_hwvideo'] + b'\x00'
        tampered_dir = write_tree(os.path.join(FX.new_dir(), 'payload'), tampered)
        rep = run(FX.cand_files, release_dir=tampered_dir)
        self.assertRejectedWith(rep, 'V31')

    def test_release_manifest_metadata_mismatch(self):
        base = copy.deepcopy(FX.base)
        base['release']['manifest_sha256'] = '0' * 64
        self.assertRejectedWith(run(FX.cand_files, base=base), 'V31')

    def test_tampered_baseline_json_is_rejected(self):
        base = copy.deepcopy(FX.base)
        base['files']['rt/nbt_hwvideo']['sha256'] = '0' * 64
        self.assertRejectedWith(run(FX.cand_files, base=base), 'V31')

    def test_production_without_release_dir_fails_v31(self):
        self.assertRejectedWith(run(FX.cand_files, release_dir=None), 'V31')

    def test_production_without_release_dir_is_usage_error(self):
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', FX.cand_dir]
        code, _out, err = run_main(argv)
        self.assertEqual(code, 2)
        self.assertIn('--release-dir', err)

    def test_committed_style_baseline_verifies_against_release(self):
        results = vp.verify_baseline_against_release(FX.base, FX.release_dir)
        self.assertEqual([r for r in results if r[1] == 'FAIL'], [])
        self.assertTrue(any(r[1] == 'INFO' for r in results))

    def test_verify_baseline_mismatch_exit_1(self):
        tampered = dict(FX.release_all)
        tampered['rt/cert.pem'] = b'-changed-' + FX.release_all['rt/cert.pem'][8:]
        tampered_dir = write_tree(os.path.join(FX.new_dir(), 'payload'), tampered)
        code, out, _err = run_main(['--verify-baseline', tampered_dir, '--baseline', FX.base_path])
        self.assertEqual(code, 1)
        self.assertIn('BASELINE MISMATCH', out)


# ================================================================ V32 required change present
class V32RequiredChangeTests(ValidatorTestCase):
    def test_required_file_identical_to_release(self):
        for name in CHANGED:
            with self.subTest(name=name):
                files = candidate(changes={name: FX.release_payload[name]})
                self.assertRejectedWith(run(files), 'V32')


# ================================================================ command line, emit and verify
class CommandLineTests(unittest.TestCase):
    def test_missing_policy_in_production_is_usage_error(self):
        argv = ['--baseline', FX.base_path, '--candidate', FX.cand_dir, '--release-dir', FX.release_dir,
                '--release-zip', FX.zip_path]
        self.assertEqual(run_main(argv)[0], 2)

    def test_nonexistent_candidate_is_usage_error(self):
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path,
                '--candidate', os.path.join(FX.root, 'no-such-candidate'), '--release-dir', FX.release_dir,
                '--release-zip', FX.zip_path]
        code, _out, err = run_main(argv)
        self.assertEqual(code, 2)
        self.assertIn('does not exist', err)

    def test_corrupt_baseline_is_usage_error(self):
        path = write_bytes(os.path.join(FX.new_dir(), 'bad.json'), b'{"schema": ')
        argv = ['--baseline', path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path]
        self.assertEqual(run_main(argv)[0], 2)

    def test_internal_error_returns_3_without_traceback(self):
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path]
        with mock.patch.object(vp, 'validate', side_effect=RuntimeError('synthetic failure')):
            code, _out, err = run_main(argv)
        self.assertEqual(code, 3)
        self.assertIn('internal error', err)
        self.assertNotIn('Traceback', err)

    def test_json_report_is_written_and_marks_acceptance(self):
        out_json = os.path.join(FX.new_dir(), 'report.json')
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path,
                '--provenance', FX.prov_path, '--json', out_json]
        self.assertEqual(run_main(argv)[0], 0)
        with open(out_json, 'rb') as handle:
            document = json.loads(handle.read().decode('utf-8'))
        self.assertEqual(document['verdict'], vp.ACCEPTED)
        self.assertFalse(document['not_an_acceptance'])

    def test_compile_check_structural_failure_exit_1(self):
        files = candidate(changes={'rt/nbt_knob': _program_bytes('rt/nbt_knob', comment=('GCC: (GNU) 4.5.0',))})
        path = write_tree(os.path.join(FX.new_dir(), 'payload'), files)
        argv = ['--mode', 'compile-check', '--baseline', FX.base_path, '--policy', FX.policy_path,
                '--candidate', path]
        self.assertEqual(run_main(argv)[0], 1)

    def test_report_mode_with_unreadable_candidate_is_usage_error(self):
        argv = ['--mode', 'report', '--baseline', FX.base_path,
                '--candidate', os.path.join(FX.root, 'no-such-candidate')]
        self.assertEqual(run_main(argv)[0], 2)

    def test_emit_then_verify_round_trip(self):
        out_path = os.path.join(FX.new_dir(), 'emitted.json')
        meta = FX.meta
        argv = ['--emit-baseline', FX.release_dir, '--out', out_path, '--tag', meta['tag'],
                '--commit', meta['commit'], '--zip-name', meta['zip_name'], '--zip-size', str(meta['zip_size']),
                '--zip-sha256', meta['zip_sha256'], '--sums-sha256', meta['sha256sums_sha256'],
                '--manifest-sha256', meta['manifest_sha256'], '--manifest-size', str(meta['manifest_size']),
                '--release-zip', FX.zip_path, '--sums-file', FX.sums_path]
        code, out, _err = run_main(argv)
        self.assertEqual(code, 0, out)
        with open(out_path, 'rb') as handle:
            self.assertEqual(json.loads(handle.read().decode('utf-8')), FX.base)
        code, out, _err = run_main(['--verify-baseline', FX.release_dir, '--baseline', out_path])
        self.assertEqual(code, 0)
        self.assertIn('BASELINE VERIFIED', out)

    def test_emit_refuses_tampered_release(self):
        tampered = dict(FX.release_all)
        tampered['rt/notes.txt'] = b'tampered\n'
        tampered_dir = write_tree(os.path.join(FX.new_dir(), 'payload'), tampered)
        meta = FX.meta
        out_path = os.path.join(FX.new_dir(), 'x.json')
        argv = ['--emit-baseline', tampered_dir, '--out', out_path,
                '--tag', meta['tag'], '--commit', meta['commit'], '--zip-name', meta['zip_name'],
                '--zip-size', str(meta['zip_size']), '--zip-sha256', meta['zip_sha256'],
                '--sums-sha256', meta['sha256sums_sha256'], '--manifest-sha256', meta['manifest_sha256'],
                '--manifest-size', str(meta['manifest_size']),
                '--release-zip', FX.zip_path, '--sums-file', FX.sums_path]
        code, out, _err = run_main(argv)
        self.assertEqual(code, 1)
        self.assertIn('EMIT REFUSED', out)
        self.assertFalse(os.path.exists(out_path))

    def test_emit_refuses_cli_values_that_differ_from_files(self):
        meta = FX.meta
        out_path = os.path.join(FX.new_dir(), 'x.json')
        argv = ['--emit-baseline', FX.release_dir, '--out', out_path,
                '--tag', meta['tag'], '--commit', meta['commit'], '--zip-name', meta['zip_name'],
                '--zip-size', str(meta['zip_size'] + 1), '--zip-sha256', meta['zip_sha256'],
                '--sums-sha256', meta['sha256sums_sha256'], '--manifest-sha256', meta['manifest_sha256'],
                '--manifest-size', str(meta['manifest_size']),
                '--release-zip', FX.zip_path, '--sums-file', FX.sums_path]
        code, out, _err = run_main(argv)
        self.assertEqual(code, 1)
        self.assertIn('EMIT REFUSED: supplied values differ from the files', out)
        self.assertFalse(os.path.exists(out_path))

    def test_emit_requires_release_zip_and_sums_file(self):
        meta = FX.meta
        argv = ['--emit-baseline', FX.release_dir, '--out', os.path.join(FX.new_dir(), 'x.json'),
                '--tag', meta['tag'], '--commit', meta['commit'], '--zip-name', meta['zip_name'],
                '--zip-size', str(meta['zip_size']), '--zip-sha256', meta['zip_sha256'],
                '--sums-sha256', meta['sha256sums_sha256'], '--manifest-sha256', meta['manifest_sha256'],
                '--manifest-size', str(meta['manifest_size'])]
        self.assertEqual(run_main(argv)[0], 2)

    def test_verify_policy_consistent(self):
        code, out, _err = run_main(['--verify-policy', '--policy', FX.policy_path, '--baseline', FX.base_path])
        self.assertEqual(code, 0)
        self.assertIn('POLICY CONSISTENT', out)

    def test_verify_policy_inconsistent(self):
        policy = dict(FX.policy, require_changed=[PLUGIN])
        path = write_bytes(os.path.join(FX.new_dir(), 'policy.json'), json_bytes(policy))
        code, out, _err = run_main(['--verify-policy', '--policy', path, '--baseline', FX.base_path])
        self.assertEqual(code, 1)
        self.assertIn('POLICY REJECTED', out)


# ================================================================ ELF parser (synthetic builder self-checks)
class ElfParserTests(unittest.TestCase):
    def test_program_fields(self):
        info = vp.parse_elf(make_program(needed=('libc.so.3',), undefined=('printf',)))
        self.assertTrue(info.ok, info.errors)
        self.assertEqual(info.e_type_name, 'EXEC')
        self.assertEqual(info.interp, vp.INTERPRETER)
        self.assertEqual(info.needed, ['libc.so.3'])
        self.assertIsNone(info.soname)
        self.assertEqual(info.comment, ['GCC: (GNU) 4.4.2'])
        self.assertTrue(info.has_text)
        summary = vp.elf_summary(info)
        self.assertEqual([item['name'] for item in summary['exports']], ['main'])
        self.assertEqual([item['name'] for item in summary['imports']], ['printf'])

    def test_plugin_fields(self):
        info = vp.parse_elf(_plugin_bytes())
        self.assertTrue(info.ok, info.errors)
        self.assertEqual(info.e_type_name, 'DYN')
        self.assertIsNone(info.interp)
        summary = vp.elf_summary(info)
        self.assertEqual(summary['plugin_app_info'],
                         {'name': 'pluginAppInfo', 'type': 'OBJECT', 'bind': 'GLOBAL', 'size': 20})

    def test_soname_rpath_runpath_are_read(self):
        info = vp.parse_elf(make_program(soname='libsynthetic.so.1', rpath='/synthetic/a', runpath='/synthetic/b'))
        self.assertTrue(info.ok, info.errors)
        self.assertEqual((info.soname, info.rpath, info.runpath),
                         ('libsynthetic.so.1', '/synthetic/a', '/synthetic/b'))

    def test_empty_and_garbage_inputs_never_raise(self):
        for data in (b'', b'\x7fELF', b'\x7fELF' + b'\x00' * 100, b'hello world'):
            with self.subTest(data=data):
                info = vp.parse_elf(data)
                self.assertFalse(info.ok)
                self.assertTrue(info.errors)


def _mutate(rng, data):
    buf = bytearray(data)
    choice = rng.randrange(3)
    if choice == 0:
        return bytes(buf[:rng.randrange(len(buf))])
    if choice == 1:
        for _ in range(rng.randint(1, 8)):
            buf[rng.randrange(len(buf))] = rng.randrange(256)
        return bytes(buf)
    offset = rng.randrange(len(buf) - 3)
    value = rng.choice((0, 1, 0x7fffffff, 0xffffffff, rng.randrange(1 << 32)))
    buf[offset:offset + 4] = struct.pack('<I', value)
    return bytes(buf)


# ================================================================ parser robustness (seeded fuzzing)
class ParserRobustnessTests(ValidatorTestCase):
    def test_truncations_and_byte_flips_never_raise(self):
        rng = random.Random(20261204)
        seeds = [make_program(needed=('libc.so.3',), undefined=('printf',)),
                 make_plugin(needed=PLUGIN_NEEDED, undefined=PLUGIN_IMPORTS)]
        for iteration in range(300):
            data = _mutate(rng, seeds[iteration % 2])
            info = vp.parse_elf(data)
            for check_id, message in info.errors:
                self.assertIn(check_id, vp.CHECK_TITLES, 'iteration %d' % iteration)
                self.assertIsInstance(message, str)
            if info.loader_ok:
                vp.elf_summary(info)

    def test_candidate_mutations_never_escape_validate(self):
        rng = random.Random(7)
        original = FX.cand_files['rt/nbt_knob']
        for iteration in range(40):
            files = candidate(changes={'rt/nbt_knob': _mutate(rng, original)})
            rep = run(files)
            self.assertIn(rep.verdict, (vp.ACCEPTED, vp.REJECTED), 'iteration %d' % iteration)


# ================================================================ output hygiene
class OutputHygieneTests(ValidatorTestCase):
    def test_pem_bytes_never_appear_in_text_or_json(self):
        marker = b'SYNTHETIC-PEM-MARKER-7f3a9c'
        files = candidate(changes={'rt/cert.pem': marker + b'\n' + FX.release_payload['rt/cert.pem']})
        rep = run(files)
        text = vp.format_text(rep)
        document = json.dumps(rep.to_dict(), sort_keys=True)
        for needle in (marker.decode('ascii'), marker.hex()):
            self.assertNotIn(needle, text)
            self.assertNotIn(needle, document)

    def test_pem_bytes_never_appear_in_cli_output_or_json_file(self):
        marker = b'SYNTHETIC-PEM-MARKER-7f3a9c'
        files = candidate(changes={'rt/cert.pem': marker + b'\n' + FX.release_payload['rt/cert.pem']})
        path = write_tree(os.path.join(FX.new_dir(), 'payload'), files)
        out_json = os.path.join(FX.new_dir(), 'report.json')
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', path,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path,
                '--provenance', FX.prov_path, '--json', out_json]
        code, out, err = run_main(argv)
        self.assertEqual(code, 1)
        with open(out_json, 'rb') as handle:
            written = handle.read().decode('utf-8')
        self.assertNotIn(marker.decode('ascii'), out + err + written)

    def test_every_mode_states_the_disclaimer(self):
        reports = [run(FX.cand_files), run(FX.cand_files, mode='compile-check'),
                   run(FX.cand_files, mode='report', policy=None)]
        for rep in reports:
            self.assertIn(DISCLAIMER_TEXT, vp.format_text(rep))
            self.assertIn(DISCLAIMER_TEXT, rep.to_dict()['disclaimer'])

    def test_disclaimer_also_present_when_candidate_is_unreadable(self):
        rep = zip_validate(b'not a zip archive')
        self.assertIn(DISCLAIMER_TEXT, vp.format_text(rep))


# ================================================================ baseline schema (InputError)
class BaselineSchemaTests(unittest.TestCase):
    def test_missing_top_level_key(self):
        broken = dict(FX.base)
        del broken['release']
        with self.assertRaises(vp.InputError):
            vp.check_baseline_schema(broken)

    def test_wrong_schema_number(self):
        broken = dict(FX.base, schema=2)
        with self.assertRaises(vp.InputError):
            vp.check_baseline_schema(broken)

    def test_release_commit_not_hex(self):
        broken = copy.deepcopy(FX.base)
        broken['release']['commit'] = 'XYZ'
        with self.assertRaises(vp.InputError):
            vp.check_baseline_schema(broken)

    def test_unknown_entry_kind(self):
        broken = copy.deepcopy(FX.base)
        broken['files']['rt/notes.txt']['kind'] = 'stub'
        with self.assertRaises(vp.InputError):
            vp.check_baseline_schema(broken)


# ================================================================ process isolation
class IsolationTests(unittest.TestCase):
    @unittest.skipUnless(sys.flags.isolated, 'run with python -I to exercise the isolated interpreter')
    def test_script_directory_is_not_on_sys_path(self):
        wanted = os.path.normcase(os.path.abspath(HERE))
        entries = [os.path.normcase(os.path.abspath(entry or os.curdir)) for entry in sys.path]
        self.assertNotIn(wanted, entries)


# ================================================================ release ZIP verification (V31, --release-zip)
class ReleaseZipTests(unittest.TestCase):
    def test_matching_zip_passes_with_release_dir(self):
        results = vp.verify_release_zip(FX.zip_path, FX.meta, FX.release_dir)
        self.assertEqual([r for r in results if r[1] == 'FAIL'], [], results)
        self.assertTrue(any(r[1] == 'INFO' for r in results))

    def test_matching_zip_through_main_is_verified(self):
        argv = ['--verify-baseline', FX.release_dir, '--baseline', FX.base_path, '--release-zip', FX.zip_path]
        code, out, _err = run_main(argv)
        self.assertEqual(code, 0, out)
        self.assertIn('BASELINE VERIFIED', out)

    def test_zip_size_mismatch_is_v31_fail(self):
        meta = dict(FX.meta, zip_size=FX.meta['zip_size'] + 1)
        results = vp.verify_release_zip(FX.zip_path, meta, FX.release_dir)
        fails = [r for r in results if r[1] == 'FAIL']
        self.assertTrue(fails)
        self.assertEqual(fails[0][0], 'V31')

    def test_zip_size_mismatch_without_release_dir_is_v31_fail(self):
        meta = dict(FX.meta, zip_size=FX.meta['zip_size'] + 1)
        results = vp.verify_release_zip(FX.zip_path, meta, None)
        self.assertTrue(any(r[0] == 'V31' and r[1] == 'FAIL' for r in results))

    def test_zip_sha256_mismatch_through_main_exits_1(self):
        base = copy.deepcopy(FX.base)
        base['release']['zip_sha256'] = '0' * 64
        path = write_bytes(os.path.join(FX.new_dir(), 'baseline.json'), json_bytes(base))
        argv = ['--verify-baseline', FX.release_dir, '--baseline', path, '--release-zip', FX.zip_path]
        code, out, _err = run_main(argv)
        self.assertEqual(code, 1)
        self.assertIn('BASELINE MISMATCH', out)
        self.assertIn('V31', out)

    def test_zip_member_differs_from_release_directory(self):
        tampered = dict(FX.release_all)
        tampered['rt/notes.txt'] = b'tampered after zip was built\n'
        tampered_dir = write_tree(os.path.join(FX.new_dir(), 'payload'), tampered)
        results = vp.verify_release_zip(FX.zip_path, FX.meta, tampered_dir)
        fails = [r for r in results if r[1] == 'FAIL']
        self.assertTrue(any(r[3] == 'rt/notes.txt' for r in fails), results)

    def test_missing_zip_is_input_error(self):
        with self.assertRaises(vp.InputError):
            vp.verify_release_zip(os.path.join(FX.root, 'no-such.zip'), FX.meta, None)

    def test_missing_release_zip_through_main_exits_2_without_traceback(self):
        argv = ['--verify-baseline', FX.release_dir, '--baseline', FX.base_path,
                '--release-zip', os.path.join(FX.root, 'no-such.zip')]
        code, out, err = run_main(argv)
        self.assertEqual(code, 2, out + err)
        self.assertNotIn('Traceback', out + err)

    def test_missing_provenance_through_main_exits_2_without_traceback(self):
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path,
                '--provenance', os.path.join(FX.root, 'no-such-prov.json')]
        code, out, err = run_main(argv)
        self.assertEqual(code, 2, out + err)
        self.assertNotIn('Traceback', out + err)

    def test_unwritable_json_path_exits_2(self):
        # A directory cannot be opened for writing, so --json must be refused as an input error.
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path,
                '--provenance', FX.prov_path, '--json', FX.new_dir()]
        code, out, err = run_main(argv)
        self.assertEqual(code, 2, out + err)
        self.assertNotIn('Traceback', out + err)


# ================================================================ additional ELF, ZIP, race, CLI and anchor checks
def _symbols_with(base, name, bind=None, shndx=None):
    """Return base symbols with the named symbol rebound to another bind or section index."""
    out = []
    for item in base:
        if item[0] == name:
            item = (item[0], item[1], bind or item[2], item[3], shndx)
        out.append(item)
    return tuple(out)


def _first_with_key(obj, key):
    if isinstance(obj, dict):
        if key in obj:
            return obj
        children = obj.values()
    elif isinstance(obj, list):
        children = obj
    else:
        return None
    for child in children:
        found = _first_with_key(child, key)
        if found is not None:
            return found
    return None


def _candidate_infolist_patched(error):
    """Make ZipFile.infolist raise only for the candidate archive written by zip_validate ('candidate.zip').

    The release ZIP is still read normally by verify_release_zip, so the patch must not be process-wide.
    """
    real_infolist = zipfile.ZipFile.infolist

    def scoped(archive):
        if os.path.basename(str(archive.filename)) == 'candidate.zip':
            raise error
        return real_infolist(archive)

    return mock.patch.object(zipfile.ZipFile, 'infolist', autospec=True, side_effect=scoped)


def _validate_loaded(payload, prov=None):
    return vp.validate(FX.base, FX.policy, payload, FX.prov if prov is None else prov, 'production',
                       release_dir=FX.release_dir, release_zip=FX.zip_path)


class ExtraChecksTests(ValidatorTestCase):
    # ---- ELF identity and loader view
    def test_extra_compiler_comment_identity_is_v18(self):
        comments = ('GCC: (GNU) 4.4.2', 'GCC: (GNU) 4.5.0')
        files = candidate(changes={'rt/nbt_knob': _program_bytes('rt/nbt_knob', comment=comments)})
        self.assertRejectedWith(run(files), 'V18')

    def test_overlapping_pt_load_segments_are_v15_and_v27(self):
        # The extra segment overlaps the main load in virtual and file ranges; it is aligned so the
        # alignment check passes and the overlap checks are reached.
        files = candidate(changes={PLUGIN: _plugin_bytes(extra_loads=((0x10, 0x10, 5),))})
        rep = run(files, prov=prov_for(files))
        self.assertIn('V27', fail_ids(rep), details(rep))
        self.assertIn('V15', fail_ids(rep), details(rep))
        self.assertNotIn('alignment', details(rep))

    def test_duplicate_singleton_dynamic_tags_are_v27(self):
        # DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ and DT_SYMENT are always present; repeating them is a duplicate.
        for tag in (4, 5, 6, 10, 11):
            with self.subTest(tag=tag):
                rep = run(candidate(changes={PLUGIN: _plugin_bytes(extra_tags=((tag, 0),))}))
                self.assertIn('V27', fail_ids(rep), details(rep))

    def test_duplicate_dt_soname_is_v27(self):
        rep = run(candidate(changes={PLUGIN: _plugin_bytes(soname='libx.so', extra_tags=((14, 0),))}))
        self.assertIn('V27', fail_ids(rep), details(rep))

    def test_forbidden_dynamic_tags_are_v27(self):
        for tag in sorted(vp.DYN_FORBIDDEN):
            with self.subTest(tag=hex(tag)):
                rep = run(candidate(changes={PLUGIN: _plugin_bytes(extra_tags=((tag, 0),))}))
                self.assertIn('V27', fail_ids(rep), details(rep))

    def test_duplicate_main_in_program_is_v14(self):
        symbols = PROGRAM_SYMBOLS + (('main', 'FUNC', 'GLOBAL', 16),)
        files = candidate(changes={'rt/nbt_knob': _program_bytes('rt/nbt_knob', defined=symbols)})
        self.assertRejectedWith(run(files), 'V14')

    def test_duplicate_plugin_app_info_is_v16(self):
        symbols = PLUGIN_SYMBOLS + (('pluginAppInfo', 'OBJECT', 'GLOBAL', 20),)
        self.assertRejectedWith(run(candidate(changes={PLUGIN: _plugin_bytes(defined=symbols)})), 'V16')

    def test_local_bound_main_is_v14(self):
        symbols = _symbols_with(PROGRAM_SYMBOLS, 'main', bind='LOCAL')
        self.assertRejectedWith(run(candidate(changes={'rt/nbt_knob': _program_bytes('rt/nbt_knob',
                                                                                    defined=symbols)})), 'V14')

    def test_main_in_shn_abs_is_v14(self):
        symbols = _symbols_with(PROGRAM_SYMBOLS, 'main', shndx=0xfff1)
        self.assertRejectedWith(run(candidate(changes={'rt/nbt_knob': _program_bytes('rt/nbt_knob',
                                                                                    defined=symbols)})), 'V14')

    def test_plugin_functions_only_in_shn_abs_is_v14(self):
        symbols = tuple((s[0], s[1], s[2], s[3], 0xfff1) if s[1] == 'FUNC' else s for s in PLUGIN_SYMBOLS)
        self.assertRejectedWith(run(candidate(changes={PLUGIN: _plugin_bytes(defined=symbols)})), 'V14')

    # ---- race, ZIP ordering and resource limits
    def test_size_change_during_read_is_v20(self):
        real_fstat = os.fstat

        def grown(fd):
            st = real_fstat(fd)
            return os.stat_result((st.st_mode, st.st_ino, st.st_dev, st.st_nlink, st.st_uid, st.st_gid,
                                   st.st_size + 1, int(st.st_atime), int(st.st_mtime), int(st.st_ctime)))

        with mock.patch.object(os, 'fstat', side_effect=grown):
            payload = vp.load_candidate(FX.cand_dir, None)
        self.assertRejectedWith(_validate_loaded(payload), 'V20')

    def test_forged_entry_count_is_v33_before_zip_member_table_is_read(self):
        blob = bytearray(make_zip(zip_members(FX.cand_files)))
        eocd = blob.rfind(b'PK\x05\x06')
        forged = vp.MAX_ZIP_ENTRIES + 1
        struct.pack_into('<HH', blob, eocd + 8, forged, forged)
        with _candidate_infolist_patched(AssertionError('candidate member table must not be read')):
            rep = zip_validate(bytes(blob))
        self.assertRejectedWith(rep, 'V33')

    def test_memory_error_in_member_table_is_v33(self):
        blob = make_zip(zip_members(FX.cand_files))
        with _candidate_infolist_patched(MemoryError()):
            rep = zip_validate(blob)
        self.assertRejectedWith(rep, 'V33')

    def test_bad_crc_member_outside_payload_root_is_v29(self):
        # Valid candidate members plus one stored member outside the payload root with a corrupted byte.
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, 'w') as archive:
            for name, data, _attr in zip_members(FX.cand_files):
                archive.writestr(name, data, compress_type=zipfile.ZIP_DEFLATED)
            archive.writestr('other/crc.bin', b'ABCDEFGHIJKLMNOP', compress_type=zipfile.ZIP_STORED)
        blob = bytearray(buffer.getvalue())
        blob[blob.find(b'ABCDEFGHIJKLMNOP')] ^= 0xff
        rep = zip_validate(bytes(blob), PAYLOAD_PREFIX)
        self.assertIn('V29', fail_ids(rep), details(rep))
        self.assertIn('CRC', details(rep))

    def test_non_finite_size_ratio_is_input_error(self):
        for value in (float('inf'), float('nan')):
            with self.subTest(value=value):
                policy = dict(FX.policy, size_ratio=dict(FX.policy['size_ratio'], max=value))
                with self.assertRaises(vp.InputError):
                    run(FX.cand_files, policy=policy)

    # ---- inputs, CLI and reports
    def test_malformed_baseline_export_entry_is_exit_2_without_traceback(self):
        base = copy.deepcopy(FX.base)
        _first_with_key(base, 'exports')['exports'] = ['not-an-object']
        path = write_bytes(os.path.join(FX.new_dir(), 'baseline.json'), json_bytes(base))
        argv = ['--baseline', path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path]
        code, out, err = run_main(argv)
        self.assertEqual(code, 2, out + err)
        self.assertNotIn('Traceback', out + err)

    def test_report_with_tampered_release_is_exit_1_and_never_accepted(self):
        tampered = dict(FX.release_all)
        tampered['rt/notes.txt'] = b'tampered\n'
        tampered_dir = write_tree(os.path.join(FX.new_dir(), 'payload'), tampered)
        out_json = os.path.join(FX.new_dir(), 'report.json')
        argv = ['--mode', 'report', '--baseline', FX.base_path, '--candidate', FX.cand_dir,
                '--release-dir', tampered_dir, '--json', out_json]
        code, _out, _err = run_main(argv)
        self.assertEqual(code, 1)
        with open(out_json, 'rb') as handle:
            document = json.loads(handle.read().decode('utf-8'))
        self.assertNotEqual(document['verdict'], vp.ACCEPTED)

    def test_mode_with_trailing_newline_is_v01(self):
        def edit(manifest):
            manifest_entry(manifest, PLUGIN)['mode'] = '700\n'
        self.assertRejectedWith(run(candidate(manifest_edit=edit)), 'V01')

    def test_control_character_in_name_is_escaped_in_text_report(self):
        rep = run(candidate(extra={'rt/evil\x85.bin': b'x'}))
        text = vp.format_text(rep)
        self.assertIn('\\x85', text)
        self.assertNotIn('\x85', text)

    def test_provenance_record_sha256_is_printed_by_cli(self):
        argv = ['--baseline', FX.base_path, '--policy', FX.policy_path, '--candidate', FX.cand_dir,
                '--release-dir', FX.release_dir, '--release-zip', FX.zip_path, '--provenance', FX.prov_path]
        _code, out, _err = run_main(argv)
        self.assertIn('Provenance record sha256: ' + sha(json_bytes(FX.prov)), out)

    @unittest.skipUnless(sys.platform == 'win32', 'junctions are Windows reparse points')
    def test_junction_in_candidate_is_v20(self):
        try:
            import _winapi
        except ImportError:
            self.skipTest('_winapi is unavailable')
        if not hasattr(_winapi, 'CreateJunction'):
            self.skipTest('_winapi.CreateJunction is unavailable')
        root = FX.new_dir()
        target = os.path.join(root, 'target')
        write_bytes(os.path.join(target, 'data.bin'), b'x')
        payload = write_tree(os.path.join(root, 'payload'), FX.cand_files)
        junction = os.path.join(payload, 'linked')
        try:
            _winapi.CreateJunction(target, junction)
        except OSError as exc:
            self.skipTest('junction cannot be created here (%s)' % type(exc).__name__)
        self.assertRejectedWith(_validate_loaded(vp.load_candidate(payload, None)), 'V20')

    # ---- trust anchor
    def test_real_pinned_anchor_rejects_synthetic_release(self):
        with mock.patch.object(vp, 'PINNED_RELEASE', REAL_PINNED):
            rep = run(FX.cand_files)
        self.assertRejectedWith(rep, 'V31')
        self.assertIn('pinned official release anchor', details(rep))


# ================================================================ real baseline (optional, local release copy)
REAL_AVAILABLE = (os.path.isdir(REAL_PAYLOAD) and os.path.isfile(REAL_BASELINE)
                  and os.path.isfile(REAL_POLICY))


@unittest.skipUnless(REAL_AVAILABLE, 'local release copy under .local/ is absent')
class RealBaselineTests(ValidatorTestCase):
    def test_committed_baseline_matches_release_payload(self):
        with open(REAL_BASELINE, 'rb') as handle:
            base = vp.load_json_strict(handle.read())
        vp.check_baseline_schema(base)
        failures = [r for r in vp.verify_baseline_against_release(base, REAL_PAYLOAD) if r[1] == 'FAIL']
        self.assertEqual(failures, [])

    def test_real_payload_as_candidate_is_rejected(self):
        with open(REAL_BASELINE, 'rb') as handle:
            base = vp.load_json_strict(handle.read())
        with open(REAL_POLICY, 'rb') as handle:
            policy = vp.load_json_strict(handle.read())
        rep = vp.validate(base, policy, vp.load_candidate(REAL_PAYLOAD), None, 'production',
                          release_dir=REAL_PAYLOAD)
        self.assertEqual(rep.verdict, vp.REJECTED)
        for check_id in ('V06', 'V22', 'V23', 'V32'):
            self.assertIn(check_id, fail_ids(rep), details(rep))


if __name__ == '__main__':
    unittest.main()

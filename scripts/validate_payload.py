#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
"""Offline payload validator for the NBT Android Auto experimental payload.

Run with the isolated interpreter flag so nothing in the script directory or the
working directory can shadow the standard library:

    python -I scripts/validate_payload.py --baseline B --policy P --candidate C --release-dir R --release-zip Z [--provenance V]
    python -I scripts/validate_payload.py --mode report --baseline B --candidate C [--release-dir R]
    python -I scripts/validate_payload.py --mode compile-check --baseline B --policy P --candidate C
    python -I scripts/validate_payload.py --verify-baseline R --baseline B [--release-zip Z]
    python -I scripts/validate_payload.py --emit-baseline R --out B --release-zip Z --sums-file F --tag T --commit C
           --zip-name N [--zip-size S --zip-sha256 H --sums-sha256 H --manifest-sha256 H --manifest-size S]
           (the CLI values are checked against the files; the files decide)
    python -I scripts/validate_payload.py --verify-policy --policy P --baseline B

Modes (strictly separated):
  production     default. Verdict ACCEPTED or REJECTED. Always strict (every WARN fails unless acknowledged).
                 Needs --baseline, --policy, --candidate, --release-dir and --release-zip (D1); the baseline
                 release block must equal PINNED_RELEASE (V31). Missing provenance is a FAIL (V22). Exit 0 accepted,
                 1 rejected.
  report         informational SAME / SAME-STRIPPED / DIFFERENT per file. Never prints ACCEPTED.
                 Exit 0 when no FAIL finding exists, 1 when any FAIL exists, 2 when the candidate is unsafe or unreadable.
  compile-check  structural checks only. Verdict always "COMPILE-CHECK ONLY - NOT ACCEPTABLE FOR
                 PRODUCTION". Exit 0 structural pass, 1 structural FAIL.

Exit codes: 0 ok, 1 rejected/FAIL, 2 usage or input error, 3 internal error (--debug prints the traceback).

Safety: candidates are never extracted, executed, imported or handed to a subprocess. ZIP members
are read in memory with size, ratio and count limits. Directory inputs never follow links.
ELF parsing is pure Python (struct) with bounds checks on every offset, size and count.

Public API used by tests (stable): Finding, Report, Payload, ElfInfo, InputError, JsonInputError,
DuplicateKeyError, load_json_strict, parse_elf, elf_summary, load_candidate, check_baseline_schema,
build_baseline, verify_baseline_against_release, validate, main.
  - parse_elf(data) never raises for malformed input: it returns ElfInfo with .errors (list of
    (check_id, message)), .ok and .loader_ok.
  - validate(baseline, policy, candidate, provenance, mode, release_dir=None, strict=None, release_zip=None,
             provenance_sha256=None) -> Report
    Test seam: the module-level PINNED_RELEASE dict may be replaced through this Python API only (no CLI or env).
    strict: production is ALWAYS strict (every WARN fails unless acknowledged); the argument is ignored there.
    compile-check uses strict or policy warnings_fail_production; report never fails.
    Report.findings is a list of Finding(id, level, message, path); Report.verdict holds the verdict.

Check IDs are listed in CHECK_TITLES (V01-V36). Decisions D1-D9 and the check table are documented
in docs/OFFLINE-PAYLOAD-VALIDATOR.md.
Every report states that passing checks do not prove vehicle compatibility.
"""

import argparse
import hashlib
import json
import math
import os
import posixpath
import re
import stat
import struct
import sys
import traceback
import zipfile
import zlib

TOOL_VERSION = '1.0.0'
JSON_SCHEMA = 1
MODES = ('production', 'report', 'compile-check')
EXIT_OK, EXIT_FAIL, EXIT_USAGE, EXIT_INTERNAL = 0, 1, 2, 3

ACCEPTED = 'ACCEPTED'
REJECTED = 'REJECTED'
REPORT_VERDICT = 'REPORT ONLY - NOT AN ACCEPTANCE'
COMPILE_CHECK_VERDICT = 'COMPILE-CHECK ONLY - NOT ACCEPTABLE FOR PRODUCTION'
DISCLAIMER = ('PASSING CHECKS DO NOT PROVE VEHICLE COMPATIBILITY. ELF, .comment and provenance checks are '
              'consistency checks only. This tool does not run, compile or test anything on a head unit.')

# ---------------------------------------------------------------- limits
MAX_JSON_BYTES = 2 * 1024 * 1024
MAX_JSON_NODES = 200000
MAX_FILES = 200
MAX_FILE_BYTES = 32 * 1024 * 1024
MAX_TOTAL_BYTES = 128 * 1024 * 1024
MAX_ZIP_FILE_BYTES = 64 * 1024 * 1024
MAX_ZIP_ENTRIES = 256
MAX_ZIP_RATIO = 100
MAX_ZIP_RATIO_MIN_BYTES = 1024 * 1024
MAX_DIR_ENTRIES = 512
MAX_DIR_DEPTH = 8
MAX_PATH_CHARS = 512
MAX_COMPONENT_CHARS = 255
MAX_ELF_PHDRS = 64
MAX_ELF_SHDRS = 256
MAX_ELF_SYMS = 65536
MAX_ELF_DYN = 4096
MAX_ELF_STRING = 512
MAX_ELF_STRTAB = 1 << 20
MAX_INTERP = 256
MAX_COMMENT_BYTES = 4096
MAX_DISPLAY = 200
MAX_TOOL_OUTPUT = 4000
MAX_COMMANDS = 200
MAX_ACKNOWLEDGEMENTS = 64
ACK_MATCH_CHARS = 200
ACK_KEYS = frozenset(['id', 'path', 'match_kind', 'match', 'reason'])
ACK_ID_RE = re.compile(r'V[0-9]{2}')
MAX_COMMAND_CHARS = 2000
MAX_PATTERN_CHARS = 200
MAX_OPTIONAL_ITEMS = 64

# ---------------------------------------------------------------- release constants
RT_ROOT = '/var/opt/hmi/data/rw/NbtAndroidAutoRT/'
PLUGIN_ROOT = '/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/'
PLUGIN_SOURCE = 'plugin/libNbtAndroidAuto.so'
INTERPRETER = '/usr/lib/ldqnx.so.2'
PROTECTED_SOURCES = ('rt/nbt_hwvideo',)
HMI_LIBRARIES = ('libAppFramework.A.so', 'libCoreFramework.A.so')
PLUGIN_APP_INFO_EXPECTED = {'name': 'pluginAppInfo', 'type': 'OBJECT', 'bind': 'GLOBAL', 'size': 20}
GLOBAL_NEEDED = ('libAppFramework.A.so', 'libCoreFramework.A.so', 'libc.so.3', 'libcpp-ne.so.4',
                 'libcpp.so.4', 'libm.so.2', 'libsocket.so.3', 'libusbdi.so.2')
NEEDED_FORBIDDEN_RE = re.compile(r'^(libc\.so\.6|ld-linux|ld-musl|libstdc\+\+|libgcc_s|/)', re.I)
MODE_RE = re.compile(r'[0-7]{3,4}')
HEX64_RE = re.compile(r'[0-9a-f]{64}')
HEX40_RE = re.compile(r'[0-9a-f]{40}')

# ---------------------------------------------------------------- trust anchor and hard-coded release rules
# Official release v2026.11.28. Production compares the baseline release block with this anchor (V31).
# TEST SEAM: tests may replace this module-level dict through the Python API (vp.PINNED_RELEASE = {...}).
# There is deliberately no CLI flag or environment variable that changes it.
PINNED_RELEASE = {
    'tag': 'v2026.11.28',
    'commit': '6c06f9e320107a43d0cafb19fa23b89ce36d6959',
    'zip_name': 'NBT-AndroidAuto-Python-2026.11.28.zip',
    'zip_size': 1927007,
    'zip_sha256': 'a44a39c486a8a833d8889adbc2ea5556b29883738198966b5c6b8e425e594f6f',
    'sha256sums_sha256': 'f8cde8a4e29df34b0b01dafbb6dd22cfec5bd49813e38ac6d21fc728e97f9f48',
    'manifest_sha256': '4b7d48cb39b60baee2fe9cd2855f80c2873508e8a09bc74cfc68f15d7566cad7',
    'manifest_size': 6926,
}
# D4: the only changed files in a production candidate (allowed_changed and require_changed must equal this).
PRODUCTION_CHANGED = frozenset(['plugin/libNbtAndroidAuto.so', 'rt/nbt_knob', 'rt/nbt_cluster'])
# D7: version name is 2026.11.28-sleep.<7 lowercase hex>, checked in code (V06) and required of the policy (V21).
VERSION_PATTERN = r'2026\.11\.28-sleep\.[0-9a-f]{7}'
VERSION_RE = re.compile(VERSION_PATTERN)
POLICY_VERSION_PATTERN = '^' + VERSION_PATTERN + '$'
ACK_MATCH_MIN = 16
ACK_KINDS = ('substring', 'regex', 'message')
# Dynamic tags: names for display; forbidden tags are rejected; singleton tags may appear only once.
DYN_TAG_NAMES = {0x6ffffefa: 'DT_CONFIG', 0x6ffffefb: 'DT_DEPAUDIT', 0x6ffffffc: 'DT_AUDIT',
                 0x7ffffffd: 'DT_AUXILIARY', 0x7fffffff: 'DT_FILTER', 4: 'DT_HASH', 5: 'DT_STRTAB',
                 6: 'DT_SYMTAB', 10: 'DT_STRSZ', 11: 'DT_SYMENT', 14: 'DT_SONAME', 15: 'DT_RPATH',
                 29: 'DT_RUNPATH'}
DYN_FORBIDDEN = frozenset([0x6ffffefa, 0x6ffffefb, 0x6ffffffc, 0x7ffffffd, 0x7fffffff])
DYN_SINGLETON = frozenset([4, 5, 6, 10, 11, 14, 15, 29])
SHN_RESERVED_MIN = 0xff00
PROVENANCE_NOTE = ('PROVENANCE IS A SELF-ATTESTATION: a supplied record is checked for internal consistency only; '
                   'it is not proof of origin or of how the build was produced.')
ELF_MAGIC = b'\x7fELF'
FORBIDDEN_TOOLCHAIN_TOKENS = ('i486-pc-nto-qnx6.5.0', 'compile-check', 'qnx-open', 'open toolchain', 'qnxcheck')
ENTRY_KEYS = frozenset(['source', 'target', 'mode', 'size', 'sha256'])
BASELINE_TOP_KEYS = frozenset(['schema', 'kind', 'version', 'release', 'files'])
BASELINE_RELEASE_KEYS = frozenset(['tag', 'commit', 'zip_name', 'zip_size', 'zip_sha256', 'sha256sums_sha256',
                                   'manifest_sha256', 'manifest_size'])
BASELINE_FILE_KEYS = frozenset(['target', 'mode', 'size', 'sha256', 'kind'])
BASELINE_KINDS = ('elf-program', 'elf-plugin', 'pem', 'data')
ELF_BLOCK_KEYS = frozenset(['class', 'data', 'machine', 'osabi', 'e_type', 'interp', 'needed', 'soname', 'rpath',
                            'runpath', 'exports', 'imports', 'comment', 'has_text', 'plugin_app_info', 'dyn_tags'])
POLICY_KEYS = frozenset(['schema', 'name', 'baseline_version', 'allowed_changed', 'require_changed',
                         'allowed_new_files', 'version_pattern', 'version_must_differ_from_baseline', 'extra_needed',
                         'stub_name_denylist', 'stub_sha256', 'compiler_comment_policy', 'expected_comment',
                         'plugin_app_info', 'size_ratio', 'authorized_hmi_sha256', 'warnings_fail_production',
                         'acknowledged_warnings', 'notes'])
POLICY_REQUIRED_KEYS = POLICY_KEYS - frozenset(['notes'])
PROVENANCE_KEYS = frozenset(['schema', 'kind', 'version', 'source', 'release_baseline', 'toolchain',
                             'build_commands', 'hmi_libraries', 'outputs', 'optional'])

# ELF constants
ET_NAMES = {0: 'NONE', 1: 'REL', 2: 'EXEC', 3: 'DYN', 4: 'CORE'}
BIND_NAMES = {0: 'LOCAL', 1: 'GLOBAL', 2: 'WEAK'}
SYM_TYPE_NAMES = {0: 'NOTYPE', 1: 'OBJECT', 2: 'FUNC', 3: 'SECTION', 4: 'FILE', 5: 'COMMON', 6: 'TLS'}
PT_LOAD, PT_DYNAMIC, PT_INTERP = 1, 2, 3
PF_X = 1
SHT_STRTAB, SHT_PROGBITS, SHT_NOBITS, SHT_DYNSYM, SHT_DYNAMIC = 3, 1, 8, 11, 6
SHF_ALLOC = 2
SHN_UNDEF = 0
DT_NULL, DT_NEEDED, DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT = 0, 1, 4, 5, 6, 10, 11
DT_SONAME, DT_RPATH, DT_RUNPATH = 14, 15, 29

CHECK_TITLES = {
    'V01': 'manifest schema', 'V02': 'missing file', 'V03': 'unexpected file',
    'V04': 'unexpected change', 'V05': 'manifest size/sha256 vs file bytes', 'V06': 'version string',
    'V07': 'file modes vs baseline', 'V08': 'PEM identity (size/sha256 only)', 'V09': 'ELF identity',
    'V10': 'ELF e_type', 'V11': 'ELF interpreter', 'V12': 'runtime dependencies (DT_NEEDED, SONAME)',
    'V13': 'stock or stub packaging', 'V14': 'stub/structure (.text, main, FUNC)',
    'V15': 'header bounds and sanity', 'V16': 'plugin export policy', 'V17': 'imports vs baseline',
    'V18': 'compiler .comment', 'V19': 'changed file size ratio', 'V20': 'directory safety',
    'V21': 'policy consistency', 'V22': 'provenance record', 'V23': 'HMI authorization and stub hashes',
    'V24': 'manifest source/target mapping and duplicates', 'V25': 'duplicate JSON keys',
    'V26': 'RPATH/RUNPATH', 'V27': 'ELF header/section/loader consistency', 'V28': 'provenance binding',
    'V29': 'ZIP safety', 'V30': 'mode separation', 'V31': 'baseline vs release directory',
    'V32': 'required change present', 'V33': 'resource limits', 'V34': 'JSON validity',
    'V35': 'loader view unresolvable', 'V36': 'report classification (informational)',
}


# ================================================================ errors and findings
class InputError(Exception):
    """Bad usage or unusable input. Exit code 2."""


class JsonInputError(InputError):
    check_id = 'V34'


class DuplicateKeyError(JsonInputError):
    check_id = 'V25'


class ElfFormatError(Exception):
    def __init__(self, check_id, message):
        Exception.__init__(self, message)
        self.check_id = check_id


class BaselineBuildError(Exception):
    def __init__(self, findings):
        Exception.__init__(self, 'release directory does not match the manifest')
        self.findings = findings


class Finding(object):
    """One result line. level is FAIL, WARN or INFO. INFO lines record passing evidence."""

    def __init__(self, check_id, level, message, path=None):
        if level not in ('FAIL', 'WARN', 'INFO'):
            raise ValueError('bad level')
        self.id = check_id
        self.level = level
        self.message = _clean(message)
        self.path = None if path is None else _clean(path)

    def to_dict(self):
        record = {'id': self.id, 'severity': self.level, 'message': self.message}
        if self.path is not None:
            record['path'] = self.path
        return record


class Report(object):
    def __init__(self, mode):
        self.mode = mode
        self.findings = []
        self.checks = []
        self.files = []
        self.facts = {}
        self.verdict = None
        self.exit_code = None
        self.structural_ok = None
        self.strict = False
        self.candidate = ''
        self.baseline_version = ''
        self.policy_name = None
        self.unanalyzable = False
        self.acknowledgements = []

    def ran(self, check_id):
        if check_id not in self.checks:
            self.checks.append(check_id)

    def add(self, check_id, level, message, path=None):
        self.ran(check_id)
        self.findings.append(Finding(check_id, level, message, path))

    def fail(self, check_id, message, path=None):
        self.add(check_id, 'FAIL', message, path)

    def warn(self, check_id, message, path=None):
        self.add(check_id, 'WARN', message, path)

    def info(self, check_id, message, path=None):
        self.add(check_id, 'INFO', message, path)

    def count(self, level):
        return sum(1 for finding in self.findings if finding.level == level)

    def check_status(self, check_id):
        levels = set(finding.level for finding in self.findings if finding.id == check_id)
        if 'FAIL' in levels:
            return 'FAIL'
        if 'WARN' in levels:
            return 'WARN'
        return 'PASS'

    def to_dict(self):
        return {
            'tool': 'validate_payload',
            'tool_version': TOOL_VERSION,
            'schema': JSON_SCHEMA,
            'mode': self.mode,
            'verdict': self.verdict,
            'exit_code': self.exit_code,
            'strict': self.strict,
            'structural_ok': self.structural_ok,
            'not_an_acceptance': self.mode != 'production',
            'candidate': self.candidate,
            'baseline_version': self.baseline_version,
            'policy': self.policy_name,
            'counts': {'FAIL': self.count('FAIL'), 'WARN': self.count('WARN'), 'INFO': self.count('INFO')},
            'checks': [{'id': cid, 'status': self.check_status(cid), 'title': CHECK_TITLES.get(cid, '')}
                       for cid in sorted(self.checks)],
            'findings': [finding.to_dict() for finding in self.findings],
            'files': self.files,
            'facts': self.facts,
            'disclaimer': DISCLAIMER,
        }


class Payload(object):
    """A loaded candidate. files maps payload-relative POSIX names to bytes (manifest.json included)."""

    def __init__(self, label, kind, files, findings, ignored=0, prefix=''):
        self.label = label
        self.kind = kind
        self.files = files
        self.findings = findings   # tuples (check_id, level, message, path)
        self.ignored = ignored
        self.prefix = prefix

    @property
    def fatal(self):
        return any(item[1] == 'FAIL' for item in self.findings)


# ================================================================ helpers
def safe(value, limit=MAX_DISPLAY):
    """Render arbitrary bytes or text as printable ASCII, truncated to limit characters."""
    if isinstance(value, (bytes, bytearray)):
        text = bytes(value).decode('latin-1')
    else:
        text = str(value)
    out = []
    for char in text:
        code = ord(char)
        if 32 <= code < 127 and char != '\\':
            out.append(char)
        elif code < 256:
            out.append('\\x%02x' % code)
        else:
            out.append('\\u%04x' % code)
    rendered = ''.join(out)
    if len(rendered) > limit:
        rendered = rendered[:limit] + '...(+%d chars)' % (len(rendered) - limit)
    return rendered


def _clean(text):
    """Escape non-printable characters for report text. Backslashes are kept; safe() is not applied twice."""
    out = []
    for char in str(text):
        code = ord(char)
        if 32 <= code < 127:
            out.append(char)
        elif code < 256:
            out.append('\\x%02x' % code)
        else:
            out.append('\\u%04x' % code)
    return ''.join(out)


def sha256_hex(data):
    return hashlib.sha256(data).hexdigest()


def _is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def _is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def _is_reparse(st):
    return bool(getattr(st, 'st_file_attributes', 0) & 0x400)


def _path_problem(name):
    """Return a reason string when a payload-relative name is unsafe, else None."""
    if not isinstance(name, str) or name == '':
        return 'empty name'
    if len(name) > MAX_PATH_CHARS:
        return 'longer than %d characters' % MAX_PATH_CHARS
    if '\\' in name:
        return 'backslash separator'
    if '\x00' in name or any(ord(char) < 32 or ord(char) == 127 for char in name):
        return 'control character'
    if name.startswith('/'):
        return 'absolute path'
    if re.match(r'^[A-Za-z]:', name) or ':' in name:
        return 'colon (drive letter or NTFS stream)'
    body = name[:-1] if name.endswith('/') else name
    if body == '':
        return 'empty name'
    for part in body.split('/'):
        if part == '':
            return 'empty path component'
        if part == '..':
            return 'parent-directory component'
        if part == '.':
            return 'current-directory component'
        if len(part) > MAX_COMPONENT_CHARS:
            return 'component longer than %d characters' % MAX_COMPONENT_CHARS
    return None


def _target_ok(target):
    for root in (RT_ROOT, PLUGIN_ROOT):
        if target.startswith(root):
            rest = target[len(root):]
            return bool(rest) and _path_problem(rest) is None and '/' not in rest
    return False


def _casefold_duplicates(names):
    seen = {}
    dups = []
    for name in sorted(names):
        key = name.casefold()
        if key in seen and seen[key] != name:
            dups.append((seen[key], name))
        else:
            seen.setdefault(key, name)
    return dups


def _input_error(role, path, exc):
    """Convert an OSError on a user-supplied path into an InputError (exit 2). Only the path as given is echoed."""
    if isinstance(exc, FileNotFoundError):
        reason = 'does not exist'
    elif isinstance(exc, PermissionError):
        reason = 'permission denied'
    elif isinstance(exc, IsADirectoryError):
        reason = 'is a directory'
    elif isinstance(exc, NotADirectoryError):
        reason = 'has a non-directory component'
    else:
        reason = 'cannot be read (%s)' % type(exc).__name__
    return InputError('%s %s: %s' % (role, reason, path))


def read_bounded(path, limit, role='input file'):
    """Read a regular file without following links, refusing anything larger than limit.

    Missing, unreadable or wrong-kind paths raise InputError (CLI exit 2), never OSError.
    """
    try:
        st = os.lstat(path)
    except OSError as exc:
        raise _input_error(role, path, exc)
    if stat.S_ISLNK(st.st_mode) or _is_reparse(st):
        raise InputError('%s is a symbolic link or reparse point; refused: %s' % (role, path))
    if not stat.S_ISREG(st.st_mode):
        raise InputError('%s is not a regular file: %s' % (role, path))
    if st.st_size > limit:
        raise InputError('%s exceeds %d bytes: %s' % (role, limit, path))
    try:
        with open(path, 'rb') as handle:
            data = handle.read(limit + 1)
    except OSError as exc:
        raise _input_error(role, path, exc)
    if len(data) > limit:
        raise InputError('%s exceeds %d bytes: %s' % (role, limit, path))
    return data


# ================================================================ strict JSON
def _no_duplicate_keys(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise DuplicateKeyError('duplicate JSON key %s' % safe(key, 120))
        result[key] = value
    return result


def _reject_constant(name):
    raise JsonInputError('non-standard JSON constant %s is not allowed' % safe(name, 20))


def _count_json_nodes(root):
    stack = [root]
    count = 0
    while stack:
        node = stack.pop()
        count += 1
        if count > MAX_JSON_NODES:
            raise JsonInputError('JSON document has more than %d values' % MAX_JSON_NODES)
        if isinstance(node, dict):
            stack.extend(node.values())
        elif isinstance(node, list):
            stack.extend(node)


def load_json_strict(data):
    """Parse JSON bytes. Rejects oversize input, BOM, invalid UTF-8, NaN/Infinity and duplicate keys."""
    if not isinstance(data, (bytes, bytearray)):
        raise InputError('load_json_strict expects bytes')
    if len(data) > MAX_JSON_BYTES:
        raise JsonInputError('JSON input is %d bytes; limit is %d' % (len(data), MAX_JSON_BYTES))
    if bytes(data[:3]) == b'\xef\xbb\xbf':
        raise JsonInputError('UTF-8 byte order mark is not allowed')
    try:
        text = bytes(data).decode('utf-8')
    except UnicodeDecodeError:
        raise JsonInputError('JSON input is not valid UTF-8')
    try:
        obj = json.loads(text, object_pairs_hook=_no_duplicate_keys, parse_constant=_reject_constant)
    except (DuplicateKeyError, JsonInputError):
        raise
    except RecursionError:
        raise JsonInputError('JSON nesting is too deep')
    except ValueError as exc:
        raise JsonInputError('JSON syntax error: %s' % safe(exc, 160))
    _count_json_nodes(obj)
    return obj


def _json_bytes(obj):
    return (json.dumps(obj, sort_keys=True, indent=2, ensure_ascii=True) + '\n').encode('ascii')


# ================================================================ ELF parser
class ElfInfo(object):
    """Result of parse_elf. loader_ok means the PT_DYNAMIC/DT_* loader view was fully resolved."""

    def __init__(self, data):
        self.data = data
        self.ok = False
        self.loader_ok = False
        self.errors = []
        self.ei_class = self.ei_data = self.ei_osabi = None
        self.e_type = None
        self.e_type_name = None
        self.machine = None
        self.entry = None
        self.phdrs = []
        self.shdrs = []
        self.has_sections = False
        self.interp = None
        self.needed = []
        self.soname = None
        self.rpath = None
        self.runpath = None
        self.symbols = []
        self.comment = None
        self.has_text = None
        self.text_shdr = None
        self.entry_mapped = None


def parse_elf(data):
    """Parse an ELF32 little-endian x86 file. Never raises for malformed input; see ElfInfo.errors."""
    info = ElfInfo(bytes(data))
    try:
        _parse_header_and_loader(info)
        info.loader_ok = True
    except ElfFormatError as exc:
        info.errors.append((exc.check_id, str(exc)))
    except (struct.error, IndexError, ValueError, OverflowError) as exc:
        info.errors.append(('V15', 'malformed ELF (bounds): %s' % safe(exc, 120)))
    if info.loader_ok:
        try:
            _parse_sections(info)
        except ElfFormatError as exc:
            info.errors.append((exc.check_id, str(exc)))
            info.has_sections = False
            info.shdrs = []
            info.comment = None
            info.has_text = None
        except (struct.error, IndexError, ValueError, OverflowError) as exc:
            info.errors.append(('V15', 'malformed section table (bounds): %s' % safe(exc, 120)))
            info.has_sections = False
            info.comment = None
            info.has_text = None
    info.ok = info.loader_ok and not info.errors
    return info


def _parse_header_and_loader(info):
    data = info.data
    size = len(data)
    if data[:4] != ELF_MAGIC:
        raise ElfFormatError('V09', 'not an ELF file (magic mismatch)')
    if size < 52:
        raise ElfFormatError('V15', 'truncated ELF header (%d bytes)' % size)
    info.ei_class, info.ei_data, ei_version, info.ei_osabi = data[4], data[5], data[6], data[7]
    if info.ei_class == 2:
        raise ElfFormatError('V09', 'ELF64 (EI_CLASS=2) is not allowed; expected ELF32')
    if info.ei_class != 1:
        raise ElfFormatError('V09', 'unsupported EI_CLASS %d; expected ELF32' % info.ei_class)
    if info.ei_data != 1:
        raise ElfFormatError('V09', 'big-endian ELF (EI_DATA=%d) is not allowed' % info.ei_data)
    if ei_version != 1:
        raise ElfFormatError('V09', 'EI_VERSION %d; expected 1' % ei_version)
    if info.ei_osabi != 0:
        raise ElfFormatError('V09', 'EI_OSABI %d; expected 0 (System V)' % info.ei_osabi)
    (e_type, machine, e_version, entry, phoff, shoff, _flags, ehsize, phentsize, phnum, shentsize, shnum,
     shstrndx) = struct.unpack_from('<HHIIIIIHHHHHH', data, 16)
    info.e_type = e_type
    info.e_type_name = ET_NAMES.get(e_type, 'ET_%d' % e_type)
    info.machine = machine
    info.entry = entry
    if machine != 3:
        raise ElfFormatError('V09', 'wrong architecture: e_machine=%d; expected 3 (EM_386)' % machine)
    if e_version != 1:
        raise ElfFormatError('V09', 'e_version %d; expected 1' % e_version)
    if ehsize != 52:
        raise ElfFormatError('V15', 'e_ehsize %d; expected 52' % ehsize)
    info._shdr_fields = (shentsize, shnum, shoff, shstrndx)

    if phnum == 0 or phnum > MAX_ELF_PHDRS:
        raise ElfFormatError('V15', 'program header count %d outside 1..%d' % (phnum, MAX_ELF_PHDRS))
    if phentsize != 32:
        raise ElfFormatError('V15', 'e_phentsize %d; expected 32' % phentsize)
    if phoff + 32 * phnum > size:
        raise ElfFormatError('V15', 'program header table exceeds file size')
    for index in range(phnum):
        (p_type, p_offset, p_vaddr, _p_paddr, p_filesz, p_memsz, p_flags, p_align) = struct.unpack_from(
            '<IIIIIIII', data, phoff + 32 * index)
        if p_offset + p_filesz > size:
            raise ElfFormatError('V15', 'program header %d extends beyond end of file' % index)
        if p_filesz > p_memsz:
            raise ElfFormatError('V15', 'program header %d has p_filesz > p_memsz' % index)
        if p_align > 1:
            if p_align & (p_align - 1):
                raise ElfFormatError('V15', 'program header %d has non power-of-two p_align' % index)
            if (p_vaddr - p_offset) % p_align:
                raise ElfFormatError('V15', 'program header %d violates p_vaddr/p_offset alignment' % index)
        info.phdrs.append({'type': p_type, 'offset': p_offset, 'vaddr': p_vaddr, 'filesz': p_filesz,
                           'memsz': p_memsz, 'flags': p_flags, 'align': p_align})

    loads = [p for p in info.phdrs if p['type'] == PT_LOAD]
    if not loads:
        raise ElfFormatError('V35', 'no PT_LOAD segment')
    ranged = sorted([p for p in loads if p['filesz'] > 0], key=lambda p: p['offset'])
    for first, second in zip(ranged, ranged[1:]):
        if first['offset'] + first['filesz'] > second['offset']:
            info.errors.append(('V15', 'PT_LOAD file ranges overlap'))
            break
    vranges = sorted((p['vaddr'], p['vaddr'] + p['memsz']) for p in loads if p['memsz'] > 0)
    for first, second in zip(vranges, vranges[1:]):
        if first[1] > second[0]:
            info.errors.append(('V27', 'PT_LOAD virtual address ranges overlap'))
            break
    info.entry_mapped = any(p['vaddr'] <= info.entry < p['vaddr'] + p['filesz'] and p['flags'] & PF_X
                            for p in loads)
    if not info.entry_mapped:
        info.errors.append(('V27', 'e_entry is not inside an executable PT_LOAD'))

    dynamic = [p for p in info.phdrs if p['type'] == PT_DYNAMIC]
    if len(dynamic) != 1:
        raise ElfFormatError('V35', 'expected exactly one PT_DYNAMIC, found %d' % len(dynamic))
    dyn = dynamic[0]
    if dyn['filesz'] % 8:
        raise ElfFormatError('V35', 'PT_DYNAMIC size is not a multiple of 8')
    tags = {}
    tag_types = set()
    needed_offsets = []
    position = dyn['offset']
    end = dyn['offset'] + dyn['filesz']
    count = 0
    while True:
        if count >= MAX_ELF_DYN:
            raise ElfFormatError('V35', 'dynamic table exceeds %d entries' % MAX_ELF_DYN)
        if position + 8 > end:
            raise ElfFormatError('V35', 'dynamic table has no DT_NULL terminator')
        tag, value = struct.unpack_from('<II', data, position)
        position += 8
        count += 1
        if tag == DT_NULL:
            break
        if tag in DYN_FORBIDDEN:
            info.errors.append(('V27', 'dynamic tag %s is not allowed' % DYN_TAG_NAMES[tag]))
        if tag == DT_NEEDED:
            needed_offsets.append(value)
        else:
            if tag in DYN_SINGLETON and tag in tags:
                info.errors.append(('V27', 'duplicate dynamic tag %s' % DYN_TAG_NAMES.get(tag, hex(tag))))
            tags.setdefault(tag, value)
        tag_types.add(tag)
    info.dyn_tags = sorted(tag_types)

    def to_offset(vaddr, length, what):
        for seg in loads:
            if seg['vaddr'] <= vaddr and vaddr + length <= seg['vaddr'] + seg['filesz']:
                return seg['offset'] + (vaddr - seg['vaddr'])
        raise ElfFormatError('V35', '%s (0x%x, %d bytes) is not inside any PT_LOAD file range'
                             % (what, vaddr, length))

    for needed_tag, label in ((DT_STRTAB, 'DT_STRTAB'), (DT_STRSZ, 'DT_STRSZ'), (DT_SYMTAB, 'DT_SYMTAB'),
                              (DT_HASH, 'DT_HASH')):
        if needed_tag not in tags:
            raise ElfFormatError('V35', '%s missing from dynamic table' % label)
    strsz = tags[DT_STRSZ]
    if strsz > MAX_ELF_STRTAB:
        raise ElfFormatError('V35', 'DT_STRSZ %d exceeds %d' % (strsz, MAX_ELF_STRTAB))
    str_off = to_offset(tags[DT_STRTAB], strsz, 'DT_STRTAB')

    def cstr(offset, what):
        if offset >= strsz:
            raise ElfFormatError('V35', '%s: string offset %d outside DT_STRSZ %d' % (what, offset, strsz))
        start = str_off + offset
        stop = data.find(b'\x00', start, str_off + strsz)
        if stop < 0:
            raise ElfFormatError('V35', '%s: unterminated string' % what)
        if stop - start > MAX_ELF_STRING:
            raise ElfFormatError('V35', '%s: string longer than %d bytes' % (what, MAX_ELF_STRING))
        return data[start:stop].decode('latin-1')

    info.needed = [cstr(offset, 'DT_NEEDED') for offset in needed_offsets]
    if DT_SONAME in tags:
        info.soname = cstr(tags[DT_SONAME], 'DT_SONAME')
    if DT_RPATH in tags:
        info.rpath = cstr(tags[DT_RPATH], 'DT_RPATH')
    if DT_RUNPATH in tags:
        info.runpath = cstr(tags[DT_RUNPATH], 'DT_RUNPATH')
    if tags.get(DT_SYMENT, 16) != 16:
        raise ElfFormatError('V35', 'DT_SYMENT %d; expected 16' % tags.get(DT_SYMENT))

    hash_off = to_offset(tags[DT_HASH], 8, 'DT_HASH')
    _nbucket, nchain = struct.unpack_from('<II', data, hash_off)
    if nchain > MAX_ELF_SYMS:
        raise ElfFormatError('V35', 'symbol count %d exceeds %d' % (nchain, MAX_ELF_SYMS))
    sym_off = to_offset(tags[DT_SYMTAB], nchain * 16, 'DT_SYMTAB')
    symbols = []
    for index in range(1, nchain):
        name_off, value, sym_size, st_info, _st_other, shndx = struct.unpack_from(
            '<IIIBBH', data, sym_off + 16 * index)
        name = cstr(name_off, 'dynsym[%d]' % index) if name_off else ''
        symbols.append({'name': name, 'value': value, 'size': sym_size,
                        'type': SYM_TYPE_NAMES.get(st_info & 0xF, 'TYPE%d' % (st_info & 0xF)),
                        'bind': BIND_NAMES.get(st_info >> 4, 'BIND%d' % (st_info >> 4)),
                        'shndx': shndx})
    info.symbols = symbols
    pint = [p for p in info.phdrs if p['type'] == PT_INTERP]
    if len(pint) > 1:
        info.errors.append(('V27', 'more than one PT_INTERP segment'))
    if pint:
        segment = pint[0]
        if segment['filesz'] < 2 or segment['filesz'] > MAX_INTERP:
            raise ElfFormatError('V15', 'PT_INTERP size %d is invalid' % segment['filesz'])
        raw_interp = data[segment['offset']:segment['offset'] + segment['filesz']]
        if raw_interp[-1:] != b'\x00' or b'\x00' in raw_interp[:-1]:
            info.errors.append(('V27', 'PT_INTERP is not a single NUL-terminated string'))
        else:
            info.interp = raw_interp[:-1].decode('latin-1')
    info._loader = {'str_off': str_off, 'strsz': strsz, 'sym_off': sym_off, 'nchain': nchain,
                    'dyn': dyn, 'pint': [p for p in info.phdrs if p['type'] == PT_INTERP]}


def _section_name(data, table, offset):
    start = table['offset']
    if offset >= table['size']:
        raise ElfFormatError('V15', 'section name offset %d outside the name table' % offset)
    stop = data.find(b'\x00', start + offset, start + table['size'])
    if stop < 0:
        raise ElfFormatError('V15', 'section name is not terminated')
    return data[start + offset:stop].decode('latin-1')


def _parse_sections(info):
    data = info.data
    shentsize, shnum, shoff, shstrndx = info._shdr_fields
    loader = info._loader
    if shnum == 0:
        info.has_sections = False
        info.comment = None
        info.has_text = None
        return
    if shentsize != 40:
        raise ElfFormatError('V15', 'e_shentsize %d; expected 40' % shentsize)
    if shnum > MAX_ELF_SHDRS:
        raise ElfFormatError('V15', 'section header count %d exceeds %d' % (shnum, MAX_ELF_SHDRS))
    if shoff + 40 * shnum > len(data):
        raise ElfFormatError('V15', 'section header table exceeds file size')
    raw = []
    for index in range(shnum):
        fields = struct.unpack_from('<IIIIIIIIII', data, shoff + 40 * index)
        sh_type, sh_offset, sh_size = fields[1], fields[4], fields[5]
        if sh_type != SHT_NOBITS and sh_offset + sh_size > len(data):
            raise ElfFormatError('V15', 'section %d extends beyond end of file' % index)
        raw.append({'name_off': fields[0], 'type': sh_type, 'flags': fields[2], 'addr': fields[3],
                    'offset': sh_offset, 'size': sh_size, 'link': fields[6], 'info': fields[7]})
    if shstrndx == 0 or shstrndx >= shnum:
        raise ElfFormatError('V15', 'section name table index %d is invalid' % shstrndx)
    names = raw[shstrndx]
    if names['type'] != SHT_STRTAB:
        raise ElfFormatError('V15', 'section name table is not SHT_STRTAB')
    for section in raw:
        section['name'] = _section_name(data, names, section['name_off'])
    info.shdrs = raw
    info.has_sections = True

    loads = [p for p in info.phdrs if p['type'] == PT_LOAD]
    by_name = {}
    for section in raw:
        by_name.setdefault(section['name'], section)

    pint = loader['pint']
    if pint:
        segment = pint[0]
        interp_section = by_name.get('.interp')
        if interp_section is None:
            info.errors.append(('V27', 'PT_INTERP present but no .interp section'))
        elif (interp_section['offset'], interp_section['size']) != (segment['offset'], segment['filesz']):
            info.errors.append(('V27', '.interp section does not match PT_INTERP offset/size'))
    elif '.interp' in by_name:
        info.errors.append(('V27', '.interp section present without PT_INTERP'))

    dyn = loader['dyn']
    dyn_section = by_name.get('.dynamic')
    if dyn_section is None or dyn_section['type'] != SHT_DYNAMIC:
        info.errors.append(('V27', 'no .dynamic section'))
    elif (dyn_section['offset'], dyn_section['size']) != (dyn['offset'], dyn['filesz']):
        info.errors.append(('V27', '.dynamic section does not match PT_DYNAMIC offset/size'))

    dynsym = by_name.get('.dynsym')
    if dynsym is None or dynsym['type'] != SHT_DYNSYM:
        info.errors.append(('V27', 'no .dynsym section'))
    else:
        if dynsym['offset'] != loader['sym_off'] or dynsym['size'] != loader['nchain'] * 16:
            info.errors.append(('V27', '.dynsym does not match DT_SYMTAB / DT_HASH symbol count'))
        link = dynsym['link']
        if link >= len(raw) or raw[link]['name'] != '.dynstr':
            info.errors.append(('V27', '.dynsym sh_link does not name .dynstr'))
        elif (raw[link]['offset'], raw[link]['size']) != (loader['str_off'], loader['strsz']):
            info.errors.append(('V27', '.dynstr does not match DT_STRTAB / DT_STRSZ'))

    text = by_name.get('.text')
    if text is not None and text['type'] == SHT_PROGBITS:
        info.text_shdr = text
        info.has_text = text['size'] > 0
        if info.has_text and not any(
                seg['flags'] & PF_X and seg['vaddr'] <= text['addr'] and
                text['addr'] + text['size'] <= seg['vaddr'] + seg['filesz'] and
                text['offset'] - seg['offset'] == text['addr'] - seg['vaddr'] for seg in loads):
            info.errors.append(('V27', '.text is not inside an executable PT_LOAD at a consistent file/virtual offset'))
    else:
        info.has_text = False

    comment = by_name.get('.comment')
    if comment is None:
        info.comment = []
    else:
        if comment['size'] > MAX_COMMENT_BYTES:
            raise ElfFormatError('V15', '.comment exceeds %d bytes' % MAX_COMMENT_BYTES)
        blob = data[comment['offset']:comment['offset'] + comment['size']]
        info.comment = [chunk.decode('latin-1') for chunk in blob.split(b'\x00') if chunk]


def elf_summary(info):
    """Canonical, deterministic summary used by the baseline and by every comparison."""
    if not info.loader_ok:
        raise ValueError('ELF loader view is not available')
    exports = []
    imports = []
    for symbol in info.symbols:
        if symbol['shndx'] != SHN_UNDEF:
            if symbol['bind'] in ('GLOBAL', 'WEAK') and symbol['name']:
                exports.append({'name': symbol['name'], 'type': symbol['type'], 'bind': symbol['bind'],
                                'size': symbol['size']})
        elif symbol['name']:
            imports.append({'name': symbol['name'], 'bind': symbol['bind']})
    exports.sort(key=lambda item: (item['name'], item['type'], item['bind'], item['size']))
    imports.sort(key=lambda item: (item['name'], item['bind']))
    plugin_app_info = None
    for symbol in info.symbols:
        if symbol['name'] == 'pluginAppInfo' and _real_section(symbol['shndx']):
            plugin_app_info = {'name': symbol['name'], 'type': symbol['type'], 'bind': symbol['bind'],
                               'size': symbol['size']}
            break
    return {
        'class': info.ei_class, 'data': info.ei_data, 'machine': info.machine, 'osabi': info.ei_osabi,
        'e_type': info.e_type_name, 'interp': info.interp, 'needed': list(info.needed),
        'soname': info.soname, 'rpath': info.rpath, 'runpath': info.runpath,
        'exports': exports, 'imports': imports, 'comment': info.comment,
        'has_text': info.has_text, 'plugin_app_info': plugin_app_info, 'dyn_tags': list(info.dyn_tags),
    }


def _alloc_sections(info):
    rows = []
    for section in info.shdrs:
        if section['flags'] & SHF_ALLOC:
            if section['type'] == SHT_NOBITS:
                body = b''
            else:
                body = info.data[section['offset']:section['offset'] + section['size']]
            rows.append((section['name'], section['addr'], section['size'], body))
    return rows


def _name_matches(patterns, text):
    """True when any policy regular expression matches text. Invalid patterns are reported by V21."""
    for pattern in patterns:
        try:
            if re.search(pattern, text, re.I):
                return True
        except re.error:
            continue
    return False


def _real_section(shndx):
    return SHN_UNDEF < shndx < SHN_RESERVED_MIN


def _defined_function(info, name=None):
    """True when a GLOBAL FUNC is defined in a real section (not UNDEF, ABS or COMMON)."""
    for symbol in info.symbols:
        if symbol['type'] == 'FUNC' and symbol['bind'] == 'GLOBAL' and _real_section(symbol['shndx']):
            if name is None or symbol['name'] == name:
                return True
    return False


# ================================================================ payload loading
class _UnstableInput(Exception):
    """A directory member could not be read as the same regular file that was stat-ed (V20)."""


def _read_stable(path, before):
    """Read a directory member through one descriptor, after checking that it is still the stat-ed file.

    The descriptor is opened without following links where the platform supports O_NOFOLLOW, and fstat on that
    descriptor must match the earlier lstat result (device, inode, size, mode). Any mismatch is V20, never a read
    of a different file.
    """
    flags = os.O_RDONLY | getattr(os, 'O_BINARY', 0) | getattr(os, 'O_NOFOLLOW', 0)
    try:
        fd = os.open(path, flags)
    except OSError:
        raise _UnstableInput('file cannot be opened for reading')
    try:
        with os.fdopen(fd, 'rb') as handle:
            now = os.fstat(handle.fileno())
            if (now.st_dev, now.st_ino, now.st_size, now.st_mode) != (
                    before.st_dev, before.st_ino, before.st_size, before.st_mode):
                raise _UnstableInput('file changed between stat and open (possible race)')
            return handle.read(MAX_FILE_BYTES + 1)
    except OSError:
        raise _UnstableInput('file cannot be read')


def _load_directory(root, label):
    findings = []

    def add(check_id, level, message, path=None):
        findings.append((check_id, level, message, path))

    try:
        st = os.lstat(root)
    except OSError as exc:
        raise _input_error('directory', root, exc)
    if stat.S_ISLNK(st.st_mode) or _is_reparse(st):
        add('V20', 'FAIL', 'candidate root is a symbolic link or reparse point')
        return Payload(label, 'dir', {}, findings)
    if not stat.S_ISDIR(st.st_mode):
        add('V20', 'FAIL', 'candidate is not a directory')
        return Payload(label, 'dir', {}, findings)

    files = {}
    seen = 0
    total = 0
    pending = [(root, '', 0)]
    while pending:
        current, rel, depth = pending.pop()
        if depth > MAX_DIR_DEPTH:
            add('V33', 'FAIL', 'directory depth above %d' % MAX_DIR_DEPTH, rel or '.')
            continue
        try:
            with os.scandir(current) as iterator:
                children = sorted(iterator, key=lambda entry: entry.name)
        except OSError:
            add('V20', 'FAIL', 'directory cannot be listed', rel or '.')
            continue
        for child in children:
            seen += 1
            if seen > MAX_DIR_ENTRIES:
                add('V33', 'FAIL', 'more than %d directory entries' % MAX_DIR_ENTRIES)
                pending = []
                break
            child_rel = (rel + '/' + child.name) if rel else child.name
            problem = _path_problem(child_rel)
            if problem:
                add('V20', 'FAIL', 'unsafe name (%s)' % problem, safe(child_rel, 200))
                continue
            try:
                cst = os.lstat(child.path)
            except OSError:
                add('V20', 'FAIL', 'entry cannot be stat-ed', child_rel)
                continue
            if stat.S_ISLNK(cst.st_mode) or _is_reparse(cst):
                add('V20', 'FAIL', 'symbolic link or junction (reparse point) is not allowed', child_rel)
                continue
            if stat.S_ISDIR(cst.st_mode):
                pending.append((child.path, child_rel, depth + 1))
                continue
            if not stat.S_ISREG(cst.st_mode):
                add('V20', 'FAIL', 'special file is not allowed', child_rel)
                continue
            if cst.st_size > MAX_FILE_BYTES:
                add('V33', 'FAIL', 'file exceeds %d bytes' % MAX_FILE_BYTES, child_rel)
                continue
            total += cst.st_size
            if total > MAX_TOTAL_BYTES:
                add('V33', 'FAIL', 'total payload size exceeds %d bytes' % MAX_TOTAL_BYTES)
                pending = []
                break
            if cst.st_nlink > 1:
                add('V20', 'WARN', 'file has %d hard links' % cst.st_nlink, child_rel)
            try:
                data = _read_stable(child.path, cst)
            except _UnstableInput as exc:
                add('V20', 'FAIL', str(exc), child_rel)
                continue
            if len(data) > MAX_FILE_BYTES:
                add('V33', 'FAIL', 'file grew beyond %d bytes while reading' % MAX_FILE_BYTES, child_rel)
                continue
            files[child_rel] = data

    for first, second in _casefold_duplicates(files.keys()):
        add('V20', 'FAIL', 'case-insensitive duplicate names', safe(first + ' / ' + second, 200))
    return Payload(label, 'dir', files, findings)


def _zip_declared_entries(path):
    """Entry count and central-directory size from the EOCD record (ZIP64 when present), read by hand.

    Only the last 64 KiB plus the 22-byte EOCD are read. The last PK\\x05\\x06 signature is used, as zipfile does.
    Raises ValueError or struct.error when the record is missing or malformed.
    """
    with open(path, 'rb') as handle:
        size = os.fstat(handle.fileno()).st_size
        handle.seek(max(0, size - (0xFFFF + 22)))
        tail = handle.read()
        index = tail.rfind(b'PK\x05\x06')
        if index < 0 or index + 22 > len(tail):
            raise ValueError('no end of central directory record')
        entries = struct.unpack_from('<H', tail, index + 10)[0]
        cd_size = struct.unpack_from('<I', tail, index + 12)[0]
        if index >= 20 and tail[index - 20:index - 16] == b'PK\x06\x07':
            zip64_offset = struct.unpack_from('<Q', tail, index - 20 + 8)[0]
            if zip64_offset + 56 > size:
                raise ValueError('ZIP64 end record lies outside the file')
            handle.seek(zip64_offset)
            record = handle.read(56)
            if len(record) != 56 or record[:4] != b'PK\x06\x06':
                raise ValueError('bad ZIP64 end record')
            entries = struct.unpack_from('<Q', record, 32)[0]
            cd_size = struct.unpack_from('<Q', record, 40)[0]
    return entries, cd_size


def _load_zip(path, label, zip_prefix):
    """Load a release ZIP. Every member is checked and CRC-verified; only payload-root members are kept.

    Path checks use ZipInfo.orig_filename (the raw name), so results do not depend on the platform.
    """
    findings = []

    def add(check_id, level, message, path_text=None):
        findings.append((check_id, level, message, path_text))

    try:
        zip_size = os.lstat(path).st_size
    except OSError:
        add('V29', 'FAIL', 'ZIP cannot be stat-ed')
        return Payload(label, 'zip', {}, findings)
    if zip_size > MAX_ZIP_FILE_BYTES:
        add('V33', 'FAIL', 'ZIP file exceeds %d bytes' % MAX_ZIP_FILE_BYTES)
        return Payload(label, 'zip', {}, findings)
    try:
        declared, _cd_size = _zip_declared_entries(path)
    except (ValueError, struct.error, OSError):
        add('V29', 'FAIL', 'ZIP end-of-central-directory record is unreadable')
        return Payload(label, 'zip', {}, findings)
    if declared > MAX_ZIP_ENTRIES:
        add('V33', 'FAIL', 'ZIP declares %d members; limit is %d' % (declared, MAX_ZIP_ENTRIES))
        return Payload(label, 'zip', {}, findings)
    try:
        archive = zipfile.ZipFile(path, 'r')
    except MemoryError:
        add('V33', 'FAIL', 'ZIP cannot be processed within memory limits')
        return Payload(label, 'zip', {}, findings)
    except (zipfile.BadZipFile, OSError, ValueError, zipfile.LargeZipFile, struct.error):
        add('V29', 'FAIL', 'not a readable ZIP archive')
        return Payload(label, 'zip', {}, findings)

    with archive:
        try:
            infos = archive.infolist()
        except MemoryError:
            add('V33', 'FAIL', 'ZIP member table cannot be processed within memory limits')
            return Payload(label, 'zip', {}, findings)
        except (zipfile.BadZipFile, OSError, ValueError, struct.error, zlib.error):
            add('V29', 'FAIL', 'ZIP member table is unreadable')
            return Payload(label, 'zip', {}, findings)
        if len(infos) > MAX_ZIP_ENTRIES:
            add('V33', 'FAIL', 'ZIP has %d members; limit is %d' % (len(infos), MAX_ZIP_ENTRIES))
            return Payload(label, 'zip', {}, findings)
        names_seen = set()
        folded = {}
        declared_total = 0
        for info in infos:
            name = info.orig_filename
            problem = _path_problem(name)
            if problem:
                add('V29', 'FAIL', 'unsafe member name (%s)' % problem, safe(name, 200))
            if name in names_seen:
                add('V29', 'FAIL', 'duplicate member name', safe(name, 200))
            names_seen.add(name)
            key = name.casefold()
            if key in folded and folded[key] != name:
                add('V29', 'FAIL', 'case-insensitive duplicate of another member', safe(name, 200))
            folded.setdefault(key, name)
            if info.flag_bits & 0x1:
                add('V29', 'FAIL', 'encrypted member', safe(name, 200))
            if info.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                add('V29', 'FAIL', 'unsupported compression method %d' % info.compress_type, safe(name, 200))
            mode_bits = (info.external_attr >> 16) & 0o170000
            if mode_bits == 0o120000:
                add('V29', 'FAIL', 'symbolic link member', safe(name, 200))
            elif mode_bits not in (0, 0o100000, 0o040000):
                add('V29', 'FAIL', 'special file member (mode %o)' % mode_bits, safe(name, 200))
            is_dir = name.endswith('/') or mode_bits == 0o040000
            if is_dir:
                if info.file_size:
                    add('V29', 'FAIL', 'directory member carries data', safe(name, 200))
                continue
            if info.file_size > MAX_FILE_BYTES:
                add('V33', 'FAIL', 'member exceeds %d bytes' % MAX_FILE_BYTES, safe(name, 200))
            declared_total += info.file_size
            if declared_total > MAX_TOTAL_BYTES:
                add('V33', 'FAIL', 'total declared size exceeds %d bytes' % MAX_TOTAL_BYTES)
                break
            if (info.compress_size and info.file_size >= MAX_ZIP_RATIO_MIN_BYTES
                    and info.file_size > MAX_ZIP_RATIO * info.compress_size):
                add('V33', 'FAIL', 'compression ratio above %d:1' % MAX_ZIP_RATIO, safe(name, 200))
        if any(item[1] == 'FAIL' for item in findings):
            return Payload(label, 'zip', {}, findings)

        if zip_prefix is not None:
            prefix = zip_prefix
            if prefix and not prefix.endswith('/'):
                raise InputError('--zip-prefix must be empty or end with /')
            if prefix + 'manifest.json' not in names_seen:
                add('V29', 'FAIL', 'no manifest.json under the given --zip-prefix')
                return Payload(label, 'zip', {}, findings)
        else:
            roots = sorted(name[:-len('manifest.json')] for name in names_seen
                           if name == 'manifest.json' or name.endswith('/manifest.json'))
            if len(roots) != 1:
                add('V29', 'FAIL', 'expected exactly one payload root with manifest.json, found %d; '
                                   'pass --zip-prefix' % len(roots))
                return Payload(label, 'zip', {}, findings)
            prefix = roots[0]

        files = {}
        ignored = 0
        read_total = 0
        for info in infos:
            name = info.orig_filename
            if name.endswith('/'):
                continue
            try:
                with archive.open(info, 'r') as member:
                    chunks = []
                    got = 0
                    too_big = False
                    while True:
                        chunk = member.read(65536)
                        if not chunk:
                            break
                        got += len(chunk)
                        if got > MAX_FILE_BYTES:
                            too_big = True
                            break
                        chunks.append(chunk)
            except MemoryError:
                add('V33', 'FAIL', 'member cannot be processed within memory limits', safe(name, 200))
                continue
            except (zipfile.BadZipFile, zipfile.LargeZipFile, NotImplementedError, RuntimeError,
                    EOFError, OSError, ValueError, zlib.error) as exc:
                add('V29', 'FAIL', 'member cannot be read or fails CRC (%s)' % type(exc).__name__, safe(name, 200))
                continue
            if too_big:
                add('V33', 'FAIL', 'member decompresses beyond %d bytes' % MAX_FILE_BYTES, safe(name, 200))
                continue
            read_total += got
            if read_total > MAX_TOTAL_BYTES:
                add('V33', 'FAIL', 'decompressed total exceeds %d bytes' % MAX_TOTAL_BYTES)
                break
            if not name.startswith(prefix):
                ignored += 1
                continue
            relative = name[len(prefix):]
            if relative:
                files[relative] = b''.join(chunks)
    for first, second in _casefold_duplicates(files.keys()):
        add('V29', 'FAIL', 'case-insensitive duplicate payload names', safe(first + ' / ' + second, 200))
    return Payload(label, 'zip', files, findings, ignored=ignored, prefix=prefix)


def load_candidate(path, zip_prefix=None):
    """Load a payload directory or release ZIP. Never extracts or executes anything."""
    label = os.path.basename(os.path.normpath(path)) or 'candidate'
    try:
        st = os.lstat(path)
    except OSError as exc:
        raise _input_error('candidate', path, exc)
    if stat.S_ISLNK(st.st_mode) or _is_reparse(st):
        return Payload(label, 'link', {}, [('V20', 'FAIL', 'candidate is a symbolic link or reparse point', None)])
    if stat.S_ISDIR(st.st_mode):
        if zip_prefix is not None:
            raise InputError('--zip-prefix applies to ZIP candidates only')
        return _load_directory(path, label)
    if stat.S_ISREG(st.st_mode):
        return _load_zip(path, label, zip_prefix)
    return Payload(label, 'special', {}, [('V20', 'FAIL', 'candidate is a special file', None)])


# ================================================================ manifest and baseline schema
def _manifest_entries(manifest, add):
    """Return (version, entries). entries keep duplicates so that V24 can report them."""
    if not isinstance(manifest, dict):
        add('V01', 'FAIL', 'manifest must be a JSON object', 'manifest.json')
        return None, []
    if set(manifest) != {'version', 'files'}:
        add('V01', 'FAIL', 'manifest keys must be exactly version and files', 'manifest.json')
    version = manifest.get('version')
    if not isinstance(version, str) or not version or len(version) > 128:
        add('V01', 'FAIL', 'version must be a non-empty string of at most 128 characters', 'manifest.json')
        return None, []
    files = manifest.get('files')
    if not isinstance(files, list):
        add('V01', 'FAIL', 'files must be a list', 'manifest.json')
        return version, []
    if len(files) > MAX_FILES:
        add('V33', 'FAIL', 'manifest lists %d entries; limit is %d' % (len(files), MAX_FILES), 'manifest.json')
        return version, []
    entries = []
    for index, item in enumerate(files):
        where = 'manifest.json files[%d]' % index
        if not isinstance(item, dict) or set(item) != ENTRY_KEYS:
            add('V01', 'FAIL', 'entry must have exactly the keys source, target, mode, size, sha256', where)
            continue
        source, target = item['source'], item['target']
        mode, size, digest = item['mode'], item['size'], item['sha256']
        valid = True
        if not isinstance(source, str) or _path_problem(source) or source.endswith('/') or source == 'manifest.json':
            add('V01', 'FAIL', 'unsafe or reserved source path %s' % safe(source), where)
            valid = False
        if not isinstance(target, str) or not _target_ok(target):
            add('V01', 'FAIL', 'target %s is not a single file under the RT or PLUGIN root' % safe(target, 160),
                where)
            valid = False
        if not isinstance(mode, str) or not MODE_RE.fullmatch(mode):
            add('V01', 'FAIL', 'mode must be an octal string such as 700', where)
            valid = False
        if not _is_int(size) or size < 0 or size > MAX_FILE_BYTES:
            add('V01', 'FAIL', 'size must be an integer from 0 to %d' % MAX_FILE_BYTES, where)
            valid = False
        if not isinstance(digest, str) or not HEX64_RE.fullmatch(digest):
            add('V01', 'FAIL', 'sha256 must be 64 lowercase hex digits', where)
            valid = False
        if valid:
            entries.append({'source': source, 'target': target, 'mode': mode, 'size': size, 'sha256': digest})
    return version, entries


def _check_elf_block(block, where):
    if not isinstance(block, dict) or set(block) != ELF_BLOCK_KEYS:
        raise InputError('%s: elf block keys are wrong' % where)
    if block['class'] != 1 or block['data'] != 1 or block['machine'] != 3 or block['osabi'] != 0:
        raise InputError('%s: elf identity must be class 1, data 1, machine 3, osabi 0' % where)
    if block['e_type'] not in ('EXEC', 'DYN'):
        raise InputError('%s: e_type must be EXEC or DYN' % where)
    if not isinstance(block['needed'], list) or not all(isinstance(x, str) for x in block['needed']):
        raise InputError('%s: needed must be a list of strings' % where)
    for key in ('exports', 'imports'):
        if not isinstance(block[key], list) or len(block[key]) > MAX_ELF_SYMS:
            raise InputError('%s: %s list is malformed' % (where, key))
    for item in block['exports']:
        if (not isinstance(item, dict) or set(item) != {'name', 'type', 'bind', 'size'}
                or not isinstance(item['name'], str) or item['type'] not in SYM_TYPE_NAMES.values()
                or item['bind'] not in ('GLOBAL', 'WEAK') or not _is_int(item['size']) or item['size'] < 0):
            raise InputError('%s: malformed export entry' % where)
    for item in block['imports']:
        if (not isinstance(item, dict) or set(item) != {'name', 'bind'} or not isinstance(item['name'], str)
                or item['bind'] not in BIND_NAMES.values()):
            raise InputError('%s: malformed import entry' % where)
    if not isinstance(block['dyn_tags'], list) or not all(_is_int(x) and 0 <= x < 2 ** 32 for x in block['dyn_tags']):
        raise InputError('%s: dyn_tags must be a list of integers' % where)
    if block['comment'] is not None and not isinstance(block['comment'], list):
        raise InputError('%s: comment must be a list or null' % where)
    for key in ('interp', 'soname', 'rpath', 'runpath'):
        if block[key] is not None and not isinstance(block[key], str):
            raise InputError('%s: %s must be a string or null' % (where, key))


def check_baseline_schema(base):
    """Structural validation of the baseline JSON. Raises InputError on any violation."""
    def bad(message):
        raise InputError('baseline JSON: ' + message)

    if not isinstance(base, dict) or set(base) != BASELINE_TOP_KEYS:
        bad('top-level keys must be exactly %s' % sorted(BASELINE_TOP_KEYS))
    if base['schema'] != JSON_SCHEMA or base['kind'] != 'release-baseline':
        bad('unsupported schema or kind')
    if not isinstance(base['version'], str) or not base['version']:
        bad('version must be a non-empty string')
    release = base['release']
    if not isinstance(release, dict) or set(release) != BASELINE_RELEASE_KEYS:
        bad('release block keys are wrong')
    _check_release_meta(release)
    files = base['files']
    if not isinstance(files, dict) or not 1 <= len(files) <= MAX_FILES:
        bad('files must be an object with 1..%d entries' % MAX_FILES)
    for source, entry in files.items():
        if _path_problem(source) or source == 'manifest.json' or source.endswith('/'):
            bad('unsafe source key %s' % safe(source))
        if not isinstance(entry, dict) or entry.get('kind') not in BASELINE_KINDS:
            bad('entry %s has an unknown kind' % safe(source))
        expected_keys = set(BASELINE_FILE_KEYS)
        if entry['kind'].startswith('elf-'):
            expected_keys.add('elf')
        if set(entry) != expected_keys:
            bad('entry %s keys are wrong' % safe(source))
        if not isinstance(entry['target'], str) or not _target_ok(entry['target']):
            bad('entry %s has an invalid target' % safe(source))
        if not isinstance(entry['mode'], str) or not MODE_RE.fullmatch(entry['mode']):
            bad('entry %s has an invalid mode' % safe(source))
        if not _is_int(entry['size']) or entry['size'] < 0:
            bad('entry %s has an invalid size' % safe(source))
        if not isinstance(entry['sha256'], str) or not HEX64_RE.fullmatch(entry['sha256']):
            bad('entry %s has an invalid sha256' % safe(source))
        if expected_keys - BASELINE_FILE_KEYS:
            _check_elf_block(entry['elf'], safe(source))
            wanted = 'EXEC' if entry['kind'] == 'elf-program' else 'DYN'
            if entry['elf']['e_type'] != wanted:
                bad('entry %s kind %s needs e_type %s' % (safe(source), entry['kind'], wanted))
    return True


def _check_release_meta(meta):
    if not isinstance(meta, dict) or set(meta) != BASELINE_RELEASE_KEYS:
        raise InputError('release metadata keys must be exactly %s' % sorted(BASELINE_RELEASE_KEYS))
    if not isinstance(meta['tag'], str) or not meta['tag'].startswith('v') or len(meta['tag']) > 64:
        raise InputError('release tag must look like v2026.11.28')
    if not isinstance(meta['commit'], str) or not HEX40_RE.fullmatch(meta['commit']):
        raise InputError('release commit must be 40 lowercase hex digits')
    if not isinstance(meta['zip_name'], str) or not meta['zip_name'] or len(meta['zip_name']) > 200:
        raise InputError('zip_name must be a non-empty string')
    for key in ('zip_size', 'manifest_size'):
        if not _is_int(meta[key]) or meta[key] < 0:
            raise InputError('%s must be a non-negative integer' % key)
    for key in ('zip_sha256', 'sha256sums_sha256', 'manifest_sha256'):
        if not isinstance(meta[key], str) or not HEX64_RE.fullmatch(meta[key]):
            raise InputError('%s must be 64 lowercase hex digits' % key)


def _policy_shape(policy):
    """Type checks for the policy file. Raises InputError; semantic checks live in check_policy."""
    if not isinstance(policy, dict):
        raise InputError('policy JSON must be an object')
    missing = sorted(POLICY_REQUIRED_KEYS - set(policy))
    if missing:
        raise InputError('policy JSON is missing keys: %s' % ', '.join(missing))
    if policy['schema'] != JSON_SCHEMA or not isinstance(policy['name'], str):
        raise InputError('policy schema or name is wrong')
    for key in ('allowed_changed', 'require_changed', 'allowed_new_files', 'expected_comment',
                'stub_name_denylist'):
        if not isinstance(policy[key], list) or not all(isinstance(x, str) for x in policy[key]):
            raise InputError('policy %s must be a list of strings' % key)
        if len(policy[key]) > MAX_FILES:
            raise InputError('policy %s has too many entries' % key)
    if not isinstance(policy['version_pattern'], str) or len(policy['version_pattern']) > MAX_PATTERN_CHARS:
        raise InputError('policy version_pattern must be a string of at most %d characters' % MAX_PATTERN_CHARS)
    if not isinstance(policy['version_must_differ_from_baseline'], bool):
        raise InputError('policy version_must_differ_from_baseline must be a boolean')
    if not isinstance(policy['warnings_fail_production'], bool):
        raise InputError('policy warnings_fail_production must be a boolean')
    ack_list = policy['acknowledged_warnings']
    if not isinstance(ack_list, list) or len(ack_list) > MAX_ACKNOWLEDGEMENTS or not all(isinstance(x, dict) for x in ack_list):
        raise InputError('policy acknowledged_warnings must be a list of at most %d objects' % MAX_ACKNOWLEDGEMENTS)
    if not isinstance(policy['extra_needed'], dict):
        raise InputError('policy extra_needed must be an object')
    if not isinstance(policy['stub_sha256'], list):
        raise InputError('policy stub_sha256 must be a list')
    for entry in policy['stub_sha256']:
        if not isinstance(entry, dict) or set(entry) != {'name', 'sha256', 'origin'}:
            raise InputError('policy stub_sha256 entries need exactly name, sha256, origin')
        if not isinstance(entry['sha256'], str) or not HEX64_RE.fullmatch(entry['sha256']):
            raise InputError('policy stub_sha256 entry has an invalid sha256')
    if not isinstance(policy['compiler_comment_policy'], dict):
        raise InputError('policy compiler_comment_policy must be an object')
    if not isinstance(policy['plugin_app_info'], dict):
        raise InputError('policy plugin_app_info must be an object')
    ratio = policy['size_ratio']
    if not isinstance(ratio, dict) or not _is_number(ratio.get('min')) or not _is_number(ratio.get('max')):
        raise InputError('policy size_ratio needs numeric min and max')
    if not all(math.isfinite(float(ratio[key])) and float(ratio[key]) > 0 for key in ('min', 'max')):
        raise InputError('policy size_ratio min and max must be finite and positive')
    if not isinstance(policy['authorized_hmi_sha256'], dict):
        raise InputError('policy authorized_hmi_sha256 must be an object')
    if 'notes' in policy and (not isinstance(policy['notes'], list)
                              or not all(isinstance(x, str) for x in policy['notes'])):
        raise InputError('policy notes must be a list of strings')


def check_policy(policy, base, rep):
    """Semantic policy checks (V21). Unknown keys are refused rather than guessed at."""
    rep.ran('V21')
    for key in sorted(set(policy) - POLICY_KEYS):
        rep.fail('V21', 'unknown policy key %s; refusing to guess its meaning' % safe(key, 60))
    if policy['baseline_version'] != base['version']:
        rep.fail('V21', 'policy baseline_version %s differs from baseline %s'
                 % (safe(policy['baseline_version']), safe(base['version'])))
    files = base['files']
    allowed = policy['allowed_changed']
    if len(set(allowed)) != len(allowed):
        rep.fail('V21', 'allowed_changed contains duplicates')
    for source in allowed:
        if source not in files:
            rep.fail('V21', 'allowed_changed entry is not in the release baseline', source)
        elif files[source]['kind'] == 'pem' or source in PROTECTED_SOURCES:
            rep.fail('V21', 'allowed_changed may not contain a PEM or a protected entry', source)
    if set(policy['require_changed']) != set(allowed):
        rep.fail('V21', 'require_changed must equal allowed_changed (D4)')
    if policy['extra_needed']:
        rep.fail('V21', 'extra_needed must be empty (D5)')
    if policy['allowed_new_files']:
        rep.warn('V21', 'allowed_new_files is non-empty; each new file still needs review')
    try:
        compiled = re.compile(policy['version_pattern'])
        if not compiled.pattern.startswith('^') or not compiled.pattern.endswith('$'):
            rep.fail('V21', 'version_pattern must be anchored with ^ and $')
    except re.error:
        rep.fail('V21', 'version_pattern is not a valid regular expression')
    if not policy['version_must_differ_from_baseline']:
        rep.fail('V21', 'version_must_differ_from_baseline must be true')
    comment_policy = policy['compiler_comment_policy']
    if comment_policy.get('production') != 'fail':
        rep.fail('V21', 'compiler_comment_policy.production must be "fail" (D6)')
    for key, value in comment_policy.items():
        if value not in ('fail', 'warn'):
            rep.fail('V21', 'compiler_comment_policy.%s must be fail or warn' % safe(key, 30))
    if policy['plugin_app_info'] != PLUGIN_APP_INFO_EXPECTED:
        rep.fail('V21', 'plugin_app_info must be name pluginAppInfo, OBJECT, GLOBAL, size 20 (D8)')
    ratio = policy['size_ratio']
    if not 0 < ratio['min'] < ratio['max']:
        rep.fail('V21', 'size_ratio must satisfy 0 < min < max')
    for pattern in policy['stub_name_denylist']:
        try:
            re.compile(pattern)
        except re.error:
            rep.fail('V21', 'stub_name_denylist pattern is not a valid regular expression: %s' % safe(pattern, 60))
    denied_hashes = set(entry['sha256'] for entry in policy['stub_sha256'])
    for entry in policy['stub_sha256']:
        if entry['sha256'] in set(e['sha256'] for e in base['files'].values()):
            rep.fail('V21', 'stub_sha256 lists a release file hash (%s); the release itself would be denied'
                     % safe(entry['name'], 60))
    authorized = policy['authorized_hmi_sha256']
    if set(authorized) != set(HMI_LIBRARIES):
        rep.fail('V21', 'authorized_hmi_sha256 must have exactly the keys %s' % ', '.join(HMI_LIBRARIES))
    for name in HMI_LIBRARIES:
        values = authorized.get(name, [])
        if not isinstance(values, list) or not all(isinstance(x, str) and HEX64_RE.fullmatch(x) for x in values):
            rep.fail('V21', 'authorized_hmi_sha256[%s] must be a list of sha256 strings' % name)
            continue
        if set(values) & denied_hashes:
            rep.fail('V21', 'authorized_hmi_sha256[%s] overlaps stub_sha256' % name)
        if not values:
            rep.info('V21', 'authorized_hmi_sha256[%s] is empty: production acceptance FAILS until authorized '
                            'HMI hashes are recorded (V23)' % name)
    if rep.mode == 'production' and policy['warnings_fail_production'] is not True:
        rep.fail('V21', 'warnings_fail_production must be true: production is always strict (D3)')
    if policy['version_pattern'] != POLICY_VERSION_PATTERN:
        rep.fail('V21', 'version_pattern must be exactly %s (D7)' % POLICY_VERSION_PATTERN)
    if rep.mode == 'production':
        if set(policy['allowed_changed']) != PRODUCTION_CHANGED or set(policy['require_changed']) != PRODUCTION_CHANGED:
            rep.fail('V21', 'production requires allowed_changed and require_changed to be exactly the three D4 files')
    rep.acknowledgements = _check_acknowledgements(policy, rep)


def _check_acknowledgements(policy, rep):
    """Validate acknowledged_warnings (D3). Returns only the well-formed entries; bad entries are V21 FAIL.

    An acknowledgement may only downgrade a WARN on a path listed in allowed_changed. It never touches a FAIL.
    Matching is done against the escaped report text.
    """
    valid = []
    allowed = set(policy['allowed_changed'])
    for index, ack in enumerate(policy['acknowledged_warnings']):
        label = 'acknowledged_warnings[%d]' % index
        if set(ack) != ACK_KEYS:
            rep.fail('V21', '%s must have exactly the keys %s' % (label, ', '.join(sorted(ACK_KEYS))))
            continue
        ok = True
        if not isinstance(ack['id'], str) or not ACK_ID_RE.fullmatch(ack['id']):
            rep.fail('V21', '%s.id must look like V12' % label)
            ok = False
        if not isinstance(ack['path'], str) or ack['path'] not in allowed:
            rep.fail('V21', '%s.path must be listed in allowed_changed; acknowledgements never apply elsewhere' % label)
            ok = False
        if ack['match_kind'] not in ACK_KINDS:
            rep.fail('V21', '%s.match_kind must be one of %s' % (label, ', '.join(ACK_KINDS)))
            ok = False
        match = ack['match']
        if not isinstance(match, str) or not ACK_MATCH_MIN <= len(match) <= ACK_MATCH_CHARS:
            rep.fail('V21', '%s.match must be %d to %d characters' % (label, ACK_MATCH_MIN, ACK_MATCH_CHARS))
            ok = False
        elif ack['match_kind'] == 'regex':
            if not (match.startswith('^') and match.endswith('$')):
                rep.fail('V21', '%s.match regex must be anchored with ^ and $' % label)
                ok = False
            else:
                try:
                    re.compile(match)
                except re.error:
                    rep.fail('V21', '%s.match is not a valid regular expression' % label)
                    ok = False
        if not isinstance(ack['reason'], str) or not 1 <= len(ack['reason'].strip()) <= 200:
            rep.fail('V21', '%s.reason must be a non-empty string of at most 200 characters' % label)
            ok = False
        if ok:
            valid.append(ack)
    return valid


def _apply_acknowledgements(rep):
    """Downgrade matching WARN findings to INFO. FAIL findings are never touched."""
    used = set()
    for finding in rep.findings:
        if finding.level != 'WARN' or finding.path is None:
            continue
        for index, ack in enumerate(rep.acknowledgements):
            if finding.id != ack['id'] or finding.path != ack['path']:
                continue
            if ack['match_kind'] == 'substring':
                hit = ack['match'] in finding.message
            elif ack['match_kind'] == 'message':
                hit = finding.message == ack['match']
            else:
                hit = re.fullmatch(ack['match'], finding.message) is not None
            if hit:
                finding.level = 'INFO'
                finding.message = 'acknowledged: %s [reason: %s]' % (finding.message, safe(ack['reason'], 200))
                used.add(index)
                break
    for index, ack in enumerate(rep.acknowledgements):
        if index not in used:
            rep.info('V21', 'acknowledged_warnings[%d] matched no WARN finding (%s on %s)'
                     % (index, safe(ack['id'], 10), safe(ack['path'], 120)))


def _json_diff(built, expected, path, out):
    if len(out) >= 60:
        return
    if isinstance(built, dict) and isinstance(expected, dict):
        for key in sorted(set(built) | set(expected)):
            sub = ('%s.%s' % (path, key)) if path else key
            if key not in built:
                out.append('%s missing from release-built baseline' % sub)
            elif key not in expected:
                out.append('%s missing from committed baseline' % sub)
            else:
                _json_diff(built[key], expected[key], sub, out)
    elif isinstance(built, list) and isinstance(expected, list):
        if len(built) != len(expected):
            out.append('%s: %d items built, %d committed' % (path, len(built), len(expected)))
        for index, (left, right) in enumerate(zip(built, expected)):
            _json_diff(left, right, '%s[%d]' % (path, index), out)
    elif built != expected or type(built) is not type(expected):
        out.append('%s: built=%s committed=%s' % (path, safe(json.dumps(built, sort_keys=True), 100),
                                                  safe(json.dumps(expected, sort_keys=True), 100)))


def _program_expectations(info, summary, kind, source, add):
    if not info.has_sections:
        add('V27', 'FAIL', 'section headers absent: baseline needs .comment and .text', source)
    if kind == 'elf-program':
        if summary['interp'] != INTERPRETER:
            add('V11', 'FAIL', 'PT_INTERP %s; expected %s' % (safe(summary['interp']), INTERPRETER), source)
        if not _defined_function(info, 'main'):
            add('V14', 'FAIL', 'program has no defined FUNC main', source)
    else:
        if summary['interp'] is not None:
            add('V11', 'FAIL', 'plugin must not have PT_INTERP', source)
        pai = summary['plugin_app_info']
        if pai is None or any(pai[key] != PLUGIN_APP_INFO_EXPECTED[key] for key in ('type', 'bind', 'size')):
            add('V16', 'FAIL', 'pluginAppInfo must be a defined GLOBAL OBJECT of size 20 (D8)', source)
        if not _defined_function(info):
            add('V14', 'FAIL', 'plugin has no defined FUNC symbol', source)
    for name in summary['needed']:
        if name not in GLOBAL_NEEDED:
            add('V12', 'FAIL', 'DT_NEEDED %s is outside the global allow-list' % safe(name), source)
        if NEEDED_FORBIDDEN_RE.search(name):
            add('V12', 'FAIL', 'DT_NEEDED %s is a Linux/GNU or absolute runtime' % safe(name), source)
    for tag in ('rpath', 'runpath'):
        if summary[tag] is not None:
            add('V26', 'FAIL', 'DT_%s present (%s); release has none' % (tag.upper(), safe(summary[tag])), source)


def build_baseline(release_dir, meta):
    """Build the baseline dict from a release payload directory (manifest.json plus files).

    meta is the baseline 'release' block. Raises BaselineBuildError when anything does not match.
    """
    _check_release_meta(meta)
    findings = []

    def add(check_id, level, message, path=None):
        findings.append((check_id, level, message, path))

    payload = _load_directory(release_dir, os.path.basename(os.path.normpath(release_dir)))
    findings.extend(payload.findings)
    if payload.fatal:
        raise BaselineBuildError(findings)
    files = payload.files
    raw = files.get('manifest.json')
    if raw is None:
        add('V01', 'FAIL', 'manifest.json missing from release directory')
        raise BaselineBuildError(findings)
    if sha256_hex(raw) != meta['manifest_sha256'] or len(raw) != meta['manifest_size']:
        add('V31', 'FAIL', 'manifest.json sha256/size differs from the release metadata', 'manifest.json')
    try:
        manifest = load_json_strict(raw)
    except DuplicateKeyError as exc:
        add('V25', 'FAIL', str(exc), 'manifest.json')
        raise BaselineBuildError(findings)
    except JsonInputError as exc:
        add('V34', 'FAIL', str(exc), 'manifest.json')
        raise BaselineBuildError(findings)
    version, entries = _manifest_entries(manifest, add)
    if version is None:
        raise BaselineBuildError(findings)
    if meta['tag'] != 'v' + version:
        add('V31', 'FAIL', 'release tag %s does not match manifest version %s' % (safe(meta['tag']), safe(version)),
            'manifest.json')
    sources = [entry['source'] for entry in entries]
    targets = [entry['target'] for entry in entries]
    if len(set(sources)) != len(sources) or len(set(targets)) != len(targets):
        add('V24', 'FAIL', 'manifest has duplicate sources or targets', 'manifest.json')
    listed = set(sources)
    for source in sorted(set(files) - listed - set(['manifest.json'])):
        add('V03', 'FAIL', 'release file not listed in manifest', source)
    for source in sorted(listed - set(files)):
        add('V02', 'FAIL', 'manifest entry missing from release directory', source)

    out_files = {}
    for entry in sorted(entries, key=lambda item: item['source']):
        source = entry['source']
        if source not in files:
            continue
        data = files[source]
        if len(data) != entry['size'] or sha256_hex(data) != entry['sha256']:
            add('V05', 'FAIL', 'manifest size/sha256 does not match the file bytes', source)
            continue
        if source.endswith('.pem'):
            if data[:4] == ELF_MAGIC:
                add('V08', 'FAIL', 'PEM entry contains ELF data', source)
                continue
            out_files[source] = {'target': entry['target'], 'mode': entry['mode'], 'size': len(data),
                                 'sha256': entry['sha256'], 'kind': 'pem'}
            continue
        if data[:4] == ELF_MAGIC:
            info = parse_elf(data)
            for check_id, message in info.errors:
                add(check_id, 'FAIL', message, source)
            if not info.loader_ok:
                continue
            summary = elf_summary(info)
            if info.e_type_name == 'EXEC':
                kind = 'elf-program'
            elif info.e_type_name == 'DYN':
                kind = 'elf-plugin'
            else:
                add('V10', 'FAIL', 'e_type %s is not EXEC or DYN' % info.e_type_name, source)
                continue
            if (kind == 'elf-plugin') != (source == PLUGIN_SOURCE):
                add('V10', 'FAIL', 'e_type %s does not fit this release entry' % info.e_type_name, source)
            _program_expectations(info, summary, kind, source, add)
            out_files[source] = {'target': entry['target'], 'mode': entry['mode'], 'size': len(data),
                                 'sha256': entry['sha256'], 'kind': kind, 'elf': summary}
        else:
            out_files[source] = {'target': entry['target'], 'mode': entry['mode'], 'size': len(data),
                                 'sha256': entry['sha256'], 'kind': 'data'}
    if any(item[1] == 'FAIL' for item in findings):
        raise BaselineBuildError(findings)
    return {'schema': JSON_SCHEMA, 'kind': 'release-baseline', 'version': version,
            'release': dict(meta), 'files': out_files}


def verify_baseline_against_release(base, release_dir):
    """Rebuild the baseline from release bytes and compare every field (V31). Returns finding tuples."""
    try:
        built = build_baseline(release_dir, base['release'])
    except BaselineBuildError as exc:
        return [('V31', 'FAIL', item[2], item[3]) for item in exc.findings if item[1] == 'FAIL'] or [
            ('V31', 'FAIL', 'release directory could not be verified', None)]
    diffs = []
    _json_diff(built, base, '', diffs)
    if diffs:
        result = [('V31', 'FAIL', 'baseline differs from release directory: ' + item, None) for item in diffs[:50]]
        if len(diffs) > 50:
            result.append(('V31', 'FAIL', '%d more differences not shown' % (len(diffs) - 50), None))
        return result
    return [('V31', 'INFO', 'committed baseline is identical to the release directory (%d files, '
                            'sha256, size, mode, mapping and ELF summary)' % len(base['files']), None)]


def verify_release_zip(path, meta, release_dir=None):
    """Check the release ZIP size/sha256 and, when release_dir is given, that every member matches it.

    An unreadable ZIP path (missing, permission, wrong kind, too large) raises InputError (exit 2). A readable ZIP
    that differs from the baseline metadata is V31 FAIL (exit 1).
    """
    data = read_bounded(path, MAX_ZIP_FILE_BYTES, 'release ZIP')
    results = []
    if len(data) != meta['zip_size'] or sha256_hex(data) != meta['zip_sha256']:
        results.append(('V31', 'FAIL', 'release ZIP size/sha256 differs from the baseline release metadata', None))
    else:
        results.append(('V31', 'INFO', 'release ZIP size and sha256 match the baseline metadata', None))
    if release_dir is not None:
        zip_payload = load_candidate(path, None)
        if zip_payload.fatal:
            results.append(('V31', 'FAIL', 'release ZIP failed safety checks (V29)', None))
            return results
        dir_payload = _load_directory(release_dir, 'release')
        if set(zip_payload.files) != set(dir_payload.files):
            results.append(('V31', 'FAIL', 'ZIP payload member set differs from the release directory', None))
        for name in sorted(set(zip_payload.files) & set(dir_payload.files)):
            if sha256_hex(zip_payload.files[name]) != sha256_hex(dir_payload.files[name]):
                results.append(('V31', 'FAIL', 'ZIP member differs from the release directory', name))
    return results


# ================================================================ candidate checks
def _check_release_binding(rep, base, release_dir):
    rep.ran('V31')
    if release_dir is None:
        if rep.mode == 'production':
            rep.fail('V31', 'release directory not supplied; production requires --release-dir (D1)')
        else:
            rep.info('V31', 'release directory not supplied; baseline not re-verified against release bytes')
        return
    for check_id, level, message, path in verify_baseline_against_release(base, release_dir):
        rep.add(check_id, level, message, path)


def _elf_check(rep, source, data, entry, policy, mode):
    info = parse_elf(data)
    for check_id, message in info.errors:
        rep.fail(check_id, message, source)
    if not info.loader_ok:
        return
    summary = elf_summary(info)
    base_elf = entry['elf']
    kind = entry['kind']
    rep.facts.setdefault('elf', {})[source] = {
        'e_type': summary['e_type'], 'interp': summary['interp'], 'needed': summary['needed'],
        'soname': summary['soname'], 'rpath': summary['rpath'], 'runpath': summary['runpath'],
        'exports': len(summary['exports']), 'imports': len(summary['imports']),
        'has_text': summary['has_text'], 'comment': summary['comment']}

    rep.ran('V10')
    if summary['e_type'] != base_elf['e_type']:
        rep.fail('V10', 'e_type %s; expected %s' % (summary['e_type'], base_elf['e_type']), source)

    rep.ran('V11')
    if summary['interp'] != base_elf['interp']:
        rep.fail('V11', 'PT_INTERP %s; expected %s' % (safe(summary['interp']), safe(base_elf['interp'])), source)
    if summary['interp'] and any(token in summary['interp'] for token in ('ld-linux', 'ld-musl', '/lib64/', 'ld-2.')):
        rep.fail('V11', 'PT_INTERP names a Linux or GNU loader', source)

    rep.ran('V12')
    need = summary['needed']
    base_need = base_elf['needed']
    if set(need) != set(base_need):
        rep.fail('V12', 'DT_NEEDED set differs from baseline: extra [%s], missing [%s]' % (
            ', '.join(safe(x, 60) for x in sorted(set(need) - set(base_need))),
            ', '.join(safe(x, 60) for x in sorted(set(base_need) - set(need)))), source)
    elif need != base_need:
        rep.warn('V12', 'DT_NEEDED order differs from baseline (same set)', source)
    for name in need:
        if name not in GLOBAL_NEEDED:
            rep.fail('V12', 'DT_NEEDED %s is outside the global allow-list' % safe(name), source)
        if NEEDED_FORBIDDEN_RE.search(name):
            rep.fail('V12', 'DT_NEEDED %s is a Linux/GNU or absolute runtime' % safe(name), source)
    if summary['soname'] != base_elf['soname']:
        rep.fail('V12', 'DT_SONAME %s differs from baseline %s' % (
            safe(summary['soname']), safe(base_elf['soname'])), source)

    rep.ran('V26')
    for tag in ('rpath', 'runpath'):
        if summary[tag] != base_elf[tag]:
            rep.fail('V26', 'DT_%s is %s; baseline is %s' % (tag.upper(), safe(summary[tag]),
                                                            safe(base_elf[tag])), source)

    rep.ran('V13')
    if summary['soname'] and _name_matches(policy.get('stub_name_denylist', []), summary['soname']):
        rep.fail('V13', 'DT_SONAME %s matches the stock/stub denylist' % safe(summary['soname']), source)

    rep.ran('V27')
    if not info.has_sections:
        rep.fail('V27', 'section headers absent: .comment, .text and section cross-checks unavailable', source)

    base_tags = set(base_elf.get('dyn_tags') or [])
    extra_tags = sorted(set(summary['dyn_tags']) - base_tags)
    if extra_tags:
        rep.fail('V27', 'dynamic tags absent from the baseline file: %s' % ', '.join(
            DYN_TAG_NAMES.get(tag, hex(tag)) for tag in extra_tags), source)

    rep.ran('V14')
    if summary['has_text'] is None:
        rep.fail('V14', '.text unavailable (section headers absent)', source)
    elif not summary['has_text']:
        rep.fail('V14', '.text missing or empty', source)
    if kind == 'elf-program':
        if not _defined_function(info, 'main'):
            rep.fail('V14', 'program has no defined GLOBAL FUNC main in a real section', source)
    elif not _defined_function(info):
        rep.fail('V14', 'plugin has no defined GLOBAL FUNC symbol in a real section', source)
    mains = [s for s in info.symbols if s['name'] == 'main' and s['shndx'] != SHN_UNDEF]
    if len(mains) > 1:
        rep.fail('V14', 'symbol main is defined %d times' % len(mains), source)

    rep.ran('V15')
    rep.ran('V35')

    rep.ran('V16')
    if kind == 'elf-plugin':
        defined_pai = [s for s in info.symbols if s['name'] == 'pluginAppInfo' and s['shndx'] != SHN_UNDEF]
        if len(defined_pai) > 1:
            rep.fail('V16', 'pluginAppInfo is defined %d times' % len(defined_pai), source)
        want = policy.get('plugin_app_info', PLUGIN_APP_INFO_EXPECTED)
        pai = summary['plugin_app_info']
        if pai is None:
            rep.fail('V16', 'pluginAppInfo is not defined', source)
        else:
            for key in ('type', 'bind', 'size'):
                if pai[key] != want[key]:
                    rep.fail('V16', 'pluginAppInfo %s is %s; expected %s (D8)' % (
                        key, safe(pai[key]), safe(want[key])), source)
    base_exports = dict((item['name'], item) for item in base_elf['exports'])
    cand_exports = dict((item['name'], item) for item in summary['exports'])
    added = sorted(set(cand_exports) - set(base_exports))
    removed = sorted(set(base_exports) - set(cand_exports))
    changed = sorted(name for name in set(cand_exports) & set(base_exports)
                     if cand_exports[name] != base_exports[name])
    if added:
        rep.warn('V16', 'new exports (%d): %s' % (len(added), ', '.join(safe(x, 60) for x in added[:20])), source)
    if removed:
        rep.warn('V16', 'exports missing vs baseline (%d): %s' % (
            len(removed), ', '.join(safe(x, 60) for x in removed[:20])), source)
    if changed:
        rep.warn('V16', 'exports with changed type/bind/size (%d): %s' % (
            len(changed), ', '.join(safe(x, 60) for x in changed[:20])), source)

    rep.ran('V17')
    base_imports = set(item['name'] for item in base_elf['imports'])
    cand_imports = set(item['name'] for item in summary['imports'])
    new_imports = sorted(cand_imports - base_imports)
    if new_imports:
        rep.warn('V17', 'new undefined dynamic symbols (%d): %s' % (
            len(new_imports), ', '.join(safe(x, 60) for x in new_imports[:20])), source)
        bmw = [name for name in new_imports if name.startswith(('_ZN3bmw', '_ZNK3bmw'))]
        if bmw:
            rep.warn('V17', 'new BMW ABI symbols (%d): ABI drift risk' % len(bmw), source)

    rep.ran('V18')
    level_text = policy.get('compiler_comment_policy', {}).get(mode, 'fail')
    if summary['comment'] is None:
        _comment_result(rep, level_text, '.comment unavailable (section headers absent)', source)
    else:
        expected = set(policy.get('expected_comment', ['GCC: (GNU) 4.4.2']))
        found = set(summary['comment'])
        if not found or not found <= expected:
            _comment_result(rep, level_text, '.comment identities outside the expected set: %s (expected only: %s)' % (
                ', '.join(safe(x, 60) for x in sorted(found - expected)[:4]) or 'none of the expected identity',
                ' or '.join(sorted(expected))), source)
        base_found = set(base_elf.get('comment') or [])
        if found != base_found:
            _comment_result(rep, level_text, '.comment set differs from the baseline file (candidate: %s; baseline: %s)' % (
                ', '.join(safe(x, 60) for x in sorted(found)[:4]) or 'none',
                ', '.join(safe(x, 60) for x in sorted(base_found)[:4]) or 'none'), source)


def _comment_result(rep, policy_value, message, source):
    if policy_value == 'warn':
        rep.warn('V18', message, source)
    else:
        rep.fail('V18', message, source)


def _qcc_writes(command, output_name):
    """True when a build command runs qcc with an -o target whose basename is output_name."""
    tokens = [token.strip(chr(34) + chr(39)) for token in command.split()]
    names = [posixpath.basename(token.replace(chr(92), '/')) for token in tokens]
    if 'qcc' not in names and 'qcc.exe' not in names:
        return False
    return any(index > 0 and tokens[index - 1] == '-o' and names[index] == output_name
               for index in range(len(tokens)))


def _check_provenance(rep, base, policy, files, version, prov, mode):
    rep.ran('V22')
    rep.ran('V23')
    level = 'FAIL' if mode == 'production' else 'WARN'
    if prov is None:
        rep.add('V22', level, 'no provenance record supplied (D9 requires one in production)')
        if PLUGIN_SOURCE in files:
            rep.add('V23', level, 'no HMI library hashes recorded; libAppFramework.A.so and libCoreFramework.A.so '
                                  'are not authorized (V23)')
        return
    rep.ran('V28')
    if isinstance(prov, JsonInputError):
        rep.add(prov.check_id, level, str(prov), 'provenance')
        return
    if not isinstance(prov, dict) or set(prov) != PROVENANCE_KEYS:
        rep.add('V22', level, 'provenance keys must be exactly %s' % ', '.join(sorted(PROVENANCE_KEYS)))
        return
    if prov['schema'] != JSON_SCHEMA:
        rep.add('V22', level, 'provenance schema must be 1')
    kind = prov['kind']
    if mode == 'production' and kind != 'production-build':
        rep.fail('V30', 'provenance kind %s is not production-build; compile-check and open-toolchain records '
                        'are never accepted' % safe(kind, 60), 'provenance')
    elif mode == 'compile-check' and kind == 'production-build':
        rep.info('V30', 'provenance declares production-build; the compile-check verdict is unchanged')

    toolchain = prov['toolchain']
    if not isinstance(toolchain, dict) or set(toolchain) != {'qcc_version_output', 'sdp_version'}:
        rep.add('V22', level, 'toolchain must have exactly qcc_version_output and sdp_version')
    else:
        output = toolchain['qcc_version_output']
        if not isinstance(output, str) or len(output) > MAX_TOOL_OUTPUT:
            rep.add('V22', level, 'qcc_version_output must be a string of at most %d characters' % MAX_TOOL_OUTPUT)
        else:
            if '4.4.2' not in output or 'gcc_ntox86' not in output:
                rep.add('V22', level, 'qcc -V output must contain 4.4.2 and gcc_ntox86')
            lowered = output.lower()
            for token in FORBIDDEN_TOOLCHAIN_TOKENS:
                if token in lowered:
                    rep.add('V22', level, 'toolchain text contains forbidden token %s (open toolchain or '
                                          'compile-check)' % safe(token, 40))
        if toolchain['sdp_version'] != '6.5.0':
            rep.add('V22', level, 'sdp_version must be 6.5.0')

    commands = prov['build_commands']
    if (not isinstance(commands, list) or not commands or len(commands) > MAX_COMMANDS
            or not all(isinstance(item, str) and 0 < len(item) <= MAX_COMMAND_CHARS for item in commands)):
        rep.add('V22', level, 'build_commands must be a non-empty list of strings')

    if isinstance(commands, list) and commands and all(isinstance(item, str) for item in commands):
        for token in ('i486-pc-nto-qnx6.5.0', 'qnx-open', 'stub'):
            if any(token in command.lower() for command in commands):
                rep.add('V22', level, 'build command names a forbidden toolchain token or stub path (%s); '
                        'this experimental rule is conservative and may also reject the official QNX 6.5 '
                        'target triplet' % safe(token, 40))
        for output_name in sorted(set(posixpath.basename(item) for item in PRODUCTION_CHANGED)):
            if not any(_qcc_writes(command, output_name) for command in commands):
                rep.add('V22', level, 'build_commands has no qcc invocation with -o target %s' % output_name)

    source = prov['source']
    commit = source.get('commit') if isinstance(source, dict) else None
    if not isinstance(source, dict) or set(source) != {'commit', 'tree_clean'}:
        rep.add('V28', level, 'source must have exactly commit and tree_clean')
    else:
        if not isinstance(commit, str) or not HEX40_RE.fullmatch(commit):
            rep.add('V28', level, 'source.commit must be 40 lowercase hex digits')
        if source['tree_clean'] is not True:
            rep.add('V22', level, 'source.tree_clean must be true (build from a clean tree)')
        if isinstance(commit, str) and HEX40_RE.fullmatch(commit) and version is not None:
            if version[-7:] != commit[:7]:
                rep.add('V28', level, 'version suffix %s does not match source commit %s' % (
                    safe(version[-7:], 7), commit[:7]))

    if prov['version'] != version:
        rep.add('V28', level, 'provenance version %s differs from manifest version %s' % (
            safe(prov['version'], 80), safe(version, 80)))

    release = prov['release_baseline']
    if not isinstance(release, dict) or set(release) != {'tag', 'commit', 'zip_sha256'}:
        rep.add('V28', level, 'release_baseline must have exactly tag, commit, zip_sha256')
    else:
        if release['tag'] != 'v' + base['version']:
            rep.add('V28', level, 'release_baseline.tag differs from the baseline version')
        if release['commit'] != base['release']['commit']:
            rep.add('V28', level, 'release_baseline.commit differs from the baseline JSON')
        if release['zip_sha256'] != base['release']['zip_sha256']:
            rep.add('V28', level, 'release_baseline.zip_sha256 differs from the baseline JSON (ZIP hash)')

    outputs = prov['outputs']
    if not isinstance(outputs, dict):
        rep.add('V28', level, 'outputs must be an object')
    else:
        expected_outputs = set(policy.get('allowed_changed', [])) if policy else set()
        if set(outputs) != expected_outputs:
            rep.add('V28', level, 'outputs keys must equal allowed_changed (%s)' % ', '.join(sorted(expected_outputs)))
        for source_name in sorted(set(outputs) & set(files)):
            record = outputs[source_name]
            if not isinstance(record, dict) or set(record) != {'sha256', 'size'}:
                rep.add('V28', level, 'outputs entry must have exactly sha256 and size', source_name)
                continue
            if record['sha256'] != sha256_hex(files[source_name]) or record['size'] != len(files[source_name]):
                rep.add('V28', level, 'recorded sha256/size differs from the candidate file', source_name)

    hmi = prov['hmi_libraries']
    stub_hashes = dict((entry['sha256'], entry['name']) for entry in policy.get('stub_sha256', [])) if policy else {}
    authorized = policy.get('authorized_hmi_sha256', {}) if policy else {}
    if not isinstance(hmi, dict) or set(hmi) != set(HMI_LIBRARIES):
        rep.add('V23', level, 'hmi_libraries must have exactly libAppFramework.A.so and libCoreFramework.A.so')
    else:
        for name in HMI_LIBRARIES:
            digest = hmi[name]
            if not isinstance(digest, str) or not HEX64_RE.fullmatch(digest):
                rep.add('V23', level, 'sha256 for %s is missing or malformed' % name)
                continue
            if digest in stub_hashes:
                rep.add('V23', level, 'sha256 for %s matches the stub denylist (%s)' % (
                    name, safe(stub_hashes[digest], 60)))
            allowed_values = authorized.get(name, []) if policy else []
            if not allowed_values:
                rep.add('V23', level, 'no authorized sha256 recorded in policy for %s; production acceptance '
                                      'FAILS until authorized HMI hashes are recorded (V23)' % name)
            elif digest not in allowed_values:
                rep.add('V23', level, 'sha256 for %s is not in authorized_hmi_sha256' % name)

    optional = prov['optional']
    if not isinstance(optional, dict) or len(optional) > MAX_OPTIONAL_ITEMS:
        rep.add('V22', level, 'optional must be an object of at most %d entries' % MAX_OPTIONAL_ITEMS)
    else:
        rep.facts['provenance_optional_keys'] = sorted(optional)[:MAX_OPTIONAL_ITEMS]


def _check_candidate(rep, base, policy, cand, prov, release_dir):
    files = cand.files
    bfiles = base['files']
    mode = rep.mode
    pol = policy or {}
    allowed = set(pol.get('allowed_changed', []))
    require = set(pol.get('require_changed', []))
    new_ok = set(pol.get('allowed_new_files', []))

    rep.ran('V01')
    raw = files.get('manifest.json')
    if raw is None:
        rep.fail('V01', 'manifest.json missing from candidate')
        return
    try:
        manifest = load_json_strict(raw)
    except DuplicateKeyError as exc:
        rep.fail('V25', str(exc), 'manifest.json')
        return
    except JsonInputError as exc:
        rep.fail('V34', str(exc), 'manifest.json')
        return
    version, entries = _manifest_entries(manifest, lambda c, l, m, p=None: rep.add(c, l, m, p))
    if version is None:
        return
    rep.facts['manifest_version'] = version

    rep.ran('V06')
    if policy is not None:
        try:
            matched = re.fullmatch(policy['version_pattern'], version) is not None
        except re.error:
            matched = False
        if not matched:
            rep.fail('V06', 'version %s does not match the policy pattern (D7)' % safe(version, 80))
    if not VERSION_RE.fullmatch(version):
        rep.fail('V06', 'version %s does not match the hard-coded D7 pattern %s' % (safe(version, 80), VERSION_PATTERN))
    if version == base['version']:
        rep.fail('V06', 'version equals the release baseline %s; a new version is required' % base['version'])

    rep.ran('V24')
    sources = [entry['source'] for entry in entries]
    if len(set(sources)) != len(sources):
        rep.fail('V24', 'duplicate source entries in manifest')
    for first, second in _casefold_duplicates(sources):
        rep.fail('V24', 'case-insensitive duplicate sources', safe(first + ' / ' + second, 200))
    targets = [entry['target'] for entry in entries]
    if len(set(targets)) != len(targets):
        rep.fail('V24', 'duplicate target paths in manifest')
    for first, second in _casefold_duplicates(targets):
        rep.fail('V24', 'case-insensitive duplicate targets', safe(first + ' / ' + second, 200))
    mapping = {}
    for entry in entries:
        mapping.setdefault(entry['source'], entry)
    for source in sorted(set(bfiles) - set(mapping)):
        rep.fail('V24', 'release baseline entry absent from manifest', source)
    for source in sorted(set(mapping) - set(bfiles)):
        if source not in new_ok:
            rep.fail('V24', 'manifest entry is not in the release baseline', source)
    for source in sorted(set(mapping) & set(bfiles)):
        if mapping[source]['target'] != bfiles[source]['target']:
            rep.fail('V24', 'target %s differs from baseline %s' % (
                safe(mapping[source]['target'], 120), safe(bfiles[source]['target'], 120)), source)

    rep.ran('V07')
    for source in sorted(set(mapping) & set(bfiles)):
        if mapping[source]['mode'] != bfiles[source]['mode']:
            rep.fail('V07', 'mode %s differs from baseline %s' % (
                mapping[source]['mode'], bfiles[source]['mode']), source)

    rep.ran('V02')
    rep.ran('V03')
    for source in sorted(bfiles):
        if source not in files:
            if source == PLUGIN_SOURCE:
                rep.fail('V02', 'libNbtAndroidAuto.so is missing (the build may have been skipped: '
                                'build_all reports SKIPPED)', source)
            else:
                rep.fail('V02', 'baseline file missing from candidate', source)
    for source in sorted(mapping):
        if source not in files:
            rep.fail('V02', 'listed in manifest but missing from payload', source)
    for source in sorted(set(files) - set(['manifest.json'])):
        if source not in mapping and source not in new_ok:
            rep.fail('V03', 'payload file is not listed in manifest', source)

    rep.ran('V05')
    for source, entry in sorted(mapping.items()):
        if source in files:
            data = files[source]
            if len(data) != entry['size'] or sha256_hex(data) != entry['sha256']:
                rep.fail('V05', 'manifest size/sha256 does not match file bytes (manifest %d, file %d bytes)'
                         % (entry['size'], len(data)), source)

    rep.ran('V04')
    rep.ran('V19')
    rep.ran('V32')
    changed = {}
    for source in sorted(set(bfiles) & set(files)):
        data = files[source]
        base_entry = bfiles[source]
        differs = sha256_hex(data) != base_entry['sha256'] or len(data) != base_entry['size']
        changed[source] = differs
        if base_entry['kind'] == 'pem':
            continue
        if differs and source not in allowed:
            label = ' (must stay byte-identical)' if source in PROTECTED_SOURCES else ''
            rep.fail('V04', 'changed but not in allowed_changed%s' % label, source)
        if policy is None:
            continue
        if differs and source in allowed:
            ratio = len(data) / float(max(base_entry['size'], 1))
            if not pol['size_ratio']['min'] <= ratio <= pol['size_ratio']['max']:
                rep.warn('V19', 'size %d is %.2fx the baseline %d' % (len(data), ratio, base_entry['size']), source)
        if source in require and not differs:
            rep.fail('V32', 'required change absent: identical to release baseline (build skipped or stale copy?)',
                     source)
    rep.facts['changed'] = sorted(name for name in changed if changed[name])

    for source in sorted(bfiles):
        if source not in files:
            status = 'MISSING'
        elif changed.get(source):
            status = 'CHANGED'
        else:
            status = 'SAME'
        rep.files.append({'path': source, 'status': status, 'baseline_sha256': bfiles[source]['sha256']})
    for source in sorted(set(files) - set(bfiles) - set(['manifest.json'])):
        rep.files.append({'path': source, 'status': 'EXTRA', 'baseline_sha256': None})

    rep.ran('V08')
    pem_names = [name for name in bfiles if bfiles[name]['kind'] == 'pem']
    for source in sorted(pem_names):
        if source in files:
            data = files[source]
            if len(data) != bfiles[source]['size'] or sha256_hex(data) != bfiles[source]['sha256']:
                rep.fail('V08', 'PEM identity differs from release (size/sha256 only; content never shown)', source)
    for source in sorted(files):
        if source.lower().endswith('.pem') and (source not in bfiles or bfiles[source]['kind'] != 'pem'):
            rep.fail('V08', 'unexpected PEM file', source)

    rep.ran('V13')
    denylist = list(pol.get('stub_name_denylist', []))
    stub_map = dict((entry['sha256'], entry) for entry in pol.get('stub_sha256', []))
    for source in sorted(files):
        if source == 'manifest.json':
            continue
        name = posixpath.basename(source)
        lowered = name.lower()
        if lowered.endswith(('.a', '.o', '.lib', '.dll')):
            rep.fail('V13', 'static, object or Windows library is not allowed', source)
        if lowered.endswith('.so') or '.so.' in lowered:
            if source != PLUGIN_SOURCE:
                rep.fail('V13', 'shared object other than the plugin is not allowed', source)
        if _name_matches(denylist, name):
            rep.fail('V13', 'name matches the stock/stub denylist', source)
        digest = sha256_hex(files[source])
        if digest in stub_map:
            rep.fail('V13', 'sha256 matches stub denylist entry %s (%s)' % (
                safe(stub_map[digest]['name'], 60), safe(stub_map[digest]['origin'], 120)), source)
        if files[source][:4] == ELF_MAGIC and (source not in bfiles or not bfiles[source]['kind'].startswith('elf-')):
            rep.fail('V13', 'unexpected ELF binary (not in release baseline)', source)

    rep.ran('V09')
    for source in sorted(bfiles):
        entry = bfiles[source]
        if source not in files:
            continue
        data = files[source]
        if entry['kind'].startswith('elf-'):
            if data[:4] != ELF_MAGIC:
                rep.fail('V09', 'expected ELF (%s), found non-ELF data' % entry['kind'], source)
                continue
            _elf_check(rep, source, data, entry, pol, mode)
        elif entry['kind'] == 'data' and data[:4] == ELF_MAGIC:
            rep.fail('V09', 'ELF data where the baseline has none', source)

    rep.ran('V34')
    _check_provenance(rep, base, policy, files, version, prov, mode)


def _report_entry_status(rep, source, data, entry, release_dir):
    if entry['kind'] == 'pem':
        same = len(data) == entry['size'] and sha256_hex(data) == entry['sha256']
        return ('SAME' if same else 'DIFFERENT'), ['PEM: size/sha256 comparison only']
    if sha256_hex(data) == entry['sha256'] and len(data) == entry['size']:
        return 'SAME', []
    if not entry['kind'].startswith('elf-') or data[:4] != ELF_MAGIC:
        return 'DIFFERENT', []
    candidate = parse_elf(data)
    if not candidate.loader_ok:
        return 'DIFFERENT', ['ELF parse: ' + safe(candidate.errors[0][1], 160)]
    summary = elf_summary(candidate)
    notes = []
    if set(summary['needed']) != set(entry['elf']['needed']):
        notes.append('DT_NEEDED differs')
    if summary['exports'] != entry['elf']['exports']:
        notes.append('exports differ (%d vs %d)' % (len(summary['exports']), len(entry['elf']['exports'])))
    if release_dir is None:
        return 'DIFFERENT', notes + ['release directory not supplied: SAME-STRIPPED not evaluated']
    try:
        release_bytes = read_bounded(os.path.join(release_dir, *source.split('/')), MAX_FILE_BYTES)
    except (InputError, OSError) as exc:
        return 'DIFFERENT', notes + ['release file unreadable: %s' % safe(exc, 80)]
    if sha256_hex(release_bytes) != entry['sha256']:
        return 'DIFFERENT', notes + ['release file does not match baseline; SAME-STRIPPED not evaluated']
    reference = parse_elf(release_bytes)
    if reference.loader_ok and candidate.entry == reference.entry and \
            _alloc_sections(candidate) == _alloc_sections(reference):
        return 'SAME-STRIPPED', ['SHF_ALLOC sections and e_entry identical to release']
    notes_diff = []
    if candidate.text_shdr is not None and reference.text_shdr is not None:
        a = data[candidate.text_shdr['offset']:candidate.text_shdr['offset'] + candidate.text_shdr['size']]
        b = release_bytes[reference.text_shdr['offset']:reference.text_shdr['offset'] + reference.text_shdr['size']]
        for index in range(min(len(a), len(b))):
            if a[index] != b[index]:
                notes_diff.append('first .text difference at +0x%x' % index)
                break
        else:
            if len(a) != len(b):
                notes_diff.append('.text size differs')
    return 'DIFFERENT', notes + notes_diff


def _report_mode(rep, base, cand, release_dir):
    rep.ran('V36')
    bfiles = base['files']
    files = cand.files
    for source in sorted(set(bfiles) | (set(files) - set(['manifest.json']))):
        if source not in files:
            status, notes = 'MISSING', []
            digest = None
        elif source not in bfiles:
            status, notes = 'EXTRA', []
            digest = sha256_hex(files[source])
        else:
            status, notes = _report_entry_status(rep, source, files[source], bfiles[source], release_dir)
            digest = sha256_hex(files[source])
        rep.files.append({'path': source, 'status': status, 'candidate_sha256': digest,
                          'baseline_sha256': bfiles[source]['sha256'] if source in bfiles else None,
                          'notes': notes})
        rep.info('V36', '%s %s%s' % (status, source, (' - ' + '; '.join(notes)) if notes else ''), source)


# ================================================================ validate and finish
def _check_trust_anchor(rep, baseline):
    """V31: the baseline release block must equal the pinned official release anchor (PINNED_RELEASE)."""
    rep.ran('V31')
    release = baseline['release']
    for key in sorted(PINNED_RELEASE):
        if release.get(key) != PINNED_RELEASE[key]:
            rep.fail('V31', 'baseline release %s differs from the pinned official release anchor' % key)


def validate(baseline, policy, candidate, provenance, mode, release_dir=None, strict=None, release_zip=None,
             provenance_sha256=None):
    """Run the checks for the given mode. See module docstring for verdicts and exit codes.

    Production requires release_dir and release_zip (D1) and compares the baseline release block with
    PINNED_RELEASE. Production is always strict; the strict argument only matters for compile-check.
    """
    if mode not in MODES:
        raise InputError('unknown mode %s' % safe(mode, 30))
    check_baseline_schema(baseline)
    if policy is not None:
        _policy_shape(policy)
    rep = Report(mode)
    rep.candidate = candidate.label
    rep.baseline_version = baseline['version']
    rep.facts['candidate_kind'] = candidate.kind
    rep.facts['baseline_zip_sha256'] = baseline['release']['zip_sha256']
    if provenance_sha256 is not None:
        rep.facts['provenance_sha256'] = provenance_sha256
    if candidate.ignored:
        rep.facts['zip_members_outside_payload_root'] = candidate.ignored
    rep.ran('V30')
    if mode == 'production':
        rep.info('V30', 'production mode: ACCEPTED requires zero FAIL and zero unacknowledged WARN findings (D3)')
    elif mode == 'compile-check':
        rep.info('V30', 'compile-check mode: structural checks only; the verdict can never be ACCEPTED')
    else:
        rep.info('V30', 'report mode: informational classification; never an acceptance')
    rep.ran('V33')
    rep.ran('V20' if candidate.kind in ('dir', 'link', 'special') else 'V29')
    for check_id, level, message, path in candidate.findings:
        rep.add(check_id, level, message, path)
    _check_release_binding(rep, baseline, release_dir)
    if mode == 'production':
        _check_trust_anchor(rep, baseline)
        if release_zip is None:
            rep.fail('V31', 'release ZIP not supplied; production requires --release-zip (D1)')
        else:
            for check_id, level, message, path in verify_release_zip(release_zip, baseline['release'], release_dir):
                rep.add(check_id, level, message, path)
    if policy is not None:
        check_policy(policy, baseline, rep)
        rep.policy_name = policy['name']
    elif mode != 'report':
        rep.fail('V21', 'no policy supplied; %s mode requires a policy' % mode)
    if candidate.fatal:
        rep.unanalyzable = True
        return _finish(rep, policy, strict)
    if mode == 'report':
        _report_mode(rep, baseline, candidate, release_dir)
    else:
        _check_candidate(rep, baseline, policy, candidate, provenance, release_dir)
    return _finish(rep, policy, strict)


def _finish(rep, policy, strict):
    # D3: production is always strict. compile-check follows --strict or the policy flag.
    # report never accepts and exits 1 when any FAIL finding exists (exit 2 when the candidate is unanalysable).
    if rep.mode == 'production':
        rep.strict = True
    elif rep.mode == 'compile-check':
        rep.strict = bool(strict) or bool(policy and policy.get('warnings_fail_production'))
    else:
        rep.strict = False
    if rep.mode != 'report':
        _apply_acknowledgements(rep)
    fails = rep.count('FAIL')
    if rep.strict:
        fails += rep.count('WARN')
    if rep.mode == 'production':
        rep.verdict = ACCEPTED if fails == 0 else REJECTED
        rep.exit_code = EXIT_OK if fails == 0 else EXIT_FAIL
    elif rep.mode == 'compile-check':
        rep.structural_ok = fails == 0
        rep.verdict = COMPILE_CHECK_VERDICT
        rep.exit_code = EXIT_OK if rep.structural_ok else EXIT_FAIL
    else:
        rep.verdict = REPORT_VERDICT
        if rep.unanalyzable:
            rep.exit_code = EXIT_USAGE
        else:
            rep.exit_code = EXIT_FAIL if rep.count('FAIL') else EXIT_OK
    return rep


def format_text(rep):
    lines = ['NBT payload validator %s - mode: %s' % (TOOL_VERSION, rep.mode),
             'Candidate: %s' % safe(rep.candidate, 200),
             'Baseline version: %s' % safe(rep.baseline_version, 64)]
    if rep.policy_name:
        lines.append('Policy: %s' % safe(rep.policy_name, 100))
    lines.append('')
    lines.append('Checks:')
    for check_id in sorted(rep.checks):
        lines.append('  [%s] %s %s' % (rep.check_status(check_id), check_id, CHECK_TITLES.get(check_id, '')))
    if rep.files:
        lines.append('')
        lines.append('Files:')
        for record in rep.files:
            lines.append('  %-14s %s' % (record['status'], safe(record['path'], 200)))
    lines.append('')
    lines.append('Findings:')
    if not rep.findings:
        lines.append('  (none)')
    for finding in rep.findings:
        where = (' ' + safe(finding.path, 200)) if finding.path else ''
        lines.append('  [%s] %s%s: %s' % (finding.level, finding.id, where, finding.message))
    lines.append('')
    lines.append('Counts: FAIL=%d WARN=%d INFO=%d' % (rep.count('FAIL'), rep.count('WARN'), rep.count('INFO')))
    if rep.mode == 'compile-check':
        lines.append('Structural result: %s' % ('PASS' if rep.structural_ok else 'FAIL'))
    lines.append('VERDICT: %s' % rep.verdict)
    if rep.mode != 'production':
        lines.append('NOT AN ACCEPTANCE: this output cannot approve a payload for production.')
    if rep.facts.get('provenance_sha256'):
        lines.append('Provenance record sha256: %s' % rep.facts['provenance_sha256'])
    lines.append(PROVENANCE_NOTE)
    lines.append(DISCLAIMER)
    return '\n'.join(lines) + '\n'


def _sanitize_facts(value):
    if isinstance(value, dict):
        return dict((safe(key, 120), _sanitize_facts(item)) for key, item in value.items())
    if isinstance(value, list):
        return [_sanitize_facts(item) for item in value]
    if isinstance(value, str):
        return safe(value, MAX_DISPLAY)
    return value


def _write_bytes(path, data):
    try:
        with open(path, 'wb') as handle:
            handle.write(data)
    except OSError as exc:
        raise _input_error('output', path, exc)


def _force_utf8():
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding='utf-8', errors='replace')
        except (AttributeError, ValueError):
            pass


# ================================================================ command line
def _build_parser():
    parser = argparse.ArgumentParser(description='Offline payload validator (see module docstring).')
    parser.add_argument('--mode', choices=MODES, default='production')
    parser.add_argument('--baseline', metavar='JSON')
    parser.add_argument('--policy', metavar='JSON')
    parser.add_argument('--candidate', metavar='DIR_OR_ZIP')
    parser.add_argument('--release-dir', metavar='DIR')
    parser.add_argument('--release-zip', metavar='ZIP',
                        help='required in production (D1); the ZIP is checked against the pinned release anchor')
    parser.add_argument('--provenance', metavar='JSON')
    parser.add_argument('--zip-prefix', metavar='PREFIX')
    parser.add_argument('--json', dest='json_out', metavar='OUT_JSON')
    parser.add_argument('--strict', action='store_true',
                        help='compile-check only: treat WARN as FAIL (production is always strict, D3)')
    parser.add_argument('--verify-baseline', metavar='DIR')
    parser.add_argument('--emit-baseline', metavar='DIR')
    parser.add_argument('--verify-policy', action='store_true')
    parser.add_argument('--out', metavar='JSON')
    parser.add_argument('--tag')
    parser.add_argument('--commit')
    parser.add_argument('--zip-name')
    parser.add_argument('--sums-file', metavar='SHA256SUMS', help='emit only: file whose sha256 is recorded')
    parser.add_argument('--zip-size', type=int, help='emit only: must equal the actual ZIP size')
    parser.add_argument('--zip-sha256', help='emit only: must equal the actual ZIP sha256')
    parser.add_argument('--sums-sha256', help='emit only: must equal the sha256 of --sums-file')
    parser.add_argument('--manifest-sha256', help='emit only: must equal the sha256 of the release manifest.json')
    parser.add_argument('--manifest-size', type=int, help='emit only: must equal the release manifest.json size')
    parser.add_argument('--debug', action='store_true')
    return parser


def _load_json_file(path, label):
    try:
        return load_json_strict(read_bounded(path, MAX_JSON_BYTES, label))
    except DuplicateKeyError as exc:
        raise InputError('%s: %s' % (label, exc))
    except JsonInputError as exc:
        raise InputError('%s: %s' % (label, exc))


def _load_provenance(path):
    """Return (parsed record or JsonInputError, sha256 of the raw bytes), or (None, None) when not supplied."""
    if path is None:
        return None, None
    raw = read_bounded(path, MAX_JSON_BYTES, 'provenance')
    digest = sha256_hex(raw)
    try:
        return load_json_strict(raw), digest
    except JsonInputError as exc:
        return exc, digest


def _run_emit(args):
    if not args.out:
        raise InputError('--emit-baseline needs --out')
    if not args.release_zip or not args.sums_file:
        raise InputError('--emit-baseline needs --release-zip and --sums-file; ZIP and sums values are computed '
                         'from the files, not taken from the command line')
    if not args.tag or not args.commit or not args.zip_name:
        raise InputError('--emit-baseline needs --tag, --commit and --zip-name')
    zip_bytes = read_bounded(args.release_zip, MAX_ZIP_FILE_BYTES, 'release ZIP')
    sums_bytes = read_bounded(args.sums_file, MAX_JSON_BYTES, 'SHA256SUMS file')
    manifest_bytes = read_bounded(os.path.join(args.emit_baseline, 'manifest.json'), MAX_JSON_BYTES,
                                  'release manifest')
    meta = {'tag': args.tag, 'commit': args.commit, 'zip_name': args.zip_name, 'zip_size': len(zip_bytes),
            'zip_sha256': sha256_hex(zip_bytes), 'sha256sums_sha256': sha256_hex(sums_bytes),
            'manifest_sha256': sha256_hex(manifest_bytes), 'manifest_size': len(manifest_bytes)}
    supplied = {'zip_size': args.zip_size, 'zip_sha256': args.zip_sha256, 'sha256sums_sha256': args.sums_sha256,
                'manifest_sha256': args.manifest_sha256, 'manifest_size': args.manifest_size}
    wrong = [key for key in sorted(supplied) if supplied[key] is not None and supplied[key] != meta[key]]
    if wrong:
        sys.stdout.write('EMIT REFUSED: supplied values differ from the files: %s\n' % ', '.join(wrong))
        return EXIT_FAIL
    off_anchor = [key for key in sorted(PINNED_RELEASE) if meta[key] != PINNED_RELEASE[key]]
    if off_anchor:
        sys.stdout.write('EMIT REFUSED: release metadata differs from the pinned official anchor: %s\n'
                         % ', '.join(off_anchor))
        return EXIT_FAIL
    results = verify_release_zip(args.release_zip, meta, args.emit_baseline)
    if any(item[1] == 'FAIL' for item in results):
        for check_id, level, message, path in results:
            sys.stdout.write('[%s] %s: %s\n' % (level, check_id, message))
        sys.stdout.write('EMIT REFUSED: release ZIP does not match\n')
        return EXIT_FAIL
    try:
        base = build_baseline(args.emit_baseline, meta)
    except BaselineBuildError as exc:
        for check_id, level, message, path in exc.findings:
            sys.stdout.write('[%s] %s%s: %s\n' % (level, check_id, (' ' + safe(path, 200)) if path else '', message))
        sys.stdout.write('EMIT REFUSED: release directory does not match the manifest\n')
        return EXIT_FAIL
    check_baseline_schema(base)
    data = _json_bytes(base)
    _write_bytes(args.out, data)
    sys.stdout.write('baseline written: %s\n' % os.path.basename(args.out))
    sys.stdout.write('files: %d, output sha256: %s, bytes: %d\n' % (len(base['files']), sha256_hex(data), len(data)))
    return EXIT_OK


def _run_verify_baseline(args):
    if not args.baseline:
        raise InputError('--verify-baseline needs --baseline')
    base = _load_json_file(args.baseline, 'baseline')
    check_baseline_schema(base)
    results = verify_baseline_against_release(base, args.verify_baseline)
    if args.release_zip:
        results = results + verify_release_zip(args.release_zip, base['release'], args.verify_baseline)
    for check_id, level, message, path in results:
        sys.stdout.write('[%s] %s%s: %s\n' % (level, check_id, (' ' + safe(path, 200)) if path else '', message))
    failed = any(item[1] == 'FAIL' for item in results)
    sys.stdout.write('BASELINE MISMATCH\n' if failed else 'BASELINE VERIFIED\n')
    return EXIT_FAIL if failed else EXIT_OK


def _run_verify_policy(args):
    if not args.baseline or not args.policy:
        raise InputError('--verify-policy needs --baseline and --policy')
    base = _load_json_file(args.baseline, 'baseline')
    check_baseline_schema(base)
    policy = _load_json_file(args.policy, 'policy')
    _policy_shape(policy)
    rep = Report('production')
    check_policy(policy, base, rep)
    for finding in rep.findings:
        sys.stdout.write('[%s] %s: %s\n' % (finding.level, finding.id, finding.message))
    failed = rep.count('FAIL') > 0
    sys.stdout.write('POLICY REJECTED\n' if failed else 'POLICY CONSISTENT\n')
    return EXIT_FAIL if failed else EXIT_OK


def _run_validate(args):
    if not args.baseline:
        raise InputError('--baseline is required')
    if not args.candidate:
        raise InputError('--candidate is required')
    if args.mode == 'production':
        if not args.policy:
            raise InputError('--policy is required in production mode')
        if not args.release_dir:
            raise InputError('--release-dir is required in production mode (D1)')
        if not args.release_zip:
            raise InputError('--release-zip is required in production mode (D1)')
    if args.mode == 'compile-check' and not args.policy:
        raise InputError('--policy is required in compile-check mode')
    base = _load_json_file(args.baseline, 'baseline')
    policy = _load_json_file(args.policy, 'policy') if args.policy else None
    provenance, provenance_sha = _load_provenance(args.provenance)
    candidate = load_candidate(args.candidate, args.zip_prefix)
    rep = validate(base, policy, candidate, provenance, args.mode, release_dir=args.release_dir,
                   strict=args.strict, release_zip=args.release_zip, provenance_sha256=provenance_sha)
    sys.stdout.write(format_text(rep))
    if args.json_out:
        document = rep.to_dict()
        document['facts'] = _sanitize_facts(rep.facts)
        _write_bytes(args.json_out, _json_bytes(document))
    return rep.exit_code


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    debug = '--debug' in argv
    _force_utf8()
    try:
        args = _build_parser().parse_args(argv)
        if args.emit_baseline:
            return _run_emit(args)
        if args.verify_baseline:
            return _run_verify_baseline(args)
        if args.verify_policy:
            return _run_verify_policy(args)
        return _run_validate(args)
    except SystemExit as exc:
        code = exc.code
        if code is None:
            return EXIT_OK
        return code if isinstance(code, int) else EXIT_USAGE
    except InputError as exc:
        sys.stderr.write('error: %s\n' % safe(exc, 500))
        return EXIT_USAGE
    except Exception as exc:  # internal error: never leak a traceback unless asked
        if debug:
            traceback.print_exc()
        sys.stderr.write('internal error (%s); rerun with --debug for the traceback\n' % type(exc).__name__)
        return EXIT_INTERNAL


if __name__ == '__main__':
    sys.exit(main())

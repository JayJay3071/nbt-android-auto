"""Static checks for the opt-in passive lifecycle diagnostics (diag.extra) against the upstream main branch.

Stdlib only. Run from the repository root:
    python -I -B scripts/test_sleep_diag_static.py -v
Exit status 0 when all checks pass, 1 otherwise. Requires git on PATH and the upstream ref (origin/main by default).
The upstream ref can be overridden with the environment variable NBT_UPSTREAM_REF. If origin is your fork: git fetch
upstream, then set NBT_UPSTREAM_REF=upstream/main.

The baseline is the merge base of HEAD and origin/main, so the checks compare this branch with the upstream history it
was based on, not with a fixed tag or commit. Once origin/main moves on, the baseline moves only if the branch is
rebased onto it; the structural checks (diagnostics off by default, no new MOST requests or subscriptions, bounded
budgets, 64-bit timestamps) do not depend on the baseline at all.

What is checked. The diagnostics observe; they must not change what the car is asked to do or when:
  - protected paths are unchanged against the baseline (git diff --quiet)
  - client.cpp has no more MOST send call sites than the baseline (sendRequest, setNotification, send), and the
    kClientSubscriptions list in ids.hpp is unchanged
  - the usleep/sleep calls (argument texts, per file) are unchanged, and no pthread_create was added
  - the diagnostics are off by default: Client() initialises diag_ to false, g_diag is false at namespace scope
  - diag.extra is read exactly once per file, with access(..., F_OK): in main() of nbt_knob.cpp and nbt_cluster.cpp
    (setDiag before start()), in create() of aa_entry_plugin.cpp; destroy() starts and spawns nothing
  - launchService, autostartThread, entryFocus and restartService are textually unchanged against the baseline;
    create() and destroy() equal the baseline once their diagnostic statements (g_diag / kDiagExtra) are removed
  - the diagnostic budgets are declared in client.hpp (kMaxDiagLines = 64, kMaxDiagCleanupLines = 16, both public)
  - client.cpp has the 64-bit diagNowMs() helper, and every diag format string prints t=%llu.%03u (no 32-bit t=%u.)
"""

import difflib
import os
import re
import subprocess
import unittest
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
UPSTREAM = os.environ.get('NBT_UPSTREAM_REF') or 'origin/main'
UNCHANGED_PATHS = [
    'src/carplay',
    'src/android_auto/nbt_native_service.c',
    'src/android_auto/accessory_window.c',
    'src/android_auto/decoder',
    'scripts/nbt-aa-boot.sh',
    'scripts/nbt-aa-restart.sh',
    'installer',
]
CLIENT = 'src/android_auto/knob/ref/most/client.cpp'
CLIENT_HPP = 'src/android_auto/knob/ref/most/client.hpp'
IDS = 'src/android_auto/knob/ref/most/ids.hpp'
NBT_KNOB = 'src/android_auto/knob/nbt_knob.cpp'
NBT_CLUSTER = 'src/android_auto/knob/nbt_cluster.cpp'
PLUGIN = 'src/idrive/aa_entry_plugin.cpp'
TIMING_FILES = [NBT_KNOB, NBT_CLUSTER, CLIENT, PLUGIN]
MAIN_FILES = [NBT_KNOB, NBT_CLUSTER]
PLUGIN_UNCHANGED_FUNCTIONS = ['launchService', 'autostartThread', 'entryFocus', 'restartService']
DIAG_BUDGETS = [('kMaxDiagLines', 64), ('kMaxDiagCleanupLines', 16)]
ACCESS_LABEL = re.compile(r'(?m)^\s*(public|private|protected)\s*:')

# string literals, character literals and comments; masked to blanks of the same length so positions stay valid
LITERAL_OR_COMMENT = re.compile(
    r'"(?:\\.|[^"\\\n])*"'
    r"|'(?:\\.|[^'\\\n])*'"
    r'|/\*.*?\*/'
    r'|//[^\n]*',
    re.S,
)
SEND_CALLS = {
    'sendRequest': re.compile(r'\bsendRequest\s*\('),
    'setNotification': re.compile(r'\bsetNotification\s*\('),
    'send': re.compile(r'\bsend\s*\('),
}
DELAY_CALL = re.compile(r'\b(?:usleep|sleep)\s*\(([^;]*)\)\s*;')
PTHREAD_CREATE = re.compile(r'\bpthread_create\s*\(')
ACCESS_DIAG_RAW = re.compile(r'access\(\s*"[^"]*diag\.extra"\s*,\s*F_OK\s*\)')
ACCESS_DIAG_CONST = re.compile(r'access\s*\(\s*kDiagExtra\s*,\s*F_OK\s*\)')
DIAG_STATEMENT_LINE_MARKS = ('g_diag', 'kDiagExtra')
DIAG_PATH = '/var/opt/hmi/data/rw/NbtAndroidAutoRT/diag.extra'   # the flag file path
# the namespace-scope declaration of the cached flag in aa_entry_plugin.cpp; group 1 is the identifier
G_DIAG_DECL = re.compile(r'(?m)^\s*bool (g_diag)=false;\s*$')


def git(*args):
    return subprocess.run(['git', '-C', str(ROOT), *args], capture_output=True)


def baseline():
    """The merge base of HEAD and origin/main; None when the upstream ref is not available."""
    shown = git('merge-base', 'HEAD', UPSTREAM)
    if shown.returncode != 0:
        return None
    return shown.stdout.decode('ascii', errors='replace').strip()


BASE = baseline()


def mask(src):
    def blank(match):
        text = match.group(0)
        if text[0] in '"\'':
            if len(text) < 2:
                return text
            return text[0] + ' ' * (len(text) - 2) + text[0]
        return re.sub(r'[^\n]', ' ', text)

    return LITERAL_OR_COMMENT.sub(blank, src)


def normalize(text):
    return re.sub(r'\s+', ' ', text).strip()


def function_span(src, name):
    """(start, end) of the definition of `name` in src (signature and body), or None. Declarations ending in ';' are
    skipped; the search runs on masked code, so names in comments and strings do not match."""
    code = mask(src)
    pattern = re.compile(
        r'(?m)^[ \t]*(?:[\w:<>*&]+[ \t]+)+\**' + re.escape(name) + r'[ \t]*\([^;{]*\)[ \t\n]*\{'
    )
    match = pattern.search(code)
    if not match:
        return None
    depth = 0
    for i in range(match.end() - 1, len(code)):
        if code[i] == '{':
            depth += 1
        elif code[i] == '}':
            depth -= 1
            if depth == 0:
                return match.start(), i + 1
    return None


def function_text(src, name):
    span = function_span(src, name)
    return src[span[0]:span[1]] if span else None


def drop_diag_statement_lines(text):
    """The text without the lines that mention g_diag or kDiagExtra: the diagnostic statements in create() and
    destroy(). A line that also carries other code is removed as a whole, so such a change fails the comparison
    instead of passing silently."""
    return '\n'.join(line for line in text.splitlines() if not any(mark in line for mark in DIAG_STATEMENT_LINE_MARKS))


def sleep_arguments(src):
    return Counter(normalize(m.group(1)) for m in DELAY_CALL.finditer(mask(src)))


def base_text(path):
    shown = git('show', f'{BASE}:{path}')
    if shown.returncode != 0:
        return None
    return shown.stdout.decode('utf-8', errors='replace')


def current_text(path):
    return (ROOT / path).read_text(encoding='utf-8', errors='replace')


class SleepDiagStaticTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if BASE is None:
            raise unittest.SkipTest(f'{UPSTREAM} is not available: fetch it, then rerun (no baseline to compare with)')

    def test_unchanged_paths_since_baseline(self):
        for path in UNCHANGED_PATHS:
            with self.subTest(path=path):
                result = git('diff', '--quiet', BASE, '--', path)
                self.assertEqual(result.returncode, 0,
                                 f'{path} differs from the baseline (git diff --quiet returned {result.returncode})')

    def test_no_new_most_commands(self):
        base = base_text(CLIENT)
        self.assertIsNotNone(base, f'{CLIENT} not found in the baseline')
        current = current_text(CLIENT)
        for label, pattern in SEND_CALLS.items():
            with self.subTest(call=label):
                self.assertEqual(len(pattern.findall(mask(current))), len(pattern.findall(mask(base))),
                                 f'{label}( call sites in {CLIENT} differ from the baseline: '
                                 'the diagnostics must not add MOST requests')

    def test_client_subscriptions_unchanged(self):
        pattern = re.compile(r'kClientSubscriptions\[\][^{]*\{[^}]*\}')
        base = base_text(IDS)
        self.assertIsNotNone(base, f'{IDS} not found in the baseline')
        old = pattern.search(base)
        new = pattern.search(current_text(IDS))
        self.assertIsNotNone(old, 'kClientSubscriptions not found in the baseline')
        self.assertIsNotNone(new, 'kClientSubscriptions not found in the working copy')
        if old and new:
            self.assertEqual(normalize(old.group(0)), normalize(new.group(0)),
                             'kClientSubscriptions in ids.hpp changed: the subscriptions decide what the car sends')

    def test_polling_unchanged(self):
        for path in TIMING_FILES:
            with self.subTest(file=path):
                base = base_text(path)
                self.assertIsNotNone(base, f'{path} not found in the baseline')
                if base is None:
                    continue
                self.assertEqual(sleep_arguments(current_text(path)), sleep_arguments(base),
                                 f'usleep/sleep calls in {path} differ from the baseline')

    def test_no_new_threads(self):
        for path in TIMING_FILES:
            with self.subTest(file=path):
                base = base_text(path)
                self.assertIsNotNone(base, f'{path} not found in the baseline')
                if base is None:
                    continue
                self.assertEqual(len(PTHREAD_CREATE.findall(mask(current_text(path)))),
                                 len(PTHREAD_CREATE.findall(mask(base))),
                                 f'pthread_create count in {path} differs from the baseline')

    def test_diag_off_by_default(self):
        src = current_text(CLIENT)
        ctor = re.search(r'Client::Client\(\)\s*:[^{]*\{', mask(src))
        self.assertIsNotNone(ctor, 'Client() constructor not found in client.cpp')
        if ctor is not None:
            self.assertRegex(ctor.group(0), r'\bdiag_\(false\)', 'Client() must initialise diag_ to false')
        self.assertRegex(src, r'void Client::setDiag\(bool on\)', 'Client::setDiag() not found')
        plugin = current_text(PLUGIN)
        self.assertRegex(plugin, r'(?m)^\s*bool g_diag=false;\s*$', 'the plugin flag g_diag must default to false')

    def test_client_header_declares_diag_budgets(self):
        code = mask(current_text(CLIENT_HPP))
        for name, value in DIAG_BUDGETS:
            with self.subTest(constant=name):
                decl = re.search(r'\b' + name + r'\s*=\s*(\d+)', code)
                self.assertIsNotNone(decl, f'{name} is not declared in {CLIENT_HPP}')
                if decl is None:
                    continue
                self.assertEqual(int(decl.group(1)), value, f'{name} must be {value}')
                labels = list(ACCESS_LABEL.finditer(code[:decl.start()]))
                self.assertTrue(labels and labels[-1].group(1) == 'public', f'{name} must be in the public section')

    def test_diag_clock_is_64_bit(self):
        src = current_text(CLIENT)
        body = function_text(src, 'diagNowMs')
        self.assertIsNotNone(body, 'diagNowMs() helper not found in client.cpp')
        if body is None:
            return
        self.assertRegex(normalize(body.split('{', 1)[0]), r'^unsigned long long diagNowMs\(\)$',
                         'diagNowMs() must return unsigned long long')
        self.assertIn('CLOCK_MONOTONIC', body, 'diagNowMs() must read CLOCK_MONOTONIC')

    def test_diag_lines_use_64_bit_timestamps(self):
        src = current_text(CLIENT)
        self.assertEqual(len(re.findall(r't=%u\.', src)), 0, 'a diag format string still uses the 32-bit t=%u.')
        diag_formats = len(re.findall(r'\[MOST\] diag t=', src))
        wide_formats = len(re.findall(r'\[MOST\] diag t=%llu\.%03u', src))
        self.assertGreater(diag_formats, 0, 'no diag format strings found in client.cpp')
        self.assertEqual(wide_formats, diag_formats, 'every diag format string must print t=%llu.%03u')

    def test_diag_extra_read_once_in_main(self):
        for path in MAIN_FILES:
            with self.subTest(file=path):
                src = current_text(path)
                self.assertEqual(src.count(DIAG_PATH), 1, 'the diag.extra flag path must appear exactly once')
                main = function_span(src, 'main')
                self.assertIsNotNone(main, 'main() not found')
                if main is None:
                    continue
                reads = [m.start() for m in ACCESS_DIAG_RAW.finditer(src)]
                self.assertEqual(len(reads), 1, 'diag.extra must be read once, with access(..., F_OK)')
                self.assertTrue(all(main[0] <= pos < main[1] for pos in reads), 'the diag.extra read is not in main()')
                body = mask(src[main[0]:main[1]])
                set_diag = re.search(r'\.setDiag\s*\(', body)
                start = re.search(r'\.start\s*\(', body)
                self.assertIsNotNone(set_diag, 'main() does not call setDiag() for diag.extra')
                self.assertIsNotNone(start, 'main() does not call start()')
                if set_diag and start:
                    self.assertLess(set_diag.start(), start.start(), 'setDiag() must come before start()')
                if start and reads:
                    self.assertLess(reads[0], main[0] + start.start(),
                                    'the diag.extra read must come before start()')

    def test_diag_extra_read_once_in_plugin_create(self):
        src = current_text(PLUGIN)
        self.assertEqual(src.count(DIAG_PATH), 1, 'the diag.extra flag path must appear exactly once (the constant)')
        self.assertRegex(src, r'kDiagExtra\s*=\s*"[^"]*diag\.extra"', 'kDiagExtra must hold the diag.extra path')
        create = function_span(src, 'create')
        destroy = function_span(src, 'destroy')
        self.assertIsNotNone(create, 'create() not found')
        self.assertIsNotNone(destroy, 'destroy() not found')
        if create is None or destroy is None:
            return
        code = mask(src)
        reads = [m.start() for m in ACCESS_DIAG_CONST.finditer(code)]
        self.assertEqual(len(reads), 1, 'kDiagExtra must be read once, with access(kDiagExtra,F_OK)')
        self.assertTrue(all(create[0] <= pos < create[1] for pos in reads), 'the diag.extra read is not in create()')

        # kDiagExtra: one namespace-scope definition; every other use is inside create()
        defs = [m.start(1) for m in re.finditer(r'const\s+char\s*\*\s*const\s+(kDiagExtra)\s*=', code)]
        self.assertEqual(len(defs), 1, 'kDiagExtra must be defined exactly once')
        uses = [m.start() for m in re.finditer(r'\bkDiagExtra\b', code)]
        stray_names = [p for p in uses if p not in defs and not (create[0] <= p < create[1])]
        self.assertEqual(stray_names, [], 'kDiagExtra is used outside create()')

        # g_diag: exactly one namespace-scope declaration; every other use is inside create() or destroy()
        decl = [m.start(1) for m in G_DIAG_DECL.finditer(src)]
        self.assertEqual(len(decl), 1, 'expected exactly one declaration line: bool g_diag=false;')
        flags = [m.start() for m in re.finditer(r'\bg_diag\b', code)]
        stray = [p for p in flags if p not in decl
                 and not (create[0] <= p < create[1])
                 and not (destroy[0] <= p < destroy[1])]
        self.assertEqual(stray, [], 'g_diag is used outside create() and destroy()')

    def test_destroy_starts_and_spawns_nothing(self):
        src = current_text(PLUGIN)
        body = function_text(src, 'destroy')
        self.assertIsNotNone(body, 'destroy() not found')
        if body is None:
            return
        code = mask(body)
        for forbidden in ['spawn(', 'launchService(', 'restartService(', 'pthread_create(', 'sleep(']:
            with self.subTest(call=forbidden):
                self.assertNotIn(forbidden, code, f'destroy() must not call {forbidden}')

    def test_plugin_start_and_restart_functions_unchanged(self):
        base = base_text(PLUGIN)
        self.assertIsNotNone(base, f'{PLUGIN} not found in the baseline')
        current = current_text(PLUGIN)
        for name in PLUGIN_UNCHANGED_FUNCTIONS:
            with self.subTest(function=name):
                old = function_text(base, name)
                new = function_text(current, name)
                self.assertIsNotNone(old, f'{name} not found in the baseline')
                self.assertIsNotNone(new, f'{name} not found in the working copy')
                if old is None or new is None:
                    continue
                if normalize(old) != normalize(new):
                    diff = list(difflib.unified_diff(old.splitlines(), new.splitlines(), lineterm='', n=0))
                    self.fail(f'{name} differs from the baseline (first diff lines):\n' + '\n'.join(diff[:20]))

    def test_create_and_destroy_equal_baseline_without_diagnostics(self):
        base = base_text(PLUGIN)
        self.assertIsNotNone(base, f'{PLUGIN} not found in the baseline')
        current = current_text(PLUGIN)
        for name in ['create', 'destroy']:
            with self.subTest(function=name):
                old = function_text(base, name)
                new = function_text(current, name)
                self.assertIsNotNone(old, f'{name} not found in the baseline')
                self.assertIsNotNone(new, f'{name} not found in the working copy')
                if old is None or new is None:
                    continue
                old_n = normalize(drop_diag_statement_lines(old))
                new_n = normalize(drop_diag_statement_lines(new))
                if old_n != new_n:
                    diff = list(difflib.unified_diff(
                        drop_diag_statement_lines(old).splitlines(),
                        drop_diag_statement_lines(new).splitlines(), lineterm='', n=0))
                    self.fail(f'{name} differs from the baseline outside the diagnostic lines (first diff lines):\n'
                              + '\n'.join(diff[:20]))


if __name__ == '__main__':
    unittest.main(verbosity=2)

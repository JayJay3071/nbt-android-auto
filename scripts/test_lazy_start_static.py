# SPDX-License-Identifier: GPL-3.0-only
"""Static checks for the lazy.start marker in src/idrive/aa_entry_plugin.cpp.

Stdlib only. Paths are resolved from the script's own location, so it can be run from any working directory:
    python <repo>/scripts/test_lazy_start_static.py
Exit status 0 when all checks pass, 1 otherwise.

What is checked:
  - the plugin declares kLazyStart with the exact marker path and lazyStart() tests it with access(kLazyStart,F_OK)
  - in create(), the autostart pthread_create(...autostartThread...) sits only in the branch where lazyStart() is false
  - the guard classifier recognises the supported if/else shapes (self-test on code snippets)

The checks read the plugin source only. They do not depend on a git tag or on git, so they keep working as the plugin
evolves; a failing check means the marker logic no longer has the shape described above.
Nothing is written to the repository.
"""

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PLUGIN = ROOT / 'src' / 'idrive' / 'aa_entry_plugin.cpp'
MARKER_PATH = '/var/opt/hmi/data/rw/NbtAndroidAutoRT/lazy.start'

# string literals, character literals and comments; masked to blanks of the same length so positions stay valid
LITERAL_OR_COMMENT = re.compile(
    r'"(?:\\.|[^"\\\n])*"'
    r"|'(?:\\.|[^'\\\n])*'"
    r'|/\*.*?\*/'
    r'|//[^\n]*',
    re.S,
)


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


def find_function(src, name):
    """Raw text (signature and body) of the definition of `name`, or None. Declarations ending in ';' are skipped."""
    code = mask(src)
    pattern = re.compile(
        r'(?m)^[ \t]*(?:[\w:<>*&]+[ \t]+)+\**' + re.escape(name) + r'[ \t]*\([^;{]*\)[ \t\n]*\{'
    )
    match = pattern.search(code)
    if not match:
        return None
    open_index = match.end() - 1
    depth = 0
    for i in range(open_index, len(code)):
        if code[i] == '{':
            depth += 1
        elif code[i] == '}':
            depth -= 1
            if depth == 0:
                return src[match.start():i + 1]
    return None


def blocks_of(code):
    """Brace blocks of masked code: open/close positions, header text (whitespace removed), header start."""
    blocks, stack, last = [], [], -1
    for i, ch in enumerate(code):
        if ch == '{':
            stack.append((i, last + 1))
            last = i
        elif ch == '}':
            if stack:
                start, header_start = stack.pop()
                blocks.append({
                    'open': start,
                    'close': i,
                    'hstart': header_start,
                    'header': re.sub(r'\s+', '', code[header_start:start]),
                })
            last = i
        elif ch == ';':
            last = i
    return blocks


def autostart_calls(code):
    """Positions of pthread_create(...) calls that start autostartThread (code must be masked)."""
    positions = []
    for match in re.finditer(r'pthread_create\s*\(', code):
        end = code.find(';', match.start())
        if 'autostartThread' in code[match.start():end]:
            positions.append(match.start())
    return positions


def classify_call(code, pos, blocks):
    """'guarded'   the call is in the branch where lazyStart() is false (if(!lazyStart()) or else of if(lazyStart()))
       'unsafe'    the call is in the branch where the marker is present
       'unguarded' no lazyStart() branch decides for this call"""
    enclosing = sorted((b for b in blocks if b['open'] < pos < b['close']), key=lambda b: -b['open'])
    for block in enclosing:
        header = block['header']
        if header == 'if(!lazyStart())':
            return 'guarded'
        if header == 'if(lazyStart())':
            return 'unsafe'
        if header == 'else':
            j = block['hstart'] - 1
            while j >= 0 and code[j].isspace():
                j -= 1
            previous = next((b for b in blocks if b['close'] == j), None)
            if previous is None:
                return 'unguarded'
            if previous['header'] == 'if(lazyStart())':
                return 'guarded'
            if previous['header'] == 'if(!lazyStart())':
                return 'unsafe'
            return 'unguarded'
    return 'unguarded'


class LazyStartStaticTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.src = PLUGIN.read_text(encoding='utf-8', errors='replace')

    def test_marker_path_and_predicate(self):
        compact = re.sub(r'\s+', '', self.src)
        self.assertIn(f'kLazyStart="{MARKER_PATH}"', compact,
                      'kLazyStart must be declared with the exact marker path')
        predicate = find_function(self.src, 'lazyStart')
        self.assertIsNotNone(predicate, 'lazyStart() is not defined')
        self.assertIn('access(kLazyStart,F_OK)', re.sub(r'\s+', '', predicate),
                      'lazyStart() must test the marker with access(kLazyStart,F_OK)')

    def test_autostart_thread_only_when_marker_absent(self):
        create = find_function(self.src, 'create')
        self.assertIsNotNone(create, 'create() is not defined')
        code = mask(create)
        self.assertIn('lazyStart()', code, 'create() must consult lazyStart()')
        calls = autostart_calls(code)
        self.assertEqual(len(calls), 1,
                         'create() must contain exactly one pthread_create(...autostartThread...) call')
        blocks = blocks_of(code)
        for pos in calls:
            self.assertEqual(classify_call(code, pos, blocks), 'guarded',
                             'autostart pthread_create in create() is not inside the lazyStart()-false branch')

    def test_guard_classifier_on_snippets(self):
        call = 'pthread_create(&th,&at,autostartThread,0);'
        cases = {
            'guarded_if_not': ('void f(){ if(!lazyStart()){ ' + call + ' } }', 'guarded'),
            'guarded_else': ('void f(){ if(lazyStart()){ plog("x"); } else { ' + call + ' } }', 'guarded'),
            'unguarded': ('void f(){ ' + call + ' }', 'unguarded'),
            'unsafe_marker_branch': ('void f(){ if(lazyStart()){ ' + call + ' } }', 'unsafe'),
            'unsafe_else_of_not': ('void f(){ if(!lazyStart()){ plog("x"); } else { ' + call + ' } }', 'unsafe'),
        }
        for label, (snippet, expected) in cases.items():
            with self.subTest(case=label):
                code = mask(snippet)
                calls = autostart_calls(code)
                self.assertEqual(len(calls), 1)
                self.assertEqual(classify_call(code, calls[0], blocks_of(code)), expected)


if __name__ == '__main__':
    unittest.main(verbosity=2)

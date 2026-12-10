#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Copyright (c) 2026 the NBT Android Auto contributors
"""Static checks for the status text of the HMI page (docs/CARPLAY.md, "Status").

What they guard: the new status information (nbt_carplay's stage file, nbt_decoder's presented file, the carplay= /
picture= lines native_service adds) is used for the page's TEXT only. The picture can only appear once the page is in
front, so nothing that makes the page, its hold state or the decoder window appear may wait for the picture or the stage.
The behavioural tests are in scripts/carplay_test.py (stages, with a stage file), src/android_auto/test_native_status.c (the lines),
src/idrive/test_aa_status_text.cpp (*running and the text) and src/android_auto/decoder/test_decoder_presented.c (the file);
these checks read the sources and fail if a new use of the information appears where it would gate something.

  python -I -B scripts/test_status_isolation.py -v

Also checks that the generated text resources have the new ids in every language, in the padded copies of the full-screen
page, and that no existing id changed its number or the plugin's enum.
"""
import re
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def function_body(text, name):
    """The text of the C/C++ function whose definition starts a line with `name(` (up to its closing brace in column 0)."""
    m = re.search(r"^[A-Za-z_][^\n;]*\b%s\([^;{]*\)\s*\{" % re.escape(name), text, re.M)
    if not m:
        raise AssertionError("function %s not found" % name)
    end = text.index("\n}\n", m.end())
    return text[m.start():end + 3]


def lines_with(text, pattern):
    return [l for l in strip_comments(text).splitlines() if re.search(pattern, l)]


class DecoderDoesNotWaitForThePicture(unittest.TestCase):
    """nbt_decoder: the window, the display thread and the stream never read the presented marker."""

    def setUp(self):
        self.text = strip_comments(read("src/android_auto/decoder/nbt_decoder.c"))

    def test_window_and_display_code_do_not_mention_the_marker(self):
        for fn in ("window_policy", "session_running", "debug_interaction", "display_thread", "window_set",
                   "post_picture"):
            body = function_body(self.text, fn)
            self.assertNotRegex(body, r"presented|DEC_PRESENTED", fn + " must not depend on the presented marker")

    def test_marker_is_only_written_after_a_successful_present_and_reset_at_the_session_ends(self):
        users = [l.strip() for l in self.text.splitlines() if re.search(r"dec_presented_|presented_note|g_presented", l)]
        # the definition, the one note helper, the two present functions and four resets (the start of the program, before
        # and after a stream session, the end of the program) and nothing else
        notes = [l for l in users if "presented_note();" in l]
        resets = [l for l in users if "dec_presented_reset(" in l]
        self.assertEqual(len(notes), 2, users)
        self.assertEqual(len(resets), 4, users)
        for fn in ("car_present_surface", "car_present"):
            body = function_body(self.text, fn)
            self.assertRegex(body, r"if \(r >= 0\)\s*presented_note\(\);", fn)

    def test_nothing_reads_the_marker_in_the_decoder(self):
        self.assertNotIn("dec_presented_read", self.text)
        self.assertNotIn("dec_presented_parse", self.text)


class ServiceDecidesNothingFromTheStatusLines(unittest.TestCase):
    """native_service: the lines are written, never read back, never in a condition."""

    def setUp(self):
        self.text = strip_comments(read("src/android_auto/nbt_native_service.c"))

    def test_no_condition_uses_the_stage_or_the_picture(self):
        for l in lines_with(self.text, r"\bg_ns\b|\bns_lines\b|CP_STAGE_FILE|DEC_PRESENTED_FILE|cp_stage_|dec_presented_"):
            self.assertNotRegex(l, r"\b(if|while|for|return)\b", "a status line feeds a decision: " + l.strip())

    def test_stage_lines_come_only_from_the_status_functions_and_the_session_setup(self):
        report = function_body(self.text, "report")
        poll = function_body(self.text, "status_poll")
        self.assertIn("ns_lines(", report)
        self.assertIn("ns_lines(", poll)
        outside = self.text.replace(report, "").replace(poll, "")
        self.assertNotIn("ns_lines(", outside)
        # state= is untouched: running is still reported at the same two places, with the same text
        self.assertEqual(len(re.findall(r'report\("running", session\);', outside)), 2)
        self.assertIn('fprintf(f, "state=%s\\nphone=%d\\nsession=%u\\nreboot=%d\\nkind=%s\\n"', self.text)

    def test_the_decoder_decisions_do_not_see_them(self):
        for fn in ("keep_decoder", "decoder_ready"):
            body = function_body(self.text, fn)
            self.assertNotRegex(body, r"\bg_ns\b|ns_lines|CP_STAGE_FILE|DEC_PRESENTED_FILE|g_last_lines")


class PluginUsesThemForTheTextOnly(unittest.TestCase):
    def setUp(self):
        self.plugin = strip_comments(read("src/idrive/aa_entry_plugin.cpp"))
        self.header = strip_comments(read("src/idrive/aa_status_text.h"))

    def test_the_plugin_never_looks_at_the_new_lines(self):
        self.assertNotRegex(self.plugin, r"carplay=|carplay_age|picture=|aaCarplayText|aaStateValue|aaStateIs")

    def test_running_is_set_from_state_running_before_anything_else_is_read(self):
        body = function_body(self.header, "aaStatusText")
        sets = [m.start() for m in re.finditer(r"\*running\s*=", body)]
        self.assertEqual(len(sets), 1, "*running is assigned in exactly one place")
        guard = body.index('strstr(buf,"state=running")')
        self.assertLess(guard, sets[0])
        self.assertLess(sets[0], body.index("kind=carplay"))
        self.assertLess(sets[0], body.index("aaCarplayText("))
        self.assertLess(sets[0], body.index("picture="))
        self.assertNotRegex(self.header, r"\brunning\s*=(?!=)[^;]*(stage|picture|age)")

    def test_the_text_is_all_the_status_does(self):
        body = function_body(self.plugin, "readStatus")
        self.assertIn("aaStatusText(buf,running)", body)
        self.assertEqual(len(re.findall(r"running", body)), 3)   # the parameter, its reset, the call


class Receiver(unittest.TestCase):
    def test_nothing_in_nbt_carplay_reads_the_stage_file(self):
        for path in sorted((ROOT / "src/carplay").glob("*.c")):
            if path.name.startswith("test_"):
                continue
            text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
            self.assertNotRegex(text, r"cp_stage_read|cp_stage_parse|CP_STAGE_FILE\s*,\s*\"r", path.name)
        # the stage variables live in the stage helpers, the verify that makes a session current and the end of a session
        text = strip_comments(read("src/carplay/cp_airplay.c"))
        rest = text
        for fn in ("stage_show_locked", "stage_note_locked", "stage_forward_locked", "pair_verify", "session_thread",
                   "session_end"):
            rest = rest.replace(function_body(text, fn), "")
        self.assertEqual(lines_with(rest, r"g_stage_shown|g_stage_owner").__len__(), 2,   # their two definitions
                         lines_with(rest, r"g_stage_shown|g_stage_owner"))

    def test_stage_writes_hold_the_session_lock_but_not_the_stream_lock(self):
        text = strip_comments(read("src/carplay/cp_airplay.c"))
        for fn in ("airplay_stage_link", "airplay_stage_screen"):
            body = function_body(text, fn)
            self.assertIn("pthread_mutex_lock(&g_m)", body)
            self.assertNotIn("g_streams", body, fn + " is called from the screen thread: it may not take g_streams")


class TextResources(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        subprocess.run([sys.executable, "-I", "-B", str(ROOT / "src/idrive/make_aa_entry_resources.py"), cls.tmp.name],
                       check=True, stdout=subprocess.DEVNULL)
        cls.texts = {}
        with zipfile.ZipFile(Path(cls.tmp.name) / "NbtAndroidAuto_ALL_Texts.zip") as z:
            for name in z.namelist():
                cls.texts[name] = dict(l.split("=", 1) for l in z.read(name).decode("utf-8").splitlines() if "=" in l)
        cls.header = read("src/idrive/aa_status_text.h")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def enum_value(self, name):
        return int(re.search(r"\b%s\s*=\s*(\d+)" % name, self.header).group(1))

    def test_ids_in_the_header_exist_in_every_language(self):
        self.assertEqual(len(self.texts), 10)
        ids = [self.enum_value(n) for n in ("kTxtConnecting", "kTxtPicture", "kHoldPadConnecting", "kHoldPadPicture")]
        self.assertEqual(ids, [47, 48, 80, 81])
        for lang, texts in self.texts.items():
            for i in ids:
                self.assertTrue(texts.get(str(i)), "%s: text %d missing" % (lang, i))

    def test_padded_copies_follow_the_text_like_the_old_ones(self):
        for lang, texts in self.texts.items():
            self.assertEqual(texts["80"], " " * 30 + texts["47"], lang)
            self.assertEqual(texts["81"], " " * 30 + texts["48"], lang)
            for base, pad in zip((2, 3, 4, 5, 6, 7, 8, 9, 46), range(70, 79)):   # unchanged: the old mapping
                self.assertEqual(texts[str(pad)], " " * 30 + texts[str(base)].strip(), lang)

    def test_old_ids_and_the_connected_text_are_unchanged(self):
        en = self.texts["en-UK.txt"]
        self.assertEqual(en["5"], "Device connected")
        self.assertEqual(en["6"], "Reconnect the phone")
        self.assertEqual(en["46"], "Please restart the system")
        self.assertEqual(en["79"], " " * 30 + "CarPlay / Android Auto Settings.")
        for ident, want in (("kTxtConnectUsb", 2), ("kTxtNoPhone", 3), ("kTxtStarting", 4), ("kTxtRunning", 5),
                            ("kTxtReplug", 6), ("kTxtUnsupported", 7), ("kTxtServiceDown", 8), ("kTxtSeveral", 9),
                            ("kTxtReboot", 46)):
            self.assertEqual(self.enum_value(ident), want, ident)

    def test_lines_fit_the_page(self):
        for lang, texts in self.texts.items():
            for i in ("47", "48"):
                self.assertLessEqual(len(texts[i]), 25, "%s %s" % (lang, i))


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
"""Tests for what install() does with a gateway address that the search found, and for the rollback of the gateway file.

    python3 -I -B scripts/test_installer_gateway.py -v

No network, no SSH, no head unit, no HSFZ or UDP traffic: the head unit is a fake that keeps its files in a dict, the
search (find_gateway) and the restart (reset_head_unit) are replaced by recorders, the terminal and the dialog are
fakes. A found address is stored only after an explicit yes (GUI: yes/no dialog with no as the default; CLI: the
"[yes/no]" question, end of input = no); a typed address (--gateway, the Gateway field) counts as explicit; a failed
write or read-back restores the previous content of the file (or removes a file that did not exist).

NBT_INSTALLER_FILE=<path> runs the same tests against another revision of the installer (a negative control); the
tests then call install() without the confirmation argument if that revision has none.
"""
import builtins
import getpass
import hashlib
import importlib.util
import inspect
import json
import os
import re
import sys
import tempfile
import threading
import unittest
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from types import SimpleNamespace

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


inst = load("nbt_aa_installer_under_test",
            os.environ.get("NBT_INSTALLER_FILE") or os.path.join(ROOT, "installer", "nbt_aa_installer.py"))
RT, PLUGIN = inst.RT_DIR, inst.PLUGIN_DIR
GATEWAY = RT + "/gateway"
FOUND = "169.254.7.7"
ACCEPTS_CONFIRM = "confirm_gateway" in inspect.signature(inst.install).parameters

FILES = [  # source name, target, mode, content
    ("rt/native_service", RT + "/native_service", "700", b"service binary " * 40),
    ("rt/boot.sh", RT + "/boot.sh", "700", b"#!/bin/sh\necho boot\n"),
    ("rt/nbt_reset", RT + "/nbt_reset", "700", b"reset tool"),
    ("plugin/libNbtAndroidAuto.so", PLUGIN + "/libNbtAndroidAuto.so", "755", b"plugin library"),
    ("plugin/NbtAndroidAuto.xml", PLUGIN + "/NbtAndroidAuto.xml", "644",
     b'<pluginApp applicationType="OnlineServices" text="CarPlay / Android Auto"/>'),
    ("plugin/NbtAndroidAuto.manifest", PLUGIN + "/NbtAndroidAuto.manifest", "644", b"plugin manifest"),
]


def write_package(directory):
    entries = []
    for source, target, mode, data in FILES:
        path = Path(directory) / source
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        entries.append({"source": source, "target": target, "mode": mode, "size": len(data),
                        "sha256": hashlib.sha256(data).hexdigest()})
    (Path(directory) / "manifest.json").write_text(json.dumps({"version": "2026.12.08", "files": entries}),
                                                   encoding="utf-8")


class FakeNbt:
    """A head unit that keeps files in a dict. Unknown commands fail the test, so nothing is silently ignored."""
    put = inst.Nbt.put      # the real atomic write: tmp file, read back, compare, chmod, rename

    def __init__(self, files=None):
        self.files = dict(files or {})
        self.files.setdefault("/opt/mm/bin/NmeCmdLine", b"x")
        self.files.setdefault("/opt/mm/lib/cinemo/cinemo_classes.xml", b"x")
        self.dirs = {"/var/opt/hmi/data/rw"}
        self.commands = []
        self.writes = []                # targets in the order they were renamed into place
        self.damage = {}                # target -> bytes: what the "disk" holds after the rename
        self.fail_put = set()           # targets whose cat > tmp fails
        self.client = SimpleNamespace(get_transport=lambda: SimpleNamespace(getpeername=lambda: ("169.254.199.99", 22)))

    def exists(self, path):
        return path in self.files or path in self.dirs

    def run(self, command, stdin=b"", timeout=120, check=True):
        self.commands.append(command)
        paths = re.findall(r"'([^']*)'", command)
        code, out = 0, b""
        if command.startswith("uname -s"):
            out = b"QNX\nx86pc\n6.5.0\n"
        elif command.startswith("echo \"@date"):
            out = b"@year 2026\n"
        elif command.startswith("cat > '"):
            if paths[0][:-4] in self.fail_put:
                code = 1
            else:
                self.files[paths[0]] = bytes(stdin)
        elif command.startswith("cat '"):
            if paths[0] in self.files:
                out = self.files[paths[0]]
            else:
                code = 1
        elif command.startswith("chmod ") and " && mv " in command:
            tmp, target = paths[0], paths[-1]
            self.files[target] = self.damage.get(target, self.files.pop(tmp))
            self.files.pop(tmp, None)
            self.writes.append(target)
        elif command.startswith("test -d") and " -o " in command:
            code = 1
        elif command.startswith("test -f") and "||" in command:
            self.files.setdefault(paths[0], b"100\n")
        elif command.startswith("test -s"):
            code = 0 if self.files.get(paths[0]) else 1
        elif command.startswith("test -"):
            code = 0 if self.exists(paths[0]) else 1
        elif command.startswith("mkdir -p"):
            self.dirs.update(paths)
        elif command.startswith("echo '") and command.endswith("/VERSION'"):
            self.files[paths[1]] = paths[0].encode() + bytes([10])
            self.writes.append(paths[1])
        elif command.startswith("touch") or command.startswith("chmod 700") or command.startswith("ls -l"):
            pass
        elif command.startswith("rm -f"):
            for path in paths:
                self.files.pop(path, None)
        else:
            raise AssertionError("fake head unit: unexpected command " + command)
        if check and code != 0:
            raise inst.InstallError("Command failed (%d): %s" % (code, command))
        return code, out, b""


class Recorder:
    """find_gateway() stand-in: nothing is sent; remembers the hosts it was asked about."""
    def __init__(self, answer):
        self.answer, self.hosts = answer, []

    def __call__(self, host, timeout=3.0):
        self.hosts.append(host)
        return self.answer


class FlakyNbt(FakeNbt):
    """The gateway file is damaged once after its rename (a bad disk write), or rollback writes fail afterwards."""
    def __init__(self, files=None, damage_once=None, fail_after_first=False):
        super().__init__(files)
        self.damage_once = damage_once          # bytes the file holds right after the first rename
        self.fail_after_first = fail_after_first
        self.gateway_renames = 0

    def run(self, command, stdin=b"", timeout=120, check=True):
        if command.startswith("chmod ") and " && mv " in command and command.endswith("'%s'" % GATEWAY):
            self.gateway_renames += 1
            if self.gateway_renames == 1 and self.damage_once is not None:
                self.damage[GATEWAY] = self.damage_once
            else:
                self.damage.pop(GATEWAY, None)
        if self.gateway_renames >= 1 and self.fail_after_first and command.startswith("cat > '" + GATEWAY):
            if check:
                raise inst.InstallError("Command failed (1): " + command)
            return 1, b"", b""
        return super().run(command, stdin, timeout, check)


class Case(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        write_package(Path(self.tmp.name) / "payload")
        self.saved = (inst.PAYLOAD_OVERRIDE, inst.find_gateway)
        inst.PAYLOAD_OVERRIDE = str(Path(self.tmp.name) / "payload")
        self.search = Recorder(FOUND)
        inst.find_gateway = self.search
        self.addCleanup(self.restore)
        self.lines = []
        self.asked = []

    def restore(self):
        inst.PAYLOAD_OVERRIDE, inst.find_gateway = self.saved

    def log(self, text):
        self.lines.append(str(text))

    def confirm(self, answer):
        def ask(address):
            self.asked.append((address, len(self.nbt.writes)))     # how many files were written when asked
            return answer
        return ask

    def run_install(self, nbt, gateway="", confirm="absent"):
        self.nbt = nbt
        if ACCEPTS_CONFIRM and confirm != "absent":
            inst.install(nbt, self.log, "", gateway, confirm)
        else:
            inst.install(nbt, self.log, "", gateway)
        return nbt

    def no_tmp_left(self, nbt):
        self.assertNotIn(GATEWAY + ".tmp", nbt.files)


class FoundAddress(Case):
    def test_without_a_confirmation_callback_a_found_address_is_not_stored(self):
        nbt = self.run_install(FakeNbt())
        self.assertNotIn(GATEWAY, nbt.files)
        self.assertEqual(self.search.hosts, ["169.254.199.99"])          # it is still searched and shown
        self.assertTrue(any(inst.tr("gateway_not_stored") % FOUND == line for line in self.lines))

    def test_a_no_does_not_store_it(self):
        nbt = self.run_install(FakeNbt(), confirm=self.confirm(False))
        self.assertNotIn(GATEWAY, nbt.files)
        self.assertEqual([a for a, _ in self.asked], [FOUND])
        self.assertTrue(any(inst.tr("gateway_not_stored") % FOUND == line for line in self.lines))
        self.assertIn(RT + "/VERSION", nbt.files)                          # the install itself still completes

    def test_a_yes_stores_and_verifies_it(self):
        nbt = self.run_install(FakeNbt(), confirm=self.confirm(True))
        self.assertEqual(nbt.files[GATEWAY], FOUND.encode() + b"\n")
        self.assertEqual([a for a, _ in self.asked], [FOUND])
        self.no_tmp_left(nbt)
        self.assertTrue(any(inst.tr("gateway_found") % FOUND == line for line in self.lines))
        self.assertGreaterEqual(nbt.commands.count("cat '%s'" % GATEWAY), 1)        # the file itself was read back

    def test_the_question_comes_before_the_first_file_is_written(self):
        self.run_install(FakeNbt(), confirm=self.confirm(False))
        self.assertEqual(self.asked, [(FOUND, 0)])

    def test_a_stored_address_is_kept_without_a_search_or_a_question(self):
        nbt = self.run_install(FakeNbt({GATEWAY: b"169.254.9.9\n"}), confirm=self.confirm(True))
        self.assertEqual(nbt.files[GATEWAY], b"169.254.9.9\n")
        self.assertEqual((self.search.hosts, self.asked), ([], []))

    def test_an_empty_stored_file_counts_as_none_and_a_no_leaves_it_empty(self):
        nbt = self.run_install(FakeNbt({GATEWAY: b""}), confirm=self.confirm(False))
        self.assertEqual(nbt.files[GATEWAY], b"")
        self.assertEqual([a for a, _ in self.asked], [FOUND])

    def test_nothing_found_asks_nothing_and_writes_nothing(self):
        inst.find_gateway = self.search = Recorder(None)
        nbt = self.run_install(FakeNbt(), confirm=self.confirm(True))
        self.assertNotIn(GATEWAY, nbt.files)
        self.assertEqual(self.asked, [])
        self.assertTrue(any(inst.tr("gateway_missing") == line for line in self.lines))


class TypedAddress(Case):
    def test_a_typed_address_is_stored_without_a_question_or_a_search(self):
        nbt = self.run_install(FakeNbt(), gateway="169.254.1.2", confirm=self.confirm(False))
        self.assertEqual(nbt.files[GATEWAY], b"169.254.1.2\n")
        self.assertEqual((self.search.hosts, self.asked), ([], []))
        self.assertTrue(any(inst.tr("gateway_stored") % "169.254.1.2" == line for line in self.lines))

    def test_a_typed_address_replaces_a_stored_one(self):
        nbt = self.run_install(FakeNbt({GATEWAY: b"169.254.9.9\n"}), gateway="169.254.1.2")
        self.assertEqual(nbt.files[GATEWAY], b"169.254.1.2\n")


class Rollback(Case):
    def fails(self, nbt, gateway="169.254.1.2", confirm="absent"):
        with self.assertRaises(inst.InstallError) as caught:
            self.run_install(nbt, gateway, confirm)
        self.assertNotIn(RT + "/VERSION", nbt.files)                     # reported as failure: no VERSION
        return str(caught.exception)

    def test_write_failure_keeps_the_previous_content(self):
        nbt = FakeNbt({GATEWAY: b"169.254.9.9\n"})
        nbt.fail_put.add(GATEWAY)
        self.fails(nbt)
        self.assertEqual(nbt.files[GATEWAY], b"169.254.9.9\n")
        self.no_tmp_left(nbt)

    def test_write_failure_leaves_an_absent_file_absent(self):
        nbt = FakeNbt()
        nbt.fail_put.add(GATEWAY)
        self.fails(nbt)
        self.assertNotIn(GATEWAY, nbt.files)
        self.no_tmp_left(nbt)

    def test_a_bad_result_after_the_rename_restores_the_previous_content(self):
        nbt = FlakyNbt({GATEWAY: b"169.254.9.9\n"}, damage_once=b"169.254.1\n")
        message = self.fails(nbt)
        self.assertEqual(nbt.files[GATEWAY], b"169.254.9.9\n")
        self.assertIn(inst.tr("gateway_write_failed") % ("Read-back mismatch: " + GATEWAY, GATEWAY), message)

    def test_a_bad_result_after_the_rename_removes_a_file_that_did_not_exist(self):
        nbt = FlakyNbt(damage_once=b"garbage")
        self.fails(nbt)
        self.assertNotIn(GATEWAY, nbt.files)
        self.no_tmp_left(nbt)

    def test_a_bad_result_restores_an_empty_previous_file_as_empty(self):
        nbt = FlakyNbt({GATEWAY: b""}, damage_once=b"garbage")
        self.fails(nbt, gateway="", confirm=self.confirm(True))
        self.assertEqual(nbt.files[GATEWAY], b"")

    def test_a_failed_rollback_is_reported_as_such(self):
        nbt = FlakyNbt({GATEWAY: b"169.254.9.9\n"}, damage_once=b"garbage", fail_after_first=True)
        message = self.fails(nbt)
        self.assertIn(inst.tr("gateway_rollback_failed").split("%s")[0], message)
        self.assertIn(GATEWAY, message)

    def test_a_confirmed_found_address_that_fails_to_write_is_a_failure_too(self):
        nbt = FakeNbt()
        nbt.fail_put.add(GATEWAY)
        self.fails(nbt, gateway="", confirm=self.confirm(True))
        self.assertNotIn(GATEWAY, nbt.files)

    def test_nothing_else_of_the_install_is_undone(self):
        nbt = FakeNbt()
        nbt.fail_put.add(GATEWAY)
        self.fails(nbt)
        self.assertIn(RT + "/native_service", nbt.files)        # the files before it stay: VERSION is what is missing


class CommandLine(Case):
    """run_cli("install") with a fake terminal and a fake connection."""
    def run_cli(self, answers, gateway=""):
        nbt = FakeNbt()
        saved = (inst.paramiko, inst.Nbt, getpass.getpass, builtins.input)
        replies = iter(answers)

        def fake_input(prompt=""):
            try:
                reply = next(replies)
            except StopIteration:
                raise EOFError
            if isinstance(reply, BaseException):
                raise reply
            return reply
        inst.paramiko, inst.Nbt = object(), lambda *a, **k: nbt
        nbt.close = lambda: None
        getpass.getpass, builtins.input = lambda prompt="": "secret", fake_input
        args = SimpleNamespace(cli="install", gateway=gateway, key=None, user="root", host="169.254.199.99", port=22,
                               root="")
        try:
            with redirect_stdout(StringIO()):
                inst.run_cli(args)
        finally:
            inst.paramiko, inst.Nbt, getpass.getpass, builtins.input = saved
        return nbt

    def test_end_of_input_is_no(self):
        self.assertNotIn(GATEWAY, self.run_cli([EOFError()]).files)

    def test_no_input_at_all_is_no(self):
        self.assertNotIn(GATEWAY, self.run_cli([]).files)

    def test_no_and_anything_but_yes_is_no(self):
        for reply in ("no", "n", "", "maybe", "nein"):
            self.assertNotIn(GATEWAY, self.run_cli([reply]).files, reply)

    def test_yes_stores_it(self):
        for reply in ("yes", "y", "ja", " YES "):
            self.assertEqual(self.run_cli([reply]).files[GATEWAY], FOUND.encode() + b"\n", reply)

    def test_the_gateway_option_is_explicit_and_asks_nothing(self):
        nbt = self.run_cli([AssertionError("must not be asked")], gateway="169.254.1.2")
        self.assertEqual(nbt.files[GATEWAY], b"169.254.1.2\n")


class WindowStructure(unittest.TestCase):
    """The dialog helpers with a fake messagebox, and the wiring in run_gui() read from its source (no window)."""
    NEEDS = ("ask_gateway_dialog", "gui_gateway_confirm")

    def setUp(self):
        if not all(hasattr(inst, name) for name in self.NEEDS):
            self.skipTest("this revision has no dialog helpers")

    def box(self, result=True, error=None):
        calls = []

        def askyesno(title, text, **kwargs):
            calls.append((title, text, kwargs))
            if error:
                raise error
            return result
        return SimpleNamespace(askyesno=askyesno, NO="no", YES="yes", calls=calls)

    def test_the_dialog_defaults_to_no_and_names_the_address(self):
        box, answer = self.box(True), {"event": threading.Event(), "value": False}
        inst.ask_gateway_dialog(box, FOUND, answer)
        self.assertEqual(box.calls[0][2], {"default": "no"})
        self.assertIn(FOUND, box.calls[0][1])
        self.assertTrue(answer["event"].is_set())
        self.assertTrue(answer["value"])

    def test_no_closing_and_errors_are_no_and_always_release_the_install_thread(self):
        for result, error in ((False, None), (None, None), ("yes", None), (True, RuntimeError("no display"))):
            answer = {"event": threading.Event(), "value": True}
            inst.ask_gateway_dialog(self.box(result, error), FOUND, answer)
            self.assertFalse(answer["value"], (result, error))
            self.assertTrue(answer["event"].is_set())

    def test_the_install_thread_waits_for_the_window_thread(self):
        queue_ = []
        confirm = inst.gui_gateway_confirm(queue_.append)
        result = []
        worker = threading.Thread(target=lambda: result.append(confirm(FOUND)))
        worker.start()
        while not queue_:
            worker.join(0.01)
        self.assertEqual(result, [])                       # still waiting for the answer
        marker, address, answer = queue_[0]
        self.assertEqual((marker, address), ("\0askgateway", FOUND))
        inst.ask_gateway_dialog(self.box(True), address, answer)
        worker.join(5)
        self.assertEqual(result, [True])

    def test_run_gui_passes_the_confirmation_to_install_and_the_window_answers_the_question(self):
        source = inspect.getsource(inst.run_gui)
        self.assertIn("install(nbt, log, args.root, gateway, gui_gateway_confirm(messages.put))", source)
        self.assertIn("isinstance(item, tuple)", source)
        self.assertIn("ask_gateway_dialog(messagebox, item[1], item[2])", source)

    def test_run_cli_passes_the_terminal_question_to_install(self):
        self.assertIn("lambda address: cli_confirm(tr('gateway_confirm') % address)", inspect.getsource(inst.run_cli))


class RestartPath(unittest.TestCase):
    """"Restart NBT" from the computer may use a found address for this run, and never stores it."""
    def test_a_found_address_is_used_once_and_nothing_is_written(self):
        saved = (inst.find_gateway, inst.reset_head_unit)
        sent = []
        inst.find_gateway = Recorder(FOUND)
        inst.reset_head_unit = lambda gateway, timeout=5.0: sent.append(gateway)
        try:
            inst.restart("169.254.199.99", lambda text: None, "", lambda: self.fail("stored() must not be asked"))
        finally:
            inst.find_gateway, inst.reset_head_unit = saved
        self.assertEqual(sent, [FOUND])        # restart() has no connection to the head unit: it cannot write there


if __name__ == "__main__":
    unittest.main()

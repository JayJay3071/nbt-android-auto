# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
"""Tests for how installer/nbt_aa_installer.py starts a head unit restart: confirmation, error reporting, bounds.

    python3 -I -B scripts/test_installer_restart.py -v

No network, no SSH, no head unit. reset_head_unit() and find_gateway() are replaced by recorders, or (for the outcome
tests) socket.create_connection by a scripted fake, so nothing is ever sent. The restart message itself is not
examined here; only WHEN it can be sent and how its result is reported.
"""
import ast
import builtins
import importlib.util
import io
import os
import struct
import sys
import threading
import unittest
from contextlib import redirect_stdout
from types import SimpleNamespace

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(os.path.dirname(HERE), "installer", "nbt_aa_installer.py")
spec = importlib.util.spec_from_file_location("nbt_aa_installer", SOURCE)
inst = importlib.util.module_from_spec(spec)
sys.modules["nbt_aa_installer"] = inst
spec.loader.exec_module(inst)

TREE = ast.parse(open(SOURCE, encoding="utf-8").read())


class Functions(dict):
    """Every function (also nested ones): name -> first node; .all() lists every node (names repeat, e.g. work())."""

    def __init__(self, tree):
        super().__init__()
        self.nodes = [n for n in ast.walk(tree) if isinstance(n, ast.FunctionDef)]
        for n in reversed(self.nodes):
            self[n.name] = n

    def all(self):
        return [(n.name, n) for n in self.nodes]


def functions(tree):
    return Functions(tree)


def own_nodes(node):
    """The nodes of a function's own body, not those of functions defined inside it."""
    stack = list(ast.iter_child_nodes(node))
    while stack:
        n = stack.pop()
        yield n
        if not isinstance(n, ast.FunctionDef):
            stack.extend(ast.iter_child_nodes(n))


def called_names(node):
    names = []
    for n in own_nodes(node):
        if isinstance(n, ast.Call):
            f = n.func
            names.append(f.id if isinstance(f, ast.Name) else f.attr if isinstance(f, ast.Attribute) else "?")
    return names


class Recorder:
    def __init__(self):
        self.sent = []
        self.searched = []

    def reset(self, gateway, timeout=5.0):
        self.sent.append(gateway)

    def find(self, host, timeout=3.0):
        self.searched.append(host)
        return None


class Patched(unittest.TestCase):
    def setUp(self):
        self.rec = Recorder()
        self._saved = (inst.reset_head_unit, inst.find_gateway, inst.paramiko)
        inst.reset_head_unit = self.rec.reset
        inst.find_gateway = self.rec.find
        inst.paramiko = None
        self.addCleanup(self.restore)

    def restore(self):
        inst.reset_head_unit, inst.find_gateway, inst.paramiko = self._saved

    def cli(self, answer):
        """run_cli for --cli restart with the given terminal answer (None = end of input)."""
        args = SimpleNamespace(cli="restart", host="169.254.199.99", port=22, user="root", key=None, root="",
                               gateway="169.254.200.1", output=None)

        def fake_input(prompt=""):
            if answer is None:
                raise EOFError
            return answer

        saved = builtins.input
        builtins.input = fake_input
        out = io.StringIO()
        try:
            with redirect_stdout(out):
                inst.run_cli(args)
        finally:
            builtins.input = saved
        return out.getvalue()


class CliConfirmation(Patched):
    def test_declined_answers_send_nothing_and_exit_nonzero(self):
        for answer in ("", "n", "no", "nein", "maybe", " ", None):
            self.rec.sent.clear()
            with self.assertRaises(SystemExit) as caught:
                self.cli(answer)
            self.assertNotEqual(caught.exception.code, 0, answer)
            self.assertTrue(caught.exception.code, answer)      # a message (str) or a nonzero status
            self.assertEqual(self.rec.sent, [], "restart sent after answer %r" % (answer,))

    def test_yes_sends_exactly_one_restart_to_the_given_gateway(self):
        for answer in ("y", "yes", "YES", "j", "ja"):
            self.rec.sent.clear()
            self.cli(answer)
            self.assertEqual(self.rec.sent, ["169.254.200.1"], answer)

    def test_there_is_no_option_that_skips_the_question(self):
        parser_source = open(SOURCE, encoding="utf-8").read()
        for flag in ("--yes", "--force", "--assume-yes", "'-y'"):
            self.assertNotIn(flag, parser_source)

    def test_the_question_exists_in_both_languages_and_is_printed(self):
        self.assertEqual(len(inst.T["confirm_restart"]), 2)
        saved = builtins.input
        builtins.input = lambda prompt="": "no"
        try:
            with redirect_stdout(io.StringIO()) as out:
                self.assertFalse(inst.cli_confirm(inst.tr("confirm_restart")))
        finally:
            builtins.input = saved
        self.assertIn(inst.tr("confirm_restart"), out.getvalue())


class EveryPathThatCanRestart(unittest.TestCase):
    """Structural guard: the list of callers is fixed. A new caller fails here until it is reviewed."""

    def test_reset_head_unit_is_only_called_from_restart(self):
        for name, node in functions(TREE).all():
            if name not in ("restart", "send"):         # send() is restart()'s helper thread body
                self.assertNotIn("reset_head_unit", called_names(node), name)

    def test_restart_is_only_called_from_the_cli_branch_and_the_gui_worker(self):
        callers = sorted(set(name for name, node in functions(TREE).all()
                             if name != "restart" and "restart" in called_names(node)))
        self.assertEqual(callers, ["run_cli", "work"])

    def test_cli_asks_before_it_restarts(self):
        run_cli = functions(TREE)["run_cli"]
        branch = next(n for n in run_cli.body if isinstance(n, ast.If) and "'restart'" in ast.dump(n.test))
        calls = sorted((n.lineno, n.col_offset, n.func.id) for n in own_nodes(branch)
                       if isinstance(n, ast.Call) and isinstance(n.func, ast.Name))
        order = [c[2] for c in calls]
        self.assertIn("cli_confirm", order)
        self.assertLess(order.index("cli_confirm"), order.index("restart"))

    def test_install_and_uninstall_never_restart_by_themselves(self):
        fns = functions(TREE)
        for name in ("install", "uninstall", "save_logs", "load_manifest"):
            self.assertNotIn("restart", called_names(fns[name]))
            self.assertNotIn("reset_head_unit", called_names(fns[name]))

    def test_every_gui_route_to_a_restart_is_behind_a_yes_no_dialog(self):
        gui = functions(TREE)["run_gui"]
        # start('restart') appears only in do_restart and in the queue pump (the question after install / uninstall)
        sites = []
        for fn in [n for n in ast.walk(gui) if isinstance(n, ast.FunctionDef)]:
            for n in own_nodes(fn):
                if (isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id == "start"
                        and n.args and isinstance(n.args[0], ast.Constant) and n.args[0].value == "restart"):
                    sites.append(fn.name)
        self.assertEqual(sorted(set(sites)), ["do_restart", "pump"])
        for name in ("do_restart", "pump"):
            node = [n for n in ast.walk(gui) if isinstance(n, ast.FunctionDef) and n.name == name][0]
            self.assertIn("askyesno", called_names(node), name)
        # no button runs the restart directly
        text = open(SOURCE, encoding="utf-8").read()
        self.assertNotIn("lambda: start('restart')", text)

    def test_the_only_install_time_question_about_restart_is_a_dialog_request(self):
        works = [n for name, n in functions(TREE).all() if name == "work"]
        self.assertTrue(any("'ask_restart'" in ast.dump(w) for w in works))


class Outcomes(Patched):
    """A failed restart is an error, never a success message."""

    def test_error_from_the_reset_is_raised_and_done_is_not_logged(self):
        def failing(gateway, timeout=5.0):
            raise inst.InstallError("refused")

        inst.reset_head_unit = failing
        lines = []
        with self.assertRaises(inst.InstallError):
            inst.restart("h", lines.append, "169.254.200.1")
        self.assertNotIn(inst.tr("done_restart"), lines)

    def test_unexpected_exception_is_not_swallowed(self):
        def failing(gateway, timeout=5.0):
            raise RuntimeError("boom")

        inst.reset_head_unit = failing
        with self.assertRaises(RuntimeError):
            inst.restart("h", lambda t: None, "169.254.200.1")

    def test_success_logs_done_once_after_the_send(self):
        lines = []
        inst.restart("h", lines.append, "169.254.200.1")
        self.assertEqual(self.rec.sent, ["169.254.200.1"])
        self.assertEqual(lines.count(inst.tr("done_restart")), 1)
        self.assertEqual(lines[-1], inst.tr("done_restart"))

    def test_no_gateway_at_all_is_an_error_and_sends_nothing(self):
        with self.assertRaises(inst.InstallError):
            inst.restart("h", lambda t: None, "", lambda: "")
        self.assertEqual(self.rec.sent, [])

    def test_answer_that_never_completes_is_reported_as_unknown_not_success(self):
        release = threading.Event()

        def hanging(gateway, timeout=5.0):
            release.wait(10)

        inst.reset_head_unit = hanging
        lines = []
        try:
            with self.assertRaises(inst.InstallError) as caught:
                inst.restart("h", lines.append, "169.254.200.1", deadline=0.2)
        finally:
            release.set()
        self.assertIn("169.254.200.1", str(caught.exception))
        self.assertEqual(str(caught.exception), inst.tr("restart_timeout") % ("169.254.200.1", 0))
        self.assertNotIn(inst.tr("done_restart"), lines)


class FakeSocket:
    """Scripted gateway: replays bytes, remembers nothing is real."""

    def __init__(self, data, drip=False):
        self.data, self.drip = data, drip

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False

    def settimeout(self, t):
        pass

    def sendall(self, data):
        pass

    def recv(self, count):
        chunk, self.data = self.data[:count], self.data[count:]
        return chunk


def frame(control, body):
    return struct.pack(">IH", len(body), control) + body


class ReportedResults(unittest.TestCase):
    """What reset_head_unit() reports for what the gateway side does (scripted, no network)."""

    def run_with(self, data=None, error=None):
        saved = inst.socket.create_connection

        def fake(address, timeout=None):
            if error:
                raise error
            return FakeSocket(data)

        inst.socket.create_connection = fake
        try:
            return inst.reset_head_unit("169.254.200.1")
        finally:
            inst.socket.create_connection = saved

    def test_accepted_returns(self):
        self.assertIsNone(self.run_with(frame(2, b"\x00\x00") + frame(0x0001, b"\xf4\x63\x51\x01")))

    def test_refusal_is_an_error_that_names_the_code(self):
        with self.assertRaises(inst.InstallError) as caught:
            self.run_with(frame(0x0001, b"\xf4\x63\x7f\x11\x22"))
        self.assertIn("22", str(caught.exception))

    def test_connection_closed_without_an_answer_is_an_error(self):
        with self.assertRaises(inst.InstallError):
            self.run_with(b"")

    def test_unreachable_gateway_is_an_error(self):
        with self.assertRaises(inst.InstallError):
            self.run_with(error=OSError("no route"))

    def test_only_unrelated_answers_is_an_error(self):
        with self.assertRaises(inst.InstallError):
            self.run_with(frame(0x0001, b"\xf4\x63\x62\xf1\x90") * 3)


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# Required Notice: Copyright (c) 2026 the NBT Android Auto contributors
"""Tests for the steps of scripts/build_all.py and the checklist of scripts/local_setup.py.

    python3 -I -B scripts/test_build_all_modes.py -v

No SDK, no network, no car: the toolchain checks, the build, the payload step and the head unit are fakes. They check
which private files a run needs (a compile-only run needs no PEM files and no password), that --install calls the
installer's real install() signature, and that --install never restarts the head unit by itself.
"""
import contextlib
import inspect
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "installer"))
import build_all          # noqa: E402
import local_setup        # noqa: E402
import nbt_aa_installer   # noqa: E402


class Checklist(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.hmi, self.pem, self.password = root / "hmi-libs", root / "pem", root / "password.txt"
        for patcher in (mock.patch.object(local_setup, "HMI_LIBS", self.hmi),
                        mock.patch.object(local_setup, "AA_PEM", self.pem),
                        mock.patch.object(local_setup, "PASSWORD", self.password),
                        mock.patch.object(local_setup.build_qnx, "toolchain_ok", lambda: True),
                        mock.patch.object(local_setup.build_qnx, "license_ok", lambda: True),
                        mock.patch.object(local_setup.build_qnx, "find_sdp", lambda: Path("sdp")),
                        mock.patch.object(local_setup.build_qnx, "find_configuration", lambda: Path("cfg")),
                        mock.patch.object(local_setup.shutil, "which", lambda name: "git")):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.hmi.mkdir()
        for name in ("libAppFramework.A.so", "libCoreFramework.A.so"):
            (self.hmi / name).write_bytes(b"x")

    def check(self, **kwargs):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            return local_setup.checklist(**kwargs), out.getvalue()

    def test_compile_only_needs_neither_pem_nor_password(self):
        ok, text = self.check(need_pem=False, need_password=False)
        self.assertTrue(ok, text)
        self.assertEqual(text, "")

    def test_packaging_needs_the_pem_files(self):
        ok, text = self.check(need_pem=True, need_password=False)
        self.assertFalse(ok)
        self.assertIn("cert.pem", text)
        self.assertNotIn("password.txt", text)
        self.pem.mkdir()
        for name in ("cert.pem", "key.pem", "ca.pem"):
            (self.pem / name).write_bytes(b"x")
        self.assertTrue(self.check(need_pem=True, need_password=False)[0])

    def test_install_needs_the_password(self):
        ok, text = self.check(need_pem=False, need_password=True)
        self.assertFalse(ok)
        self.assertIn("password.txt", text)
        self.assertNotIn("pem", text.replace("password", ""))
        self.password.write_text("secret")
        self.assertTrue(self.check(need_pem=False, need_password=True)[0])

    def test_the_plugin_libraries_are_always_required(self):
        (self.hmi / "libCoreFramework.A.so").unlink()
        ok, text = self.check(need_pem=False, need_password=False)
        self.assertFalse(ok)
        self.assertIn("libCoreFramework.A.so", text)

    def test_default_call_keeps_the_full_list(self):
        self.assertFalse(self.check()[0])
        self.assertIn("password.txt", self.check()[1])
        self.assertIn("cert.pem", self.check()[1])


class Main(unittest.TestCase):
    """build_all.main() with every step replaced: which checks run, what is called."""

    def run_main(self, *argv):
        calls = SimpleNamespace(checklist=[], payload=[], installed=[], build=[])

        def checklist(**kwargs):
            calls.checklist.append(kwargs)
            return True

        def run(command, **kw):
            calls.payload.append(command)

        patches = [mock.patch.object(build_all.local_setup, "checklist", checklist),
                   mock.patch.object(build_all.local_setup, "use_mingit", lambda: None),
                   mock.patch.object(build_all, "fetch_nbt_aad", lambda *a: None),
                   mock.patch.object(build_all, "build", lambda *a, **k: calls.build.append(a) or Path("out")),
                   mock.patch.object(build_all, "car_login", lambda host: (host, "pw")),
                   mock.patch.object(build_all, "install_on_car", lambda *a, **k: calls.installed.append((a, k))),
                   mock.patch.object(build_all.subprocess, "run", run),
                   mock.patch.object(sys, "argv", ["build_all.py", *argv]),
                   mock.patch.object(Path, "is_dir", lambda self: False)]
        with contextlib.ExitStack() as stack:
            for patch in patches:
                stack.enter_context(patch)
            stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
            result = build_all.main()
        return calls, result

    def test_no_payload_is_compile_only(self):
        calls, _ = self.run_main("--no-payload")
        self.assertEqual(calls.checklist, [{"need_pem": False, "need_password": False}])
        self.assertEqual(calls.payload, [])
        self.assertEqual(len(calls.build), 1)

    def test_default_flow_still_makes_the_payload_but_needs_no_password(self):
        calls, _ = self.run_main()
        self.assertEqual(calls.checklist, [{"need_pem": True, "need_password": False}])
        self.assertEqual(len(calls.payload), 1)
        self.assertIn("make_payload.py", calls.payload[0][1])

    def test_install_needs_pem_and_password_and_installs_once(self):
        calls, _ = self.run_main("--install")
        self.assertEqual(calls.checklist, [{"need_pem": True, "need_password": True}])
        self.assertEqual(len(calls.installed), 1)

    def test_no_payload_cannot_be_combined_with_install(self):
        with self.assertRaises(SystemExit):
            self.run_main("--no-payload", "--install")


class InstallOnCar(unittest.TestCase):
    def make_tool(self):
        events = []
        real = nbt_aa_installer

        class FakeNbt:
            def __init__(self, host, port, user, password=None, key_file=None, log=print):
                events.append(("login", host))

            def close(self):
                events.append(("close",))

        def install(nbt, log, root="", gateway=""):
            inspect.signature(real.install).bind(nbt, log, root, gateway)     # the real signature
            events.append(("install",))

        def forbidden(*args, **kwargs):
            raise AssertionError("the head unit must not be restarted by --install")

        tool = SimpleNamespace(Nbt=FakeNbt, install=install, InstallError=real.InstallError,
                               restart=forbidden, reset_head_unit=forbidden, reboot=forbidden)
        return tool, events

    def test_install_uses_the_real_api_and_never_restarts(self):
        tool, events = self.make_tool()
        out = io.StringIO()
        with mock.patch.object(build_all, "installer", lambda: tool), contextlib.redirect_stdout(out):
            build_all.install_on_car("169.254.199.99", "pw")
        self.assertEqual(events, [("login", "169.254.199.99"), ("install",), ("close",)])
        self.assertIn("nothing was restarted", out.getvalue())
        self.assertIn("--cli restart", out.getvalue())

    def test_the_real_install_signature_has_no_force_and_there_is_no_reboot(self):
        parameters = list(inspect.signature(nbt_aa_installer.install).parameters)
        self.assertEqual(parameters[:4], ["nbt", "log", "root", "gateway"])
        self.assertNotIn("force", parameters)
        self.assertFalse(hasattr(nbt_aa_installer, "reboot"))

    def test_an_install_error_ends_the_run_without_the_restart_hint(self):
        tool, events = self.make_tool()

        def failing(nbt, log, root="", gateway=""):
            raise tool.InstallError("verification failed")

        tool.install = failing
        out = io.StringIO()
        with mock.patch.object(build_all, "installer", lambda: tool), contextlib.redirect_stdout(out):
            with self.assertRaises(SystemExit) as caught:
                build_all.install_on_car("h", "pw")
        self.assertIn("verification failed", str(caught.exception))
        self.assertNotIn("--cli restart", out.getvalue())
        self.assertIn(("close",), events)


if __name__ == "__main__":
    unittest.main()

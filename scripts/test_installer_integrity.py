# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
"""Tests for the package integrity of installer/make_payload.py and installer/nbt_aa_installer.py.

    python3 -I -B scripts/test_installer_integrity.py -v

No network, no SSH, no head unit: the head unit is a fake that keeps its files in a dict and records every command and
every write; the package is built in a temporary folder. Covers the distribution contract (manifest fields, preflight
before any write), the read-back verification after the install, the installed-manifest record that is written last,
the detection of missing / modified / other-version files, upstream-format packages (unchanged behaviour), the refusal
to install over a package of 2026.11.28 or older, and the gateway file handling of the install.
"""
import hashlib
import importlib.util
import io
import json
import os
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from types import SimpleNamespace

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def load(name, relative):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, relative))
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


inst = load("nbt_aa_installer", "installer/nbt_aa_installer.py")
mp = load("make_payload", "installer/make_payload.py")
RT, PLUGIN = inst.RT_DIR, inst.PLUGIN_DIR
COMMIT = "0123456789abcdef0123456789abcdef01234567"


def sha(data):
    return hashlib.sha256(data).hexdigest()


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
        self.unreadable = set()         # targets whose cat fails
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
            if paths[0] in self.files and paths[0] not in self.unreadable:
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
        elif command.startswith("echo '") and command.endswith("/VERSION'"):     # upstream's way to write VERSION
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


FILES = [  # source name, target, mode, content
    ("rt/native_service", RT + "/native_service", "700", b"service binary " * 40),
    ("rt/boot.sh", RT + "/boot.sh", "700", b"#!/bin/sh\necho boot\n"),
    ("rt/nbt_reset", RT + "/nbt_reset", "700", b"reset tool"),
    ("rt/cert.pem", RT + "/cert.pem", "600", b"certificate"),
    ("plugin/libNbtAndroidAuto.so", PLUGIN + "/libNbtAndroidAuto.so", "755", b"plugin library"),
    ("plugin/NbtAndroidAuto.xml", PLUGIN + "/NbtAndroidAuto.xml", "644",
     b'<pluginApp applicationType="OnlineServices" text="CarPlay / Android Auto"/>'),
    ("plugin/NbtAndroidAuto.manifest", PLUGIN + "/NbtAndroidAuto.manifest", "644", b"plugin manifest"),
]
OPTIONAL = ("rt/carplay.oem-icon.png", RT + "/carplay.oem-icon.png", "644", b"icon")


def digest(entries):
    """The contract's distribution digest, written out independently of both programs under test."""
    text = "".join("%s\t%s\t%s\n" % (e["target"], e["mode"], e["sha256"])
                   for e in sorted(entries, key=lambda e: e["target"]))
    return sha(text.encode())


def contract_manifest(version, entries, source_commit=COMMIT):
    return {"version": version, "contract": 1, "source_commit": source_commit,
            "build": {"script": "scripts/build_all.py", "provenance": None}, "distribution": digest(entries),
            "required": [e["target"] for e in entries], "files": entries}


def write_package(directory, version="2026.12.08", contract=True, files=None, mutate=None, source_commit=COMMIT):
    """A payload folder. mutate(manifest) may damage the manifest after the digest was computed."""
    files = FILES if files is None else files
    entries = []
    for source, target, mode, data in files:
        path = Path(directory) / source
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        entries.append({"source": source, "target": target, "mode": mode, "size": len(data), "sha256": sha(data)})
    if contract:
        manifest = contract_manifest(version, entries, source_commit)
    else:
        manifest = {"version": version, "files": entries}
    if mutate:
        mutate(manifest)
    (Path(directory) / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
    return manifest


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.payload = Path(self.tmp.name) / "payload"
        self.saved = (inst.PAYLOAD_OVERRIDE, inst.find_gateway)
        inst.PAYLOAD_OVERRIDE = str(self.payload)
        self.searched = []
        inst.find_gateway = lambda host, timeout=3.0: self.searched.append(host)    # no network, finds nothing
        self.addCleanup(self.restore)
        self.lines = []

    def restore(self):
        inst.PAYLOAD_OVERRIDE, inst.find_gateway = self.saved

    def log(self, text):
        self.lines.append(str(text))

    def make(self, **kwargs):
        return write_package(self.payload, **kwargs)

    def install(self, nbt=None, gateway=""):
        nbt = nbt or FakeNbt()
        inst.install(nbt, self.log, "", gateway)
        return nbt

    def record(self, nbt):
        return json.loads(nbt.files[RT + "/" + inst.RECORD_NAME].decode())


class MakePayload(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def entries(self):
        return [{"source": s, "target": t, "mode": m, "size": len(d), "sha256": sha(d)} for s, t, m, d in FILES]

    def test_manifest_has_the_contract_fields(self):
        manifest = mp.build_manifest("2026.12.08", self.entries(), COMMIT, "provenance/build.json")
        self.assertEqual(manifest["contract"], 1)
        self.assertEqual(manifest["source_commit"], COMMIT)
        self.assertEqual(manifest["build"], {"script": "scripts/build_all.py", "provenance": "provenance/build.json"})
        self.assertEqual(manifest["version"], "2026.12.08")
        self.assertEqual(manifest["files"], self.entries())
        self.assertEqual(sorted(manifest["required"]), sorted(t for _, t, _, _ in FILES))
        json.dumps(manifest)

    def test_unknown_commit_is_null_and_optional_files_are_not_required(self):
        entries = self.entries() + [{"source": OPTIONAL[0], "target": OPTIONAL[1], "mode": "644", "size": 4,
                                     "sha256": sha(OPTIONAL[3])}]
        manifest = mp.build_manifest("v", entries)
        self.assertIsNone(manifest["source_commit"])
        self.assertIsNone(manifest["build"]["provenance"])
        self.assertNotIn(OPTIONAL[1], manifest["required"])
        self.assertIn(OPTIONAL[1], [e["target"] for e in manifest["files"]])

    def test_distribution_is_the_sha256_of_the_canonical_text(self):
        entries = self.entries()
        text = "".join("%s\t%s\t%s\n" % (e["target"], e["mode"], e["sha256"])
                       for e in sorted(entries, key=lambda e: e["target"]))
        self.assertEqual(mp.build_manifest("v", entries)["distribution"], sha(text.encode()))

    def test_digest_ignores_order_and_changes_with_target_mode_or_content(self):
        entries = self.entries()
        base = mp.distribution_digest(entries)
        self.assertEqual(mp.distribution_digest(list(reversed(entries))), base)
        for key, value in (("target", entries[0]["target"] + "x"), ("mode", "755"), ("sha256", "0" * 64)):
            changed = [dict(e) for e in entries]
            changed[0][key] = value
            self.assertNotEqual(mp.distribution_digest(changed), base, key)

    def test_installer_and_make_payload_compute_the_same_digest(self):
        entries = self.entries()
        self.assertEqual(inst.distribution_digest(entries), mp.distribution_digest(entries))

    def test_bad_arguments_are_refused(self):
        for commit in ("abc", COMMIT.upper(), COMMIT + "0", ""):
            with self.assertRaises(ValueError, msg=commit):
                mp.build_manifest("v", self.entries(), commit)
        for provenance in ("/abs/path", "../up", "a/../../b"):
            with self.assertRaises(ValueError, msg=provenance):
                mp.build_manifest("v", self.entries(), None, provenance)
        with self.assertRaises(ValueError):
            mp.build_manifest("v", self.entries() + self.entries()[:1])

    def test_main_writes_a_manifest_the_installer_accepts(self):
        """make_payload --built on a fake build folder, then the installer's own load_manifest()."""
        tmp = Path(self.tmp.name)
        built, pems, out = tmp / "built", tmp / "pems", tmp / "out"
        for name in ("cert.pem", "key.pem", "ca.pem"):
            (pems).mkdir(exist_ok=True)
            (pems / name).write_bytes(b"pem " + name.encode())
        for source, name, target, mode in mp.built_files(built, pems):
            if source.parent in (built / "programs", built / "plugin-resources"):
                source.parent.mkdir(parents=True, exist_ok=True)
                source.write_bytes(b"content of " + name.encode())
        saved = (mp.OUT, sys.argv)
        mp.OUT = out
        sys.argv = ["make_payload.py", "2026.12.09", "--built", str(built), "--pem-dir", str(pems),
                    "--source-commit", COMMIT, "--provenance", "provenance/build.json"]
        try:
            with redirect_stdout(io.StringIO()):
                mp.main()
        finally:
            mp.OUT, sys.argv = saved
        manifest = json.loads((out / "manifest.json").read_text())
        self.assertEqual(manifest["contract"], 1)
        self.assertEqual(manifest["source_commit"], COMMIT)
        self.assertEqual(manifest["distribution"], inst.distribution_digest(manifest["files"]))
        self.assertIn(RT + "/nbt_reset", manifest["required"])
        self.assertNotIn(RT + "/nbt_hmi_peek", manifest["required"])
        inst.PAYLOAD_OVERRIDE = str(out)
        try:
            loaded = inst.load_manifest(lambda text: None)
        finally:
            inst.PAYLOAD_OVERRIDE = None
        self.assertEqual(len(loaded["files"]), len(manifest["files"]))


class Preflight(Base):
    def refused(self, fragment=None, **kwargs):
        self.make(**kwargs)
        nbt = FakeNbt()
        with self.assertRaises(inst.InstallError) as caught:
            inst.install(nbt, self.log, "", "")
        self.assertEqual(nbt.commands, [], "the head unit was touched before the package was accepted")
        if fragment:
            self.assertIn(fragment, str(caught.exception))

    def test_valid_contract_package_is_installed(self):
        nbt = self.install(self.prepared())
        self.assertTrue(any("Package contract 1" in line for line in self.lines))
        self.assertEqual(nbt.files[RT + "/native_service"], FILES[0][3])

    def prepared(self):
        self.make()
        return FakeNbt()

    def test_modified_file_is_refused_before_anything_is_written(self):
        self.make()
        (self.payload / "rt/native_service").write_bytes(b"something else")
        nbt = FakeNbt()
        with self.assertRaises(inst.InstallError) as caught:
            inst.install(nbt, self.log, "", "")
        self.assertIn("damaged", str(caught.exception))
        self.assertEqual(nbt.commands, [])

    def test_size_that_disagrees_with_the_manifest_is_refused(self):
        def mutate(manifest):
            manifest["files"][0]["size"] += 1
        self.refused("size", mutate=mutate)

    def test_changed_target_or_mode_breaks_the_distribution_digest(self):
        def target(manifest):
            manifest["files"][0]["target"] = RT + "/other"
        def mode(manifest):
            manifest["files"][0]["mode"] = "777"
        self.refused("distribution digest", mutate=target)
        self.refused("distribution digest", mutate=mode)

    def test_stored_digest_that_is_wrong_is_refused(self):
        def mutate(manifest):
            manifest["distribution"] = "0" * 64
        self.refused("distribution digest", mutate=mutate)

    def test_missing_digest_is_refused_for_a_contract_manifest(self):
        def mutate(manifest):
            del manifest["distribution"]
        self.refused("distribution", mutate=mutate)

    def test_required_target_missing_is_refused_even_if_the_digest_was_recomputed(self):
        def mutate(manifest):
            manifest["files"] = [e for e in manifest["files"] if not e["target"].endswith("/boot.sh")]
            manifest["distribution"] = digest(manifest["files"])
        self.refused("boot.sh", mutate=mutate)

    def test_unknown_contract_version_is_refused(self):
        def mutate(manifest):
            manifest["contract"] = 2
        self.refused("contract", mutate=mutate)

    def test_malformed_fields_are_refused(self):
        def commit(manifest):
            manifest["source_commit"] = "abc"
        def build(manifest):
            manifest["build"] = "x"
        def required(manifest):
            manifest["required"] = "boot.sh"
        def nocommit(manifest):
            del manifest["source_commit"]
        def badmode(manifest):
            manifest["files"][0]["mode"] = "7; reboot"
            manifest["distribution"] = digest(manifest["files"])
        for mutate in (commit, build, required, nocommit, badmode):
            self.refused(mutate=mutate)

    def test_duplicate_target_is_refused(self):
        def mutate(manifest):
            manifest["files"].append(dict(manifest["files"][0]))
        self.refused(mutate=mutate)

    def test_unreadable_or_incomplete_package_is_an_install_error(self):
        self.make()
        (self.payload / "rt/boot.sh").unlink()
        with self.assertRaises(inst.InstallError):
            inst.install(FakeNbt(), self.log, "", "")
        (self.payload / "manifest.json").write_text("{not json", encoding="utf-8")
        with self.assertRaises(inst.InstallError):
            inst.install(FakeNbt(), self.log, "", "")
        (self.payload / "manifest.json").write_text("[]", encoding="utf-8")
        with self.assertRaises(inst.InstallError):
            inst.install(FakeNbt(), self.log, "", "")

    def test_upstream_format_package_installs_as_before_and_says_so(self):
        self.make(contract=False)
        nbt = self.install()
        for _, target, _, data in FILES:
            self.assertEqual(nbt.files[target], data)
        self.assertTrue(any("no distribution contract" in line for line in self.lines))

    def test_upstream_format_package_with_a_wrong_hash_is_still_refused(self):
        self.make(contract=False)
        (self.payload / "rt/cert.pem").write_bytes(b"changed")
        nbt = FakeNbt()
        with self.assertRaises(inst.InstallError):
            inst.install(nbt, self.log, "", "")
        self.assertEqual(nbt.commands, [])


class UnsafeTargets(Base):
    """Targets and modes of the payload manifest reach shell commands: refused for every package, before any command."""
    BAD_TARGETS = (RT + "/a'; reboot; '", RT + "/x y", RT + "/x;y", RT + "/$(id)", RT + "/..", RT + "/.", "/etc/passwd",
                   RT + "/sub/file", RT + "/../x", RT + "x", "", PLUGIN + "/", RT + "/n" + chr(10) + "x", 5, None)
    BAD_MODES = ("7; reboot", "0o7", "u+x", "78", "7", "70000", "", " 700", 700, None)

    def attempt(self, contract, key, value):
        def mutate(manifest):
            manifest["files"][0][key] = value
            if contract and isinstance(value, str):      # keep the digest consistent: only the rule may refuse it
                manifest["distribution"] = digest(manifest["files"])
        write_package(self.payload, contract=contract, mutate=mutate)
        nbt = FakeNbt()
        with self.assertRaises(inst.InstallError) as caught:
            inst.install(nbt, self.log, "", "")
        self.assertEqual(nbt.commands, [], "a command was sent for %s %r" % (key, value))
        self.assertEqual(nbt.writes, [])
        return str(caught.exception)

    def test_unsafe_targets_are_refused_in_both_formats(self):
        for contract in (True, False):
            for target in self.BAD_TARGETS:
                self.assertIn("invalid target", self.attempt(contract, "target", target), (contract, target))

    def test_unsafe_modes_are_refused_in_both_formats(self):
        for contract in (True, False):
            for mode in self.BAD_MODES:
                self.assertIn("mode", self.attempt(contract, "mode", mode), (contract, mode))

    def test_the_real_upstream_style_targets_are_accepted(self):
        for name in ("native_service", "libnbt_a2i_shim.so", "carplay.oem-icon.png", "PERMISSION-valinet-binary-releases.txt"):
            self.assertTrue(inst.valid_target(RT + "/" + name), name)
        for name in ("libNbtAndroidAuto.so", "NbtAndroidAuto_ALL_Texts.zip", "NbtAndroidAuto.manifest"):
            self.assertTrue(inst.valid_target(PLUGIN + "/" + name), name)
        for mode in ("600", "644", "700", "755", "0755"):
            self.assertTrue(inst.valid_mode(mode), mode)

    def test_a_record_target_uses_the_same_rule(self):
        raw = json.dumps({"record": 1, "version": "x", "files": [
            {"target": RT + "/..", "mode": "1", "size": 1, "sha256": "0" * 64}]}).encode()
        with self.assertRaises(ValueError):
            inst.parse_record(raw)


class PostInstall(Base):
    def test_a_file_that_differs_after_writing_fails_the_install(self):
        self.make()
        nbt = FakeNbt()
        nbt.damage[RT + "/native_service"] = b"bit rot"      # the temp file read back fine, the renamed file is wrong
        with self.assertRaises(inst.InstallError) as caught:
            inst.install(nbt, self.log, "", "")
        self.assertIn("native_service", str(caught.exception))
        self.assertIn("did not verify", str(caught.exception))
        self.assertNotIn(RT + "/VERSION", nbt.writes)
        self.assertNotIn(RT + "/" + inst.RECORD_NAME, nbt.writes)
        self.assertFalse(any(line.startswith("Done") or line.startswith("Fertig") for line in self.lines))

    def test_a_file_that_cannot_be_read_back_fails_the_install(self):
        self.make()
        nbt = FakeNbt()
        nbt.unreadable.add(PLUGIN + "/libNbtAndroidAuto.so")
        # the temp file is read back by put() under its own name, so only the final read of the target fails
        with self.assertRaises(inst.InstallError):
            inst.install(nbt, self.log, "", "")
        self.assertNotIn(RT + "/VERSION", nbt.writes)

    def test_every_mismatch_is_reported_not_only_the_first(self):
        self.make()
        nbt = FakeNbt()
        nbt.damage[RT + "/native_service"] = b"a"
        nbt.damage[RT + "/cert.pem"] = b"b"
        with self.assertRaises(inst.InstallError) as caught:
            inst.install(nbt, self.log, "", "")
        self.assertIn("2 of", str(caught.exception))
        self.assertEqual(sum(1 for line in self.lines if "VERIFY FAILED" in line), 2)

    def test_no_retry_and_no_restart_after_a_failed_verification(self):
        self.make()
        nbt = FakeNbt()
        nbt.damage[RT + "/boot.sh"] = b"x"
        calls = []
        saved = inst.reset_head_unit
        inst.reset_head_unit = lambda *a, **k: calls.append(a)
        try:
            with self.assertRaises(inst.InstallError):
                inst.install(nbt, self.log, "", "")
        finally:
            inst.reset_head_unit = saved
        self.assertEqual(len([t for t in nbt.writes if t == RT + "/boot.sh"]), 1, "the write was repeated")
        self.assertEqual(calls, [])

    def test_successful_install_verifies_every_file(self):
        self.make()
        nbt = self.install()
        self.assertTrue(any("Verified: all %d files" % len(FILES) in line for line in self.lines))


class InstalledRecord(Base):
    def test_version_and_record_are_the_last_writes(self):
        self.make()
        nbt = self.install()
        self.assertEqual(nbt.writes[-2:], [RT + "/VERSION", RT + "/" + inst.RECORD_NAME])
        self.assertEqual(nbt.files[RT + "/VERSION"], b"2026.12.08\n")
        # the plugin manifest still goes last of the payload files
        payload_writes = [t for t in nbt.writes if t in {f[1] for f in FILES}]
        self.assertEqual(payload_writes[-1], PLUGIN + "/NbtAndroidAuto.manifest")

    def test_record_content(self):
        manifest = self.make()
        nbt = self.install()
        record = self.record(nbt)
        self.assertEqual(record["version"], "2026.12.08")
        self.assertEqual(record["source_commit"], COMMIT)
        self.assertEqual(record["distribution"], manifest["distribution"])
        self.assertEqual({e["target"]: e["sha256"] for e in record["files"]},
                         {t: sha(d) for _, t, _, d in FILES})
        self.assertEqual(inst.parse_record(nbt.files[RT + "/" + inst.RECORD_NAME])["version"], "2026.12.08")

    def test_upstream_format_package_gets_a_record_with_a_computed_digest(self):
        self.make(contract=False)
        nbt = self.install()
        record = self.record(nbt)
        self.assertIsNone(record["contract"])
        self.assertEqual(len(record["distribution"]), 64)

    def test_a_record_that_cannot_be_written_fails_the_install(self):
        self.make()
        nbt = FakeNbt()
        nbt.fail_put.add(RT + "/" + inst.RECORD_NAME)
        with self.assertRaises(inst.InstallError):
            inst.install(nbt, self.log, "", "")
        self.assertNotIn(RT + "/" + inst.RECORD_NAME, nbt.files)


class Detection(Base):
    def installed(self):
        self.make()
        nbt = self.install()
        self.lines.clear()
        return nbt

    def inspect(self, nbt, manifest=None):
        return inst.inspect_installation(nbt, self.log, "", manifest)

    def test_complete_installation(self):
        nbt = self.installed()
        result = self.inspect(nbt)
        self.assertEqual(result["status"], "complete")
        self.assertEqual(result["ok"], len(FILES))
        inst.check_installation(nbt, self.log)          # does not raise

    def test_nothing_installed(self):
        self.assertEqual(self.inspect(FakeNbt())["status"], "none")

    def test_missing_modified_and_version_mismatch(self):
        nbt = self.installed()
        del nbt.files[RT + "/boot.sh"]
        nbt.files[RT + "/cert.pem"] = b"edited by hand"
        nbt.files[RT + "/VERSION"] = b"2026.11.30\n"
        result = self.inspect(nbt)
        self.assertEqual(result["status"], "damaged")
        self.assertEqual(result["missing"], [RT + "/boot.sh"])
        self.assertEqual(result["modified"], [RT + "/cert.pem"])
        self.assertTrue(any("VERSION says 2026.11.30" in line for line in self.lines))
        with self.assertRaises(inst.InstallError):
            inst.check_installation(nbt, self.log)

    def test_files_of_another_version_are_reported_as_such(self):
        """An update that stopped half way: some files are already the new package's, the record is the old one."""
        nbt = self.installed()
        new_files = [(s, t, m, d + b" v2" if t.endswith(("native_service", "cert.pem")) else d)
                     for s, t, m, d in FILES]
        manifest = write_package(self.payload, version="2026.12.09", files=new_files)
        manifest = inst.load_manifest(self.log)
        nbt.files[RT + "/native_service"] = FILES[0][3] + b" v2"      # new
        nbt.files[RT + "/cert.pem"] = b"modified, belongs to neither"
        result = self.inspect(nbt, manifest)
        self.assertEqual(result["other_version"], [RT + "/native_service"])
        self.assertEqual(result["modified"], [RT + "/cert.pem"])
        self.assertEqual(result["status"], "damaged")
        # without the package to compare with the same file is just "modified"
        self.assertEqual(sorted(self.inspect(nbt)["modified"]),
                         sorted([RT + "/cert.pem", RT + "/native_service"]))

    def test_version_without_record_is_unrecorded(self):
        nbt = FakeNbt({RT + "/VERSION": b"2026.12.08\n"})
        self.assertEqual(self.inspect(nbt)["status"], "unrecorded")
        with self.assertRaises(inst.InstallError):
            inst.check_installation(nbt, self.log)

    def test_damaged_record_is_reported_and_never_trusted(self):
        for raw in (b"not json", b"{}", b"[1]", json.dumps({"record": 1, "version": "x", "files": [
                {"target": RT + "/a'; reboot; '", "mode": "1", "size": 1, "sha256": "0" * 64}]}).encode(),
                json.dumps({"record": 1, "version": "x", "files": [
                    {"target": "/etc/passwd", "mode": "1", "size": 1, "sha256": "0" * 64}]}).encode(),
                json.dumps({"record": 1, "version": "x", "files": [
                    {"target": RT + "/../../etc/passwd", "mode": "1", "size": 1, "sha256": "0" * 64}]}).encode(),
                b"\xff\xfe"):
            nbt = FakeNbt({RT + "/VERSION": b"x\n", RT + "/" + inst.RECORD_NAME: raw})
            self.assertEqual(self.inspect(nbt)["status"], "unreadable", raw)
            self.assertFalse([c for c in nbt.commands if "reboot" in c or "passwd" in c], raw)

    def test_install_reports_a_damaged_installation_and_repairs_it(self):
        nbt = self.installed()
        del nbt.files[PLUGIN + "/NbtAndroidAuto.xml"]
        nbt.files[RT + "/native_service"] = b"corrupt"
        self.install(nbt)
        self.assertTrue(any("1 missing, 1 modified" in line for line in self.lines))
        self.assertEqual(self.inspect(nbt)["status"], "complete")

    def test_check_detection_reads_only(self):
        nbt = self.installed()
        before = dict(nbt.files)
        nbt.commands.clear()
        inst.check_installation(nbt, self.log)
        self.assertEqual(nbt.files, before)
        self.assertEqual(nbt.writes[-2:], [RT + "/VERSION", RT + "/" + inst.RECORD_NAME])
        self.assertTrue(all(c.startswith("cat '") for c in nbt.commands), nbt.commands)


class MigrationBoundary(Base):
    def test_a_2026_11_28_package_is_not_installed_over(self):
        self.make()
        nbt = FakeNbt({RT + "/iap.sh": b"#!/bin/sh", RT + "/VERSION": b"2026.11.28\n"})
        with self.assertRaises(inst.InstallError) as caught:
            inst.install(nbt, self.log, "", "")
        self.assertIn("2026.11.28", str(caught.exception))
        self.assertEqual(nbt.writes, [])
        self.assertFalse([c for c in nbt.commands if c.startswith("cat >")])

    def test_boundary_also_holds_for_a_contract_package(self):
        self.make(contract=True)
        nbt = FakeNbt({RT + "/iap.sh": b"x"})
        with self.assertRaises(inst.InstallError):
            inst.install(nbt, self.log, "", "")
        self.assertEqual(nbt.writes, [])
        self.assertEqual(self.record_absent(nbt), True)

    def record_absent(self, nbt):
        return RT + "/" + inst.RECORD_NAME not in nbt.files


class GatewayFile(Base):
    """What install() does with the gateway file (a found address and the rollback: test_installer_gateway.py)."""

    def test_checked_gateway_accepts_only_ipv4(self):
        self.assertEqual(inst.checked_gateway(" 169.254.1.2\n"), "169.254.1.2")
        self.assertEqual(inst.checked_gateway("  "), "")
        for bad in ("1.2", "999.1.1.1", "abc", "1.2.3.4; reboot", "::1", "169.254.1.2 x"):
            with self.assertRaises(inst.InstallError, msg=bad):
                inst.checked_gateway(bad)

    def test_given_address_is_written_without_a_search(self):
        self.make()
        nbt = self.install(gateway="169.254.1.2")
        self.assertEqual(nbt.files[RT + "/gateway"], b"169.254.1.2\n")
        self.assertEqual(self.searched, [])

    def test_stored_address_is_kept_and_not_searched(self):
        self.make()
        nbt = FakeNbt({RT + "/gateway": b"169.254.9.9\n"})
        self.install(nbt)
        self.assertEqual(nbt.files[RT + "/gateway"], b"169.254.9.9\n")
        self.assertEqual(self.searched, [])

    def test_nothing_found_writes_no_gateway_file(self):
        self.make()
        nbt = self.install()
        self.assertNotIn(RT + "/gateway", nbt.files)
        self.assertEqual(self.searched, ["169.254.199.99"])
        self.assertTrue(any(inst.tr("gateway_missing") == line for line in self.lines))

    def test_install_never_starts_a_restart(self):
        calls = []
        saved = inst.reset_head_unit
        inst.reset_head_unit = lambda *a, **k: calls.append(a)
        try:
            self.make()
            self.install()
        finally:
            inst.reset_head_unit = saved
        self.assertEqual(calls, [])


if __name__ == "__main__":
    unittest.main()

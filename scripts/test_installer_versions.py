# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
"""Test for the head unit version lines of installer/nbt_aa_installer.py (versions()).

    python3 -I -B scripts/test_installer_versions.py -v

The head unit is a fake that returns what the version command prints. version.txt is printed with cat and the next
echo follows directly, so a version.txt without a final line break puts "--- ls" on the same line.
"""
import importlib.util
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(os.path.dirname(HERE), "installer", "nbt_aa_installer.py")
spec = importlib.util.spec_from_file_location("nbt_aa_installer", SOURCE)
inst = importlib.util.module_from_spec(spec)
sys.modules["nbt_aa_installer"] = inst
spec.loader.exec_module(inst)


def output(version_txt):
    return ("@date Mon Jan  1 12:00:00 CET 2026\n@year 2026\n--- sloginfo: Application Version\n"
            "Application Version: 1.2.3\n--- /opt/hmi/data/ro/version.txt\n" + version_txt +
            "--- ls /opt/hmi\nbin\n--- uname -a\nQNX\n").encode()


class FakeNbt:
    def __init__(self, data):
        self.data = data

    def run(self, command, **kwargs):
        return 0, self.data, b""


def hmi_line(version_txt):
    lines = []
    inst.versions(FakeNbt(output(version_txt)), lines.append)
    return [l for l in lines if l.startswith("HMI version:")][0]


class Versions(unittest.TestCase):
    def test_with_final_newline(self):
        self.assertEqual(hmi_line("NBT_EVO ID5 22-07-505\n"), "HMI version: NBT_EVO ID5 22-07-505")

    def test_without_final_newline(self):
        self.assertEqual(hmi_line("NBT_EVO ID5 22-07-505"), "HMI version: NBT_EVO ID5 22-07-505")

    def test_multiline_without_final_newline(self):
        self.assertEqual(hmi_line("line one\nline two"), "HMI version: line one line two")

    def test_empty_file(self):
        self.assertEqual(hmi_line(""), "HMI version: ?")

    def test_missing_section_is_unknown(self):
        lines = []
        inst.versions(FakeNbt(b"@year 2026\n"), lines.append)
        self.assertIn("HMI version: ?", lines)


if __name__ == "__main__":
    unittest.main()

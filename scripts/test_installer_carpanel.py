"""Host test of the installer's optional Car Panel (no car, no SSH): a fake head unit records what the installer does.
Run: python scripts/test_installer_carpanel.py"""
import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'installer'))
sys.modules.setdefault('paramiko', None)    # not needed: the fake replaces the SSH connection
import nbt_aa_installer as inst  # noqa: E402


class FakeNbt:
    def __init__(self, carpanel_present=False, missing=()):
        self.written, self.commands = {}, []
        self.carpanel_present = carpanel_present
        self.missing = tuple(missing)

    def run(self, command, stdin=b'', timeout=120, check=True):
        self.commands.append(command)
        if command.startswith('uname'):
            return 0, b'QNX\ni386\n6.5.0\n', b''
        if command.startswith("test -e '%s'" % inst.CARPANEL_DIR):
            return (0 if self.carpanel_present else 1), b'', b''
        if command.startswith('test -f') or command.startswith('test -d') or command.startswith('test -x') \
                or command.startswith('test -e') or command.startswith('test -s'):
            # the preflight needs the standard files, a missing nbt_decoder / gateway file answers like a first install
            missing = ('nbt_decoder', 'gateway', 'vid.dpi', 'NbtAad', 'dtc-texts') + self.missing
            return (1 if any(m in command for m in missing) else 0), b'', b''
        return 0, b'', b''

    def put(self, data, target, mode):
        self.written[target] = data
        self.commands.append('put ' + target)


def make_payload(directory, with_carpanel=True):
    files = [('rt/native_service', inst.RT_DIR + '/native_service', b'service'),
             ('plugin/NbtAndroidAuto.xml', inst.PLUGIN_DIR + '/NbtAndroidAuto.xml', b'<xml/>'),
             ('plugin/NbtAndroidAuto.manifest', inst.PLUGIN_DIR + '/NbtAndroidAuto.manifest', b'm')]
    if with_carpanel:
        files += [('carpanel/libNbtCarPanel.so', inst.CARPANEL_DIR + '/libNbtCarPanel.so', b'so'),
                  ('carpanel/NbtCarPanel.manifest', inst.CARPANEL_DIR + '/NbtCarPanel.manifest', b'cm'),
                  ('rt/nbt_dtc', inst.RT_DIR + '/nbt_dtc', b'dtc')]
    entries = []
    for source, target, data in files:
        path = directory / source
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        entry = {'source': source, 'target': target, 'mode': '755', 'size': len(data),
                 'sha256': hashlib.sha256(data).hexdigest()}
        if source.startswith('carpanel/') or source == 'rt/nbt_dtc':
            entry['component'] = 'carpanel'
        entries.append(entry)
    (directory / 'manifest.json').write_text(json.dumps({'version': 'test', 'files': entries}), encoding='utf-8')


class CarPanelOptional(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        inst.payload_dir = lambda: Path(self.tmp.name)

    def install(self, carpanel, present=False, with_carpanel=True):
        make_payload(Path(self.tmp.name), with_carpanel)
        nbt = FakeNbt(present)
        messages = []
        inst.install(nbt, messages.append, '', carpanel=carpanel)
        return nbt, '\n'.join(messages)

    def test_default_install_leaves_the_car_panel_out(self):
        nbt, _ = self.install(False)
        self.assertIn(inst.RT_DIR + '/native_service', nbt.written)
        self.assertFalse([t for t in nbt.written if 'CarPanel' in t or t.endswith('/nbt_dtc')])

    def test_carpanel_install_writes_its_files_and_the_manifest_last(self):
        nbt, log = self.install(True)
        self.assertIn(inst.CARPANEL_DIR + '/libNbtCarPanel.so', nbt.written)
        self.assertIn(inst.RT_DIR + '/nbt_dtc', nbt.written)
        order = [c[4:] for c in nbt.commands if c.startswith('put ')]
        self.assertTrue(order[-1].endswith('.manifest') and order[-2].endswith('.manifest'))
        self.assertIn("mkdir -p '%s'" % inst.CARPANEL_DIR, nbt.commands)
        self.assertIn(inst.tr('carpanel_notexts'), log)     # the test payload has no dtc-texts.txt

    def test_install_without_it_removes_an_earlier_one(self):
        nbt, log = self.install(False, present=True)
        self.assertTrue(any(c.startswith("rm -rf '%s'" % inst.CARPANEL_DIR) for c in nbt.commands))
        self.assertTrue(any('nbt_dtc' in c and c.startswith('rm -f') for c in nbt.commands))
        self.assertIn(inst.tr('carpanel_removed'), log)

    def test_asking_for_it_when_the_package_has_none_is_an_error(self):
        with self.assertRaises(inst.InstallError):
            self.install(True, with_carpanel=False)

    def test_stale_sound_path_files_are_removed(self):
        nbt, _ = self.install(False)
        removal = [c for c in nbt.commands if c.startswith('rm -f') and 'nbt_ipod_tap' in c]
        self.assertTrue(removal and "'%s/iap.sh'" % inst.RT_DIR in removal[0])


class FaultCodeTexts(unittest.TestCase):
    def setUp(self):
        import dtc_texts
        self.real_build = dtc_texts.build
        self.addCleanup(setattr, dtc_texts, 'build', self.real_build)
        dtc_texts.build = lambda diagdoc, prg, log: ('U 12 0F1234 dme\nC dme 180001|text\n', '1 ECU type')

    def test_built_on_the_pc_and_written_to_the_head_unit(self):
        nbt, messages = FakeNbt(), []
        inst.upload_dtc_texts(nbt, messages.append, 'DiagDocDb.sqlite', 'Ecu')
        self.assertEqual(nbt.written[inst.RT_DIR + '/dtc-texts.txt'], b'U 12 0F1234 dme\nC dme 180001|text\n')
        self.assertIn(inst.tr('dtc_done'), messages)

    def test_needs_the_car_panel_on_the_head_unit(self):
        with self.assertRaises(inst.InstallError):
            inst.upload_dtc_texts(FakeNbt(missing=('nbt_dtc',)), print, 'DiagDocDb.sqlite', 'Ecu')

    def test_bad_inputs_give_a_plain_message(self):
        import dtc_texts
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(dtc_texts.DtcTextsError):
                self.real_build(Path(tmp) / 'DiagDocDb.sqlite', tmp)
            (Path(tmp) / 'DiagDocDb.sqlite').write_bytes(b'not sqlite')
            (Path(tmp) / 't_grtb.prg').write_bytes(b'')
            with self.assertRaisesRegex(dtc_texts.DtcTextsError, 'plain SQLite'):
                self.real_build(Path(tmp) / 'DiagDocDb.sqlite', tmp)


if __name__ == '__main__':
    unittest.main()

"""Host test of nbt_dtc's own fault code texts (src/idrive/dtc/dtc-own-texts.txt): the file's format, and nbt_dtc built
for the PC against a fake diagnostic port on 127.0.0.2:6801 (one engine code). Run: python scripts/test_dtc_own_texts.py"""
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import threading
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OWN = ROOT / 'src' / 'idrive' / 'dtc' / 'dtc-own-texts.txt'


class OwnTextsFile(unittest.TestCase):
    def test_every_line_has_the_format_nbt_dtc_reads(self):
        seen = set()
        for line in OWN.read_text(encoding='utf-8').splitlines():
            if not line or line.startswith('#'):
                continue
            m = re.fullmatch(r'A ([0-9A-F]{2})\|(.+)', line) or \
                re.fullmatch(r'C ((?:[0-9A-F]{2},)*[0-9A-F]{2}) ([0-9A-F]{6})\|(.+)', line)
            self.assertTrue(m, line)
            key = line.split('|')[0]
            self.assertNotIn(key, seen, 'twice: ' + line)
            seen.add(key)
            self.assertLessEqual(len(line.split('|', 1)[1]), 60, 'too long for one iDrive line: ' + line)


def fake_port(server, codes):
    """Answers nbt_dtc's UDS requests: codes {address: [(code hex, status)]}, every other unit is "unknown target"."""
    conn, _ = server.accept()
    with conn:
        while True:
            head = conn.recv(6, socket.MSG_WAITALL)
            if len(head) < 6:
                return
            body = conn.recv(struct.unpack('>I', head[:4])[0], socket.MSG_WAITALL)
            target, uds = body[1], body[2:]
            if uds[:3] == b'\x19\x02\x0c' and target in codes:
                answer = b'\x59\x02\x0c' + b''.join(bytes.fromhex(c) + bytes([s]) for c, s in codes[target])
                conn.sendall(struct.pack('>IH', len(answer) + 2, 1) + bytes([target, 0xF4]) + answer)
            else:
                conn.sendall(struct.pack('>IH', 2, 0x43) + bytes([target, 0xF4]))


@unittest.skipUnless(shutil.which('gcc'), 'needs gcc')
class NbtDtcOnThePc(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)
        self.server = socket.socket()
        self.server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            self.server.bind(('127.0.0.2', 6801))
        except OSError as exc:
            self.skipTest('cannot listen on 127.0.0.2:6801: %s' % exc)
        self.addCleanup(self.server.close)
        self.server.listen(1)

    def run_dtc(self, own_text, codes):
        own = self.tmp / 'dtc-own.txt'
        own.write_text(own_text, encoding='utf-8')
        exe = self.tmp / 'nbt_dtc'
        subprocess.run(['gcc', '-O1', '-o', str(exe), '-DOWN_FILE="%s"' % own,
                        '-DTEXTS_FILE="%s"' % (self.tmp / 'none.txt'), str(ROOT / 'src/idrive/dtc/nbt_dtc.c')],
                       check=True, capture_output=True)
        threading.Thread(target=fake_port, args=(self.server, codes), daemon=True).start()
        return subprocess.run([str(exe), 'read', '127.0.0.2'], capture_output=True, text=True, timeout=60).stdout

    def test_own_text_and_unit_name_without_hex_address(self):
        out = self.run_dtc('A 12|Engine\nC 12,13 180001|Catalytic converter not cleaning well enough\n',
                           {0x12: [('180001', 0x08)]})
        self.assertIn('Engine: 180001 Catalytic converter not cleaning well enough\tNot present now, stored', out)
        self.assertIn('Module: Engine', out)
        self.assertNotIn('12 Engine', out)

    def test_code_without_own_text(self):
        out = self.run_dtc(OWN.read_text(encoding='utf-8'), {0x12: [('ABCDEF', 0x09)]})
        self.assertIn('Engine: ABCDEF (no text)\tPresent now', out)


if __name__ == '__main__':
    unittest.main()

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors
"""Session tests for nbt_carplay's AirPlay receiver: several control connections, event sends, exit with streams open.

Each test starts a fresh test_airplay_host (src/carplay/test_airplay_host.c, built from the files scripts/carplay_test.py
documents) from NBT_AIRPLAY_HOST_BIN with a temporary state directory that holds one test pairing, connects to
127.0.0.1:7000 and plays one or more iPhones: pair-verify, SETUP, the event and screen connections, input through the
input FIFO. It checks the log lines and what arrives on those connections.

  NBT_AIRPLAY_HOST_BIN=/path/to/test_airplay_host python3 scripts/test_airplay_session.py -v

NBT_AIRPLAY_HOST_BIN may be a wrapper script (a sanitizer build run through setarch). Skipped (never passed) when it is
unset, on non-POSIX systems, when the Python "cryptography" package is missing, or when port 7000 is busy.
Several tests were run against the unmodified release 2026.12.08 as negative controls; their docstrings say what that
code does ("Release:").
"""
import os
import plistlib
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest

try:
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ed25519, x25519
    from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
    from cryptography.hazmat.primitives.kdf.hkdf import HKDF
    HAVE_CRYPTO = True
except ImportError:
    HAVE_CRYPTO = False

HOST = "127.0.0.1"
PORT = 7000
BIN_ENV = "NBT_AIRPLAY_HOST_BIN"
LISTENING = "airplay: listening on port 7000"
CLIENT_ID = "TEST-CLIENT-0001"   # a made-up pairing id, not the identifier of any real device


def skip_reason():
    if os.name != "posix":
        return "POSIX only (Linux or WSL)"
    binary = os.environ.get(BIN_ENV, "")
    if not binary:
        return BIN_ENV + " is not set"
    if not (os.path.isfile(binary) and os.access(binary, os.X_OK)):
        return BIN_ENV + " is not an executable file"
    if not HAVE_CRYPTO:
        return "python cryptography is not installed"
    return None


def port_busy():
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        probe.bind((HOST, PORT))
        return False
    except OSError:
        return True
    finally:
        probe.close()


def reset_connection(sock):
    """Closes with SO_LINGER 0: the peer sees a reset, not an orderly end of stream."""
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    sock.close()


def tlv(*items):
    out = b""
    for t, v in items:
        for i in range(0, max(len(v), 1), 255):
            part = v[i:i + 255]
            out += bytes([t, len(part)]) + part
    return out


def tlv_get(data, want):
    at = 0
    val = None
    while at + 2 <= len(data):
        t, n = data[at], data[at + 1]
        if t == want:
            val = (val or b"") + data[at + 2:at + 2 + n]
        at += 2 + n
    return val


def hkdf(secret, salt, info):
    return HKDF(algorithm=hashes.SHA512(), length=32, salt=salt.encode(), info=info.encode()).derive(secret)


SKIP = skip_reason()


class Chan:
    """One TCP connection; plaintext until keys are set, then {u16 LE length, ciphertext + tag} frames."""

    def __init__(self, sock):
        self.sock = sock
        self.rk = self.wk = None
        self.rn = self.wn = 0
        self.raw = b""
        self.plain = b""
        self.cseq = 0

    def set_keys(self, read_key, write_key):
        self.rk, self.wk = ChaCha20Poly1305(read_key), ChaCha20Poly1305(write_key)
        self.rn = self.wn = 0

    def send(self, data):
        if self.wk is None:
            self.sock.sendall(data)
            return
        for i in range(0, max(len(data), 1), 0x4000):
            part = data[i:i + 0x4000]
            head = struct.pack("<H", len(part))
            nonce = b"\0" * 4 + struct.pack("<Q", self.wn)
            self.wn += 1
            self.sock.sendall(head + self.wk.encrypt(nonce, part, head))

    def _fill(self, timeout):
        self.sock.settimeout(timeout)
        try:
            chunk = self.sock.recv(65536)
        except socket.timeout:
            return False
        if not chunk:
            raise ConnectionError("closed")
        if self.rk is None:
            self.plain += chunk
            return True
        self.raw += chunk
        while len(self.raw) >= 2:
            n = struct.unpack("<H", self.raw[:2])[0]
            if len(self.raw) < 2 + n + 16:
                break
            nonce = b"\0" * 4 + struct.pack("<Q", self.rn)
            self.rn += 1
            self.plain += self.rk.decrypt(nonce, self.raw[2:2 + n + 16], self.raw[:2])
            self.raw = self.raw[2 + n + 16:]
        return True

    def message(self, timeout=5.0):
        """(start line, body) of the next whole RTSP message, None when none comes in time."""
        deadline = time.monotonic() + timeout
        while True:
            end = self.plain.find(b"\r\n\r\n")
            if end >= 0:
                head = self.plain[:end].decode("latin-1")
                m = re.search(r"content-length:\s*(\d+)", head, re.I)
                n = int(m.group(1)) if m else 0
                if len(self.plain) >= end + 4 + n:
                    body = self.plain[end + 4:end + 4 + n]
                    self.plain = self.plain[end + 4 + n:]
                    return head.split("\r\n")[0], body
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            self._fill(min(left, 0.5))

    def request(self, method, path, body=b"", ctype="application/x-apple-binary-plist", timeout=5.0):
        self.cseq += 1
        self.send(("%s %s RTSP/1.0\r\nCSeq: %d\r\nContent-Type: %s\r\nContent-Length: %d\r\n\r\n"
                   % (method, path, self.cseq, ctype, len(body))).encode() + body)
        while True:   # answers start with the protocol; anything else is a server request (an event)
            m = self.message(timeout)
            if m is None or m[0].startswith("RTSP/"):
                return m

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


class Phone:
    """A test iPhone on one control connection."""

    def __init__(self, case, key=None, ident=CLIENT_ID, small_events=False):
        self.case = case
        self.key = key or case.client_key
        self.ident = ident
        self.small_events = small_events   # the event connection gets a small receive buffer (it fills up sooner)
        self.ctl = Chan(case.open_control())
        self.shared = None
        self.event = None
        self.screen_sock = None
        self.screen_port = None
        self.screen_conn = 0
        self.screen_n = 0
        self.event_port = None
        self.audio_udp = None

    def verify(self, timeout=5.0):
        """pair-verify M1..M4: True when the server accepted M3, None when it did not answer in time."""
        priv = x25519.X25519PrivateKey.generate()
        pub = priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
        m = self.ctl.request("POST", "/pair-verify", tlv((6, b"\x01"), (3, pub)), "application/octet-stream", timeout)
        if m is None:
            return None
        srv_pub = tlv_get(m[1], 3)
        shared = priv.exchange(x25519.X25519PublicKey.from_public_bytes(srv_pub))
        vkey = ChaCha20Poly1305(hkdf(shared, "Pair-Verify-Encrypt-Salt", "Pair-Verify-Encrypt-Info"))
        ident = self.ident.encode()
        sig = self.key.sign(pub + ident + srv_pub)
        data = vkey.encrypt(b"\0" * 4 + b"PV-Msg03", tlv((1, ident), (10, sig)), None)
        m = self.ctl.request("POST", "/pair-verify", tlv((6, b"\x03"), (5, data)), "application/octet-stream", timeout)
        if m is None:
            return None
        if tlv_get(m[1], 7) is not None:
            return False
        self.shared = shared
        self.ctl.set_keys(hkdf(shared, "Control-Salt", "Control-Read-Encryption-Key"),
                          hkdf(shared, "Control-Salt", "Control-Write-Encryption-Key"))
        return True

    def setup_session(self):
        body = {"name": "test", "model": "test"}
        m = self.ctl.request("SETUP", "rtsp://test/1", plistlib.dumps(body, fmt=plistlib.FMT_BINARY))
        self.event_port = plistlib.loads(m[1])["eventPort"]

    def open_event(self):
        mark = self.case.mark()
        if self.small_events:
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
            sock.settimeout(5)
            sock.connect((HOST, self.event_port))
        else:
            sock = socket.create_connection((HOST, self.event_port), timeout=5)
        self.event = Chan(sock)
        self.event.set_keys(hkdf(self.shared, "Events-Salt", "Events-Write-Encryption-Key"),
                            hkdf(self.shared, "Events-Salt", "Events-Read-Encryption-Key"))
        self.case.wait_log("event connection up", mark)

    def next_event(self, timeout=1.5):
        """The type of the next command the server sent on the event connection, None if none comes."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            m = self.event.message(max(deadline - time.monotonic(), 0.05))
            if m and m[0].startswith("POST"):
                return plistlib.loads(m[1]).get("type")
        return None

    def drain(self, timeout=0.4):
        while self.next_event(timeout):
            pass

    def screen_setup(self):
        """SETUP of the screen stream: the data port, None when the server left the stream out of its answer."""
        self.screen_conn = 7
        body = {"streams": [{"type": 110, "streamConnectionID": self.screen_conn}]}
        m = self.ctl.request("SETUP", "rtsp://test/1", plistlib.dumps(body, fmt=plistlib.FMT_BINARY))
        if m is None or not m[0].startswith("RTSP/1.0 200"):
            return None
        streams = plistlib.loads(m[1]).get("streams", [])
        self.screen_port = streams[0]["dataPort"] if streams else None
        return self.screen_port

    def audio_setup(self):
        """SETUP of the main audio stream (LPCM 44.1 kHz stereo, media)."""
        body = {"streams": [{"type": 100, "audioType": "media", "audioFormat": 1 << 11, "streamConnectionID": 9}]}
        m = self.ctl.request("SETUP", "rtsp://test/1", plistlib.dumps(body, fmt=plistlib.FMT_BINARY))
        streams = plistlib.loads(m[1]).get("streams", []) if m and m[0].startswith("RTSP/1.0 200") else []
        return streams[0]["dataPort"] if streams else None

    def screen_connect(self):
        self.screen_sock = socket.create_connection((HOST, self.screen_port), timeout=5)
        self.screen_n = 0

    def screen_frame(self):
        """One encrypted H.264 key frame on the screen connection."""
        key = ChaCha20Poly1305(hkdf(self.shared, "DataStream-Salt%d" % self.screen_conn,
                                    "DataStream-Output-Encryption-Key"))
        nal = b"\0\0\0\x05\x65\x11\x22\x33\x44"
        head = struct.pack("<I", len(nal) + 16) + b"\0" * 124
        nonce = b"\0" * 4 + struct.pack("<Q", self.screen_n)
        self.screen_n += 1
        self.screen_sock.sendall(head + key.encrypt(nonce, nal, head))

    def screen_open(self):
        """True while the server still keeps the screen connection (a frame can be sent, no end seen)."""
        self.screen_sock.settimeout(0.3)
        try:
            return self.screen_sock.recv(1) != b""   # the server sends nothing: a timeout means open
        except socket.timeout:
            return True
        except OSError:
            return False

    def teardown(self, types):
        body = {"streams": [{"type": t} for t in types]}
        return self.ctl.request("TEARDOWN", "rtsp://test/1", plistlib.dumps(body, fmt=plistlib.FMT_BINARY))

    def close(self):
        for c in (self.ctl, self.event):
            if c:
                c.close()
        for sk in (self.screen_sock, self.audio_udp):
            if sk:
                sk.close()


@unittest.skipIf(SKIP is not None, SKIP or "")
class AirplaySessionTest(unittest.TestCase):
    """A fresh test_airplay_host per test, one test pairing (CLIENT_ID) in its state directory."""

    def setUp(self):
        if port_busy():
            self.skipTest("port %d is busy" % PORT)
        self.binary = os.environ[BIN_ENV]
        self.tmp = tempfile.mkdtemp(prefix="nbt-airplay-test-")
        self.state_dir = os.path.join(self.tmp, "state")
        self.dump = os.path.join(self.tmp, "dump.h264")
        self.fifo = os.path.join(self.tmp, "input.fifo")
        self.audio = os.path.join(self.tmp, "audio")
        self.log_path = os.path.join(self.tmp, "host.log")
        os.mkdir(self.audio)
        os.mkfifo(self.fifo)
        os.mkdir(self.state_dir)
        self.client_key = ed25519.Ed25519PrivateKey.generate()
        pub = self.client_key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
        with open(os.path.join(self.state_dir, "airplay-pairings"), "w") as f:
            f.write("%s %s\n" % (CLIENT_ID, pub.hex()))
        self.phones = []
        self.proc = None
        self.log_file = open(self.log_path, "wb")
        try:
            self.proc = subprocess.Popen([self.binary, self.state_dir, self.dump, self.fifo, self.audio],
                                         stdout=self.log_file, stderr=subprocess.STDOUT, cwd=self.tmp)
            if self._poll(LISTENING, 0, 20.0) is None:
                if "not available" in self._since(0):
                    self.skipTest("test_airplay_host could not bind port %d" % PORT)
                self.fail("test_airplay_host did not start listening:\n" + self._since(0))
        except BaseException:
            self._stop()
            shutil.rmtree(self.tmp, ignore_errors=True)
            raise

    def tearDown(self):
        for p in self.phones:
            p.close()
        self._stop()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def _stop(self):
        if self.proc is not None and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        if self.log_file is not None and not self.log_file.closed:
            self.log_file.close()

    # ---- helpers ----

    def mark(self):
        return os.path.getsize(self.log_path)

    def _since(self, start):
        with open(self.log_path, "rb") as f:
            f.seek(start)
            return f.read().decode("utf-8", "replace")

    def _poll(self, needle, start, timeout):
        deadline = time.monotonic() + timeout
        while True:
            text = self._since(start)
            if needle in text:
                return text
            if self.proc.poll() is not None or time.monotonic() >= deadline:
                return None
            time.sleep(0.05)

    def wait_log(self, needle, start, timeout=10.0):
        text = self._poll(needle, start, timeout)
        if text is None:
            state = "exited" if self.proc.poll() is not None else "alive"
            self.fail("%r not logged (process %s); log since the step started:\n%s"
                      % (needle, state, self._since(start)[-1500:]))
        return text

    def assert_alive(self):
        self.assertIsNone(self.proc.poll(), "test_airplay_host exited with status %r" % (self.proc.poll(),))

    def open_control(self):
        m = self.mark()
        sock = socket.create_connection((HOST, PORT), timeout=5)
        self.wait_log("airplay: connection from", m)
        time.sleep(0.15)   # the session thread registers it before the next connection arrives
        return sock

    def phone(self, verify=True, setup=False, **kw):
        p = Phone(self, **kw)
        self.phones.append(p)
        if verify:
            self.assertTrue(p.verify())
        if setup:
            p.setup_session()
        return p

    def press_media(self):
        fd = os.open(self.fifo, os.O_RDWR | os.O_NONBLOCK)
        try:
            os.write(fd, b"K 126 1\n")
        finally:
            os.close(fd)

    def wait_end(self, p):
        m = self.mark()
        p.close()
        return self.wait_log("airplay: session over", m)

    # ---- logs of the control connection's end ----

    def test_orderly_close_and_reset_are_told_apart(self):
        """An orderly close and a reset are different lines (the log of a failed attempt must tell them apart), and
        the receiver takes the next connection. Release: both are 'the iPhone closed the connection'."""
        m = self.mark()
        sock = self.open_control()
        sock.close()
        seg = self.wait_log("airplay: session over", m)
        self.assertIn("airplay: the iPhone closed the connection", seg)
        self.assertNotIn("connection error", seg)
        m = self.mark()
        sock = self.open_control()
        reset_connection(sock)
        seg = self.wait_log("airplay: session over", m)
        self.assertIn("airplay: connection error:", seg)
        self.assertNotIn("the iPhone closed the connection", seg)
        self.assert_alive()

    def test_auth_setup_is_logged_after_the_send(self):
        """The line that the auth-setup answer was handed to the network is logged by the send. Release: the line says
        "sent" and is logged before the send."""
        p = self.phone()
        priv = x25519.X25519PrivateKey.generate()
        pub = priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
        m = self.mark()
        r = p.ctl.request("POST", "/auth-setup", b"\1" + pub, "application/octet-stream")
        self.assertTrue(r[0].startswith("RTSP/1.0 200"))
        seg = self._since(m)
        self.assertIn("handed to the network", seg)

    # ---- sessions that overlap ----

    def test_second_verified_session_ending_leaves_the_first_ones_picture_and_input(self):
        """A streams (screen connected) and has its event channel; B verifies, sets up nothing and ends. A's screen
        connection stays, frames keep being taken, and the input goes to A again. Release: B is the current session, and
        its end closes the screen stream that belongs to A, and the input has no target."""
        a = self.phone(setup=True)
        a.open_event()
        self.assertTrue(a.screen_setup())
        a.screen_connect()
        a.screen_frame()
        self.wait_log("screen: first frame", 0)
        b = self.phone()
        self.wait_end(b)
        self.assertTrue(a.screen_open(), "the screen stream of A was closed by the end of B")
        m = self.mark()
        a.screen_frame()
        time.sleep(0.4)
        self.assertNotIn("stream ended", self._since(m))
        self.press_media()
        self.assertEqual(a.next_event(), "hidSendReport")
        self.assert_alive()

    def test_the_owner_ends_its_own_stream_when_it_is_not_current(self):
        """A streams; B (newer, verified) is current. A closes: its screen stream goes with it, B is untouched.
        Release: A's end does nothing to its stream (A is not current), the screen listener stays until the process ends."""
        a = self.phone(setup=True)
        self.assertTrue(a.screen_setup())
        a.screen_connect()
        a.screen_frame()
        self.wait_log("screen: first frame", 0)
        b = self.phone()
        m = self.mark()
        a.ctl.close()
        seg = self.wait_log("airplay: session over", m)
        self.wait_log("screen: stream ended", m)
        self.assertNotIn("TEARDOWN", seg)
        self.assert_alive()

    def test_input_follows_the_owner_of_the_picture(self):
        """Input goes to the session whose picture is on screen, else to the current one; a reply goes back on the
        connection that asked. Release: input goes to the newest verified session only."""
        a = self.phone(setup=True)
        a.open_event()
        self.assertTrue(a.screen_setup())
        b = self.phone(setup=True)
        b.open_event()
        self.press_media()
        self.assertEqual(a.next_event(), "hidSendReport")   # A owns the screen
        a.drain()
        self.assertIsNone(b.next_event(0.5))
        self.assertTrue(b.screen_setup())                    # B takes the screen over
        self.press_media()
        self.assertEqual(b.next_event(), "hidSendReport")
        b.drain()
        self.assertIsNone(a.next_event(0.5))
        body = plistlib.dumps({"type": "requestViewArea", "params": {"viewAreaIndex": 0}}, fmt=plistlib.FMT_BINARY)
        a.event.send(b"POST /command RTSP/1.0\r\nCSeq: 1\r\nContent-Length: %d\r\n\r\n" % len(body) + body)
        self.assertEqual(a.next_event(), "updateViewArea")
        self.assertIsNone(b.next_event(0.5))

    def test_an_older_session_cannot_take_the_screen_and_its_teardown_leaves_the_new_one(self):
        """A late screen SETUP on a session that is not current is refused (403, kept from the release); a TEARDOWN and
        an end of the older session leave the newer session's screen alone."""
        a = self.phone(setup=True)
        self.assertTrue(a.screen_setup())
        b = self.phone(setup=True)
        self.assertTrue(b.screen_setup())
        b.screen_connect()
        b.screen_frame()
        self.wait_log("screen: first frame", 0)
        self.assertIsNone(a.screen_setup())   # A is not current any more
        a.teardown([110])
        self.wait_end(a)
        self.assertTrue(b.screen_open())
        m = self.mark()
        b.screen_frame()
        time.sleep(0.4)
        self.assertNotIn("stream ended", self._since(m))

    # ---- event sends ----

    def test_stalled_event_connection_does_not_block_other_sessions(self):
        """The iPhone stops reading its event connection while input keeps coming. A second iPhone must still be able to
        verify (it takes the session lock) while the first one's send is stuck, and the stuck connection is given up
        after the send timeout. Release: the send holds the session lock with no timeout, the second verify waits."""
        a = self.phone(setup=True, small_events=True)
        a.open_event()   # and from here a never reads it
        fd = os.open(self.fifo, os.O_RDWR | os.O_NONBLOCK)
        stop = threading.Event()
        full = []   # when the input fifo stopped taking lines: the input thread is stuck in a send

        def flood():
            line = b"K 126 1\n"
            while not stop.is_set():
                try:
                    os.write(fd, line * 50)
                    del full[:]
                except BlockingIOError:
                    if not full:
                        full.append(time.monotonic())
                    time.sleep(0.02)
                except OSError:
                    return
        t = threading.Thread(target=flood)
        t.start()
        try:
            end = time.monotonic() + 15.0
            while time.monotonic() < end and not (full and time.monotonic() - full[0] > 0.3):
                time.sleep(0.05)
            self.assertTrue(full, "the event send never stalled; the test proves nothing")
            b = Phone(self)
            self.phones.append(b)
            t0 = time.monotonic()
            ok = b.verify(timeout=2.0)   # shorter than the send timeout (3 s)
            self.assertTrue(ok, "a second iPhone cannot verify while an event send waits (%r after %.1f s)"
                            % (ok, time.monotonic() - t0))
        finally:
            stop.set()
            t.join()
            os.close(fd)
        self.wait_log("event send failed", 0, 20.0)       # given up after the send timeout
        self.wait_log("event connection closed", 0, 20.0)
        self.assert_alive()

    # ---- the end of the program ----

    def test_sigterm_with_streams_open_ends_cleanly(self):
        """The program is ended while a session streams (screen and audio open): every stream is closed once, by one
        thread, and the process exits with status 0 in a few seconds. Release: the main thread's audio_stop and the
        session thread's end close the same streams (reported by ThreadSanitizer / AddressSanitizer builds)."""
        a = self.phone(setup=True)
        a.open_event()
        self.assertTrue(a.screen_setup())
        a.screen_connect()
        a.screen_frame()
        self.assertTrue(a.audio_setup())
        self.wait_log("screen: first frame", 0)
        self.proc.send_signal(signal.SIGTERM)
        try:
            rc = self.proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            self.fail("test_airplay_host did not exit after SIGTERM:\n" + self._since(0)[-1500:])
        # a ThreadSanitizer build exits with 66 when it reported anything (here the signal handler's write of g_stop, which
        # the stop flag of cp.h still has as a plain volatile); NBT_AIRPLAY_TSAN=1 lets the status 66 through and the
        # report files are then read by the caller
        ok = (0, 66) if os.environ.get("NBT_AIRPLAY_TSAN") else (0,)
        self.assertIn(rc, ok, self._since(0)[-1500:])

    def test_many_overlapping_sessions_end_in_any_order(self):
        """Sessions that overlap, stream, set up events and end in turn, with input in between: the process lives and
        every session ends."""
        import random
        rnd = random.Random(7)
        for _ in range(2):
            ps = []
            for i in range(4):
                p = self.phone(verify=(i != 2), setup=(i != 2))
                if i != 2:
                    p.open_event()
                    if p.screen_setup():
                        p.screen_connect()
                        p.screen_frame()
                ps.append(p)
                self.press_media()
            rnd.shuffle(ps)
            for p in ps:
                self.press_media()
                self.wait_end(p)
                self.assert_alive()
        self.assert_alive()


if __name__ == "__main__":
    unittest.main()

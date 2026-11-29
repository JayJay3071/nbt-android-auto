"""The private files of the build in local/ (not committed; CI takes the same files from the encrypted
archive local.7z):

  QNX650/                        the QNX SDP 6.5.0 toolchain, if it is not installed in C:\\QNX650 (or NBT_QNX650)
  qnxconfig/                     its license (license/ in it), if it is not installed in C:\\Program Files (x86)\\QNX
                                 Software Systems (or QNX_CONFIGURATION)
  hmi-libs/libAppFramework.A.so  from the NBT's HMI library folder
  hmi-libs/libCoreFramework.A.so
  pem/cert.pem, pem/key.pem, pem/ca.pem   Android Auto TLS identity for the payload; optional: without them the
                                 programs are built but no payload is made
  password.txt                   optional: the car's SSH password (first line, usually ts&SK412) for --install

Fetched by the build itself: NBT-AAD, Mbed TLS, FFmpeg, the CarPlay libraries (build_all.py), and on Windows MinGit
(Git for Windows' portable build, for every git call of the build), pinned and SHA-256 checked, into
local/mingit-<version>/; nothing is installed.
"""
import hashlib
import os
import shutil
import sys
import urllib.request
import zipfile
from pathlib import Path

import build_qnx

ROOT = Path(__file__).resolve().parents[1]
LOCAL = ROOT / "local"
HMI_LIBS = LOCAL / "hmi-libs"
AA_PEM = LOCAL / "pem"
PASSWORD = LOCAL / "password.txt"   # optional: the head unit's root password for build_all.py --install
# MinGit (Git for Windows without the shell and GUI): git for the build on Windows, which has none by default
MINGIT_VERSION = "2.56.1"
MINGIT_URL = ("https://github.com/git-for-windows/git/releases/download/v%s.windows.1/MinGit-%s-64-bit.zip"
              % (MINGIT_VERSION, MINGIT_VERSION))
MINGIT_SHA256 = "4a92850b6e917da4fd010669b614b55dccf5b0ec333a534cc4be4700dfefdafd"   # as in its release notes


def download(url, path, algorithm, expected):
    """url -> path, checked against its pinned digest (an already downloaded file is checked again)."""
    if not path.is_file():
        print("downloading", url, flush=True)
        urllib.request.urlretrieve(url, path)
    digest = hashlib.new(algorithm, path.read_bytes()).hexdigest()
    if digest != expected:
        path.unlink()
        raise SystemExit("%s: %s mismatch, deleted" % (path, algorithm.upper()))
    return digest


def use_mingit():
    """Windows: the pinned MinGit, fetched once into local/mingit-<version>/, first on PATH for this process and the
    programs it starts (every "git" of the build). Elsewhere the system's git."""
    if os.name != "nt":
        return
    folder = LOCAL / ("mingit-" + MINGIT_VERSION)
    if not (folder / "cmd" / "git.exe").is_file():
        archive = LOCAL / ("MinGit-%s-64-bit.zip" % MINGIT_VERSION)
        download(MINGIT_URL, archive, "sha256", MINGIT_SHA256)
        with zipfile.ZipFile(archive) as source:
            for name in source.namelist():
                path = Path(name)
                if path.is_absolute() or ".." in path.parts or ":" in name:
                    raise SystemExit("MinGit archive: unexpected path " + name)
            source.extractall(folder)
        archive.unlink()
    os.environ["PATH"] = str(folder / "cmd") + os.pathsep + os.environ.get("PATH", "")


def marks():
    """(there, missing, optional absent) marks: green check, red cross, yellow dash; plain text where the console
    cannot show them."""
    color = sys.stdout.isatty()
    if color and os.name == "nt":
        os.system("")   # turns on the Windows console's ANSI colours for this process
    try:
        "\u2714\u2718".encode(sys.stdout.encoding or "ascii")
        symbols = ("\u2714", "\u2718", "-")
    except (UnicodeEncodeError, LookupError):
        symbols = ("ok", "X", "-")
    if not color:
        return symbols
    return tuple("\033[%sm%s\033[0m" % (code, symbol) for code, symbol in zip(("32", "31", "33"), symbols))


def checklist(need_payload=False):
    """Check every file the build needs; print the list (marked [local.7z]: CI takes it from there) only when one
    that is needed is missing. need_payload (--install): the three .pem files count as needed. Returns (all needed
    there, payload possible)."""
    windows = os.name == "nt"
    payload = all((AA_PEM / name).is_file() for name in ("cert.pem", "key.pem", "ca.pem"))
    sdp, configuration = build_qnx.find_sdp(), build_qnx.find_configuration()
    items = [
        # (needed, there, what, where CI takes it from)
        (True, build_qnx.toolchain_ok(),
         "QNX SDP 6.5.0 toolchain: %s" % sdp if build_qnx.toolchain_ok() else
         "QNX SDP 6.5.0 toolchain  (in %s, C:/QNX650 or local/QNX650)" % build_qnx.SDP_VARIABLE, "local.7z"),
        (True, build_qnx.license_ok(),
         "its license: %s" % (configuration / "license") if build_qnx.license_ok() else
         "its license  (license/ in %s, C:/Program Files (x86)/QNX Software Systems or local/qnxconfig)"
         % build_qnx.CONFIGURATION_VARIABLE, "local.7z"),
        (True, (HMI_LIBS / "libAppFramework.A.so").is_file(), "local/hmi-libs/libAppFramework.A.so", "local.7z"),
        (True, (HMI_LIBS / "libCoreFramework.A.so").is_file(), "local/hmi-libs/libCoreFramework.A.so", "local.7z"),
        (need_payload, (AA_PEM / "cert.pem").is_file(), "local/pem/cert.pem  (Android Auto, for the payload)",
         "local.7z"),
        (need_payload, (AA_PEM / "key.pem").is_file(), "local/pem/key.pem", "local.7z"),
        (need_payload, (AA_PEM / "ca.pem").is_file(), "local/pem/ca.pem", "local.7z"),
        (False, PASSWORD.is_file(), "local/password.txt  (the car's SSH password for --install; else asked)", "-"),
    ]
    if not windows:
        items.append((True, shutil.which("git") is not None, "git on PATH", "-"))
    complete = all(there for needed, there, _, _ in items if needed)
    if complete:
        if not payload:
            print("note: no local/pem/{cert,key,ca}.pem: the programs are built, but no installer payload is made")
        return complete, payload
    there_mark, missing_mark, absent_mark = marks()
    print("Build: files in local ([local.7z]: CI takes it from local.7z); %s there, %s missing, %s optional"
          % (there_mark, missing_mark, absent_mark))
    for needed, there, what, source in items:
        mark = there_mark if there else (missing_mark if needed else absent_mark)
        where = "" if source == "-" else "[%s]" % source
        print("  %s %-78s %s" % (mark, what.replace("/", "\\") if windows else what, where))
    if not payload and not need_payload:
        print("  (without the three .pem files the programs are built, but no installer payload is made)")
    print("  fetched by the build: NBT-AAD, Mbed TLS, FFmpeg, the CarPlay libraries" +
          (", MinGit %s" % MINGIT_VERSION if windows else ""), flush=True)
    return complete, payload

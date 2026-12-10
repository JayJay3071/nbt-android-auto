"""The private files of the build in local/ (not committed); which ones a run needs depends on its steps:

  QNX650/                        the QNX SDP 6.5.0 toolchain, unless it is installed in C:\\QNX650 (or NBT_QNX650)
  qnxconfig/                     its license (license/ in it), unless it is installed in C:\\Program Files (x86)\\QNX
                                 Software Systems (or QNX_CONFIGURATION)
  hmi-libs/libAppFramework.A.so  from the NBT's HMI library folder
  hmi-libs/libCoreFramework.A.so
  pem/cert.pem, pem/key.pem, pem/ca.pem   Android Auto TLS identity, only to make the installer payload
  password.txt                   the car's SSH password (first line), only for --install
(Compiling needs the toolchain, its license and the two HMI libraries; build_all.py --no-payload needs nothing else.)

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
    """(there, missing) marks: green check, red cross; plain text where the console cannot show them."""
    color = sys.stdout.isatty()
    if color and os.name == "nt":
        os.system("")   # turns on the Windows console's ANSI colours for this process
    try:
        "\u2714\u2718".encode(sys.stdout.encoding or "ascii")
        symbols = ("\u2714", "\u2718")
    except (UnicodeEncodeError, LookupError):
        symbols = ("ok", "X")
    if not color:
        return symbols
    return tuple("\033[%sm%s\033[0m" % (code, symbol) for code, symbol in zip(("32", "31"), symbols))


def checklist(need_pem=True, need_password=True):
    """Check the files the requested steps need; print the list only when one is missing. Returns True when all are
    there. Compiling needs the toolchain, its license and the two HMI libraries (the plugin is always built); the
    Android Auto PEM files are only needed to make the installer payload (need_pem) and the car's password only to
    install on the car (need_password), so a compile-only run needs no car credentials."""
    windows = os.name == "nt"
    sdp, configuration = build_qnx.find_sdp(), build_qnx.find_configuration()
    items = [
        # (there, what)
        (build_qnx.toolchain_ok(),
         "QNX SDP 6.5.0 toolchain: %s" % sdp if build_qnx.toolchain_ok() else
         "QNX SDP 6.5.0 toolchain  (in %s, C:/QNX650 or local/QNX650)" % build_qnx.SDP_VARIABLE),
        (build_qnx.license_ok(),
         "its license: %s" % (configuration / "license") if build_qnx.license_ok() else
         "its license  (license/ in %s, C:/Program Files (x86)/QNX Software Systems or local/qnxconfig)"
         % build_qnx.CONFIGURATION_VARIABLE),
        ((HMI_LIBS / "libAppFramework.A.so").is_file(), "local/hmi-libs/libAppFramework.A.so"),
        ((HMI_LIBS / "libCoreFramework.A.so").is_file(), "local/hmi-libs/libCoreFramework.A.so"),
    ]
    if need_pem:
        items += [
            ((AA_PEM / "cert.pem").is_file(), "local/pem/cert.pem  (Android Auto identity, for the payload)"),
            ((AA_PEM / "key.pem").is_file(), "local/pem/key.pem"),
            ((AA_PEM / "ca.pem").is_file(), "local/pem/ca.pem"),
        ]
    if need_password:
        items.append((PASSWORD.is_file(), "local/password.txt  (the car's SSH password, for --install)"))
    if not windows:
        items.append((shutil.which("git") is not None, "git on PATH"))
    if all(there for there, _ in items):
        return True
    there_mark, missing_mark = marks()
    print("Build: files in local; %s there, %s missing" % (there_mark, missing_mark))
    for there, what in items:
        print("  %s %s" % (there_mark if there else missing_mark, what.replace("/", "\\") if windows else what))
    print("  fetched by the build: NBT-AAD, Mbed TLS, FFmpeg, the CarPlay libraries" +
          (", MinGit %s" % MINGIT_VERSION if windows else ""), flush=True)
    return False

"""The QNX 6.5.0 build VM, booted with QEMU for one build (scripts/build_all.py, on a PC and in CI alike).

The files you provide, in local/ (not committed; CI takes the same files from the encrypted archive local.7z):

  qnx.qcow2                      the VM disk (fetched by you)
  hmi-libs/libAppFramework.A.so  from the NBT's HMI library folder
  hmi-libs/libCoreFramework.A.so
  ssh_config                     Host qnx-build -> 127.0.0.1 port 2222, the VM's build user
  known_hosts                    the VM's host key for [127.0.0.1]:2222
  nbt_qnx_build_rsa              the build user's private key; .pub next to it
  pem/cert.pem, pem/key.pem, pem/ca.pem   Android Auto TLS identity for the payload; optional: without them the
                                 programs are built but no payload is made

Fetched by the build itself: NBT-AAD (build_all.py), and on Windows MinGit (Git for Windows' portable build, for every
git call of the build), 7-Zip and QEMU, pinned releases (SHA-256 / SHA-512 checked), into local/mingit-<version>/,
local/7zip-<version>/ and local/qemu-<version>/; nothing is installed. QEMU is Stefan Weil's
Windows build (qemu.weilnetz.de), unpacked from its installer with 7-Zip. It runs with WHPX ("Windows Hypervisor
Platform" feature) and falls back to plain emulation (TCG, much slower) when WHPX is not there. On Linux / macOS the
QEMU on PATH is used (KVM / HVF). The disk is opened with -snapshot: every build starts from the same clean VM.
"""
import hashlib
import os
import shutil
import socket
import subprocess
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LOCAL = ROOT / "local"
SSH_PORT = 2222
VM_CLOCK = "2011-11-18T00:00:00"   # QNX 6.5.0's license is expired at today's date
QEMU_VERSION = "20260811"
QEMU_URL = "https://qemu.weilnetz.de/w64/qemu-w64-setup-%s.exe" % QEMU_VERSION
# SHA-512 of the installer above, as published next to it (qemu-w64-setup-<version>.sha512)
QEMU_SHA512 = ("5bcf9eed634e8575a37b74f445af41a2fe4106da512d0c30c368301d4c105037"
               "fdfab40a5287367a28a957624cddebbc8c07e16c88ab6634f554cdf3d16bf543")
# 7-Zip for Windows, only to unpack the QEMU installer: 7zr.exe (7z format only) unpacks 7z.exe + 7z.dll (NSIS too)
# from the 7-Zip installer, itself a 7z archive
SEVEN_ZIP_VERSION = "25.01"
SEVEN_ZIP_URL = "https://github.com/ip7z/7zip/releases/download/%s/" % SEVEN_ZIP_VERSION
SEVEN_ZIP_FILES = {"7zr.exe": "27cbe3d5804ad09e90bbcaa916da0d5c3b0be9462d0e0fb6cb54be5ed9030875",
                   "7z2501-x64.exe": "78afa2a1c773caf3cf7edf62f857d2a8a5da55fb0fff5da416074c0d28b2b55f"}
# MinGit (Git for Windows without the shell and GUI): git for the build on Windows, which has none by default
MINGIT_VERSION = "2.56.1"
MINGIT_URL = ("https://github.com/git-for-windows/git/releases/download/v%s.windows.1/MinGit-%s-64-bit.zip"
              % (MINGIT_VERSION, MINGIT_VERSION))
MINGIT_SHA256 = "4a92850b6e917da4fd010669b614b55dccf5b0ec333a534cc4be4700dfefdafd"   # as in its release notes
KEY = LOCAL / "nbt_qnx_build_rsa"
PASSWORD = LOCAL / "password.txt"   # optional: the head unit's root password for build_all.py --install
HMI_LIBS = LOCAL / "hmi-libs"
AA_PEM = LOCAL / "pem"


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


def seven_zip():
    """7z.exe of the pinned 7-Zip, fetched once into local/7zip-<version>/."""
    folder = LOCAL / ("7zip-" + SEVEN_ZIP_VERSION)
    exe = folder / "7z.exe"
    if exe.is_file() and (folder / "7z.dll").is_file():
        return str(exe)
    folder.mkdir(parents=True, exist_ok=True)
    for name, sha256 in SEVEN_ZIP_FILES.items():
        download(SEVEN_ZIP_URL + name, folder / name, "sha256", sha256)
    installer = [name for name in SEVEN_ZIP_FILES if name != "7zr.exe"][0]
    subprocess.run([str(folder / "7zr.exe"), "x", "-y", "-bso0", "-bsp0", "-o" + str(folder), str(folder / installer),
                    "7z.exe", "7z.dll"], check=True)
    if not exe.is_file():
        raise SystemExit("7-Zip: 7z.exe not in " + installer)
    return str(exe)


def known_host_ok():
    if not (LOCAL / "known_hosts").is_file():
        return False
    found = subprocess.run(["ssh-keygen", "-F", "[127.0.0.1]:%d" % SSH_PORT, "-f", str(LOCAL / "known_hosts")],
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return found.returncode == 0 and b"ssh-" in found.stdout


def ssh_config_ok():
    path = LOCAL / "ssh_config"
    if not path.is_file():
        return False
    text = path.read_text(errors="replace").lower().split()
    return "qnx-build" in text and "127.0.0.1" in text and str(SSH_PORT) in text and "user" in text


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
    items = [
        # (needed, there, what, where CI takes it from)
        (True, (LOCAL / "qnx.qcow2").is_file(), r"local\qnx.qcow2  (the VM disk)", "local.7z"),
        (True, (HMI_LIBS / "libAppFramework.A.so").is_file(), r"local\hmi-libs\libAppFramework.A.so",
         "local.7z"),
        (True, (HMI_LIBS / "libCoreFramework.A.so").is_file(), r"local\hmi-libs\libCoreFramework.A.so",
         "local.7z"),
        (True, ssh_config_ok(), r"local\ssh_config  (Host qnx-build, HostName 127.0.0.1, Port 2222, User)", "local.7z"),
        (True, known_host_ok(), r"local\known_hosts  (an entry for [127.0.0.1]:2222)", "local.7z"),
        (True, KEY.is_file(), r"local\nbt_qnx_build_rsa  (private key)", "local.7z"),
        (False, KEY.with_suffix(".pub").is_file(), r"local\nbt_qnx_build_rsa.pub  (public key, in the VM)", "-"),
        (need_payload, (AA_PEM / "cert.pem").is_file(), r"local\pem\cert.pem  (Android Auto, for the payload)",
         "local.7z"),
        (need_payload, (AA_PEM / "key.pem").is_file(), r"local\pem\key.pem", "local.7z"),
        (need_payload, (AA_PEM / "ca.pem").is_file(), r"local\pem\ca.pem", "local.7z"),
        (False, PASSWORD.is_file(), r"local\password.txt  (head unit's root password for --install; else asked)", "-"),
    ]
    if not windows:
        items.append((True, shutil.which("git") is not None, "git on PATH", "-"))
        items.append((True, shutil.which("qemu-system-x86_64") is not None, "qemu-system-x86_64 on PATH", "-"))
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
        print("  %s %-78s %s" % (mark, what if windows else what.replace("\\", "/"), where))
    if (LOCAL / "known_hosts").is_file() and not known_host_ok():
        plain = subprocess.run(["ssh-keygen", "-F", "127.0.0.1", "-f", str(LOCAL / "known_hosts")],
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        if plain.returncode == 0:
            print("  known_hosts has the key for 127.0.0.1 (port 22): SSH looks for [127.0.0.1]:2222, so start that "
                  "line with [127.0.0.1]:2222 instead of 127.0.0.1")
    if not payload and not need_payload:
        print("  (without the three .pem files the programs are built, but no installer payload is made)")
    print("  fetched by the build: NBT-AAD, Mbed TLS, FFmpeg, the CarPlay libraries" +
          (", MinGit %s, 7-Zip %s, QEMU %s" % (MINGIT_VERSION, SEVEN_ZIP_VERSION, QEMU_VERSION) if windows else ""),
          flush=True)
    return complete, payload


def protect_key():
    """Windows' OpenSSH refuses a private key other users can read: restrict the key's ACL to this user."""
    if os.name != "nt":
        os.chmod(KEY, 0o600)
        return
    user = os.environ.get("USERNAME", "")
    # inherited entries off, only this user; explicit entries for Everyone, Authenticated Users and Users (SIDs, any
    # Windows language) removed too, since OpenSSH refuses the key while any of them can read it
    subprocess.run(["icacls", str(KEY), "/inheritance:r", "/grant:r", user + ":F",
                    "/remove:g", "*S-1-1-0", "*S-1-5-11", "*S-1-5-32-545"], check=True, stdout=subprocess.DEVNULL)


def qemu_binary():
    if os.name != "nt":
        return shutil.which("qemu-system-x86_64")
    folder = LOCAL / ("qemu-" + QEMU_VERSION)
    exe = folder / "qemu-system-x86_64.exe"
    if exe.is_file():
        return str(exe)
    installer = LOCAL / ("qemu-w64-setup-%s.exe" % QEMU_VERSION)
    download(QEMU_URL, installer, "sha512", QEMU_SHA512)
    # the installer is an NSIS archive: 7-Zip unpacks it, nothing is installed
    subprocess.run([seven_zip(), "x", "-y", "-bso0", "-bsp0", "-o" + str(folder), str(installer)], check=True)
    shutil.rmtree(folder / "$PLUGINSDIR", ignore_errors=True)
    if not exe.is_file():
        raise SystemExit("QEMU: qemu-system-x86_64.exe not in the unpacked installer (" + str(folder) + ")")
    return str(exe)


def port_free():
    with socket.socket() as probe:
        probe.settimeout(1)
        return probe.connect_ex(("127.0.0.1", SSH_PORT)) != 0


def boot(ssh):
    """Start the VM; return the QEMU process once SSH answers."""
    if not port_free():
        raise SystemExit("127.0.0.1:%d is in use (another VM?): stop it first" % SSH_PORT)
    qemu = qemu_binary()
    accel = (["-accel", "whpx,kernel-irqchip=off", "-accel", "tcg"] if os.name == "nt" else
             ["-accel", "kvm", "-accel", "tcg"] if sys.platform.startswith("linux") else
             ["-accel", "hvf", "-accel", "tcg"])
    log = open(LOCAL / "qemu.log", "w")
    process = subprocess.Popen([qemu, *accel, "-m", "256",
                                "-drive", "file=%s,format=qcow2,if=ide" % (LOCAL / "qnx.qcow2"), "-snapshot",
                                "-nic", "user,model=e1000,hostfwd=tcp:127.0.0.1:%d-:22" % SSH_PORT,
                                "-rtc", "base=" + VM_CLOCK, "-display", "none"],
                               stdout=log, stderr=subprocess.STDOUT)
    print("QEMU started (log: local/qemu.log), waiting for SSH ...", flush=True)
    try:
        return wait_for_ssh(process, ssh)
    except BaseException:
        stop(process)
        raise


# ssh errors that waiting does not fix
SSH_FATAL = ("permission denied", "host key verification failed", "remote host identification has changed",
             "bad owner or permissions", "load key", "no matching", "unable to negotiate", "bad configuration option",
             "could not resolve hostname", "unknown option", "no such file")


# the lines of ssh -v that say which key was tried and what the VM answered
SSH_EXPLAIN = ("load key", "identity file", "offering public key", "server accepts key", "authentications that can",
               "no mutual signature", "unprotected", "bad permissions", "permissions for", "authenticated",
               "send_pubkey", "will attempt key", "skipping", "not accessible", "invalid format",
               "remote software version")


def explain_ssh(ssh):
    """One ssh -v attempt, the key and authentication lines of it: what went wrong, without guessing."""
    try:
        probe = subprocess.run(["ssh", "-v", *ssh, "qnx-build", "true"], stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, timeout=30)
    except subprocess.TimeoutExpired:
        return
    print("ssh -v, key and authentication lines:")
    for line in probe.stdout.decode(errors="replace").splitlines():
        if not line.startswith("debug") or any(word in line.lower() for word in SSH_EXPLAIN):
            print("  " + line)


def wait_for_ssh(process, ssh):
    """Try ssh every 5 s until the VM answers; print each new ssh error, stop at once on one that waiting does not
    fix. A probe that hangs (QEMU accepts the forwarded port before the guest's sshd answers) ends after 30 s."""
    started = time.time()
    last = None
    while time.time() - started < 900:
        if process.poll() is not None:
            raise SystemExit("QEMU ended (exit %d), see local/qemu.log" % process.returncode)
        try:
            probe = subprocess.run(["ssh", *ssh, "qnx-build", "uname -sr"], stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, timeout=30)
            output = probe.stdout.decode(errors="replace").strip()
            if probe.returncode == 0:
                print("VM up after %d s: %s" % (time.time() - started, output), flush=True)
                text = (LOCAL / "qemu.log").read_text(errors="replace").lower()
                if "no accelerator found" in text or "failed to initialize" in text:
                    print("note: no hardware acceleration, QEMU emulates (slow)" +
                          (". Faster: enable 'Windows Hypervisor Platform' (optionalfeatures), reboot."
                           if os.name == "nt" else ""))
                return process
            lines = [line for line in output.splitlines() if line.strip()]
            message = lines[-1] if lines else "ssh exit %d" % probe.returncode
        except subprocess.TimeoutExpired:
            message = "no answer within 30 s (the VM is still booting)"
        if message != last:
            print("  %3d s  ssh: %s" % (time.time() - started, message), flush=True)
            last = message
        if any(fatal in message.lower() for fatal in SSH_FATAL):
            explain_ssh(ssh)
            raise SystemExit("ssh to the VM fails: %s\n(see local/ssh_config, local/known_hosts, "
                             "local/nbt_qnx_build_rsa)" % message)
        time.sleep(5)
    raise SystemExit("the VM did not answer on SSH within 15 minutes, see local/qemu.log")


def stop(process):
    """-snapshot: nothing of the VM is kept, so QEMU is simply ended."""
    process.kill()
    process.wait(timeout=30)


def copy_hmi_libs(ssh):
    """The two HMI libraries into the VM (-snapshot: gone after the build); returns their folder there."""
    folder = ".nbt-build/hmi-libs-local"
    subprocess.run(["ssh", *ssh, "qnx-build", "mkdir -p " + folder], check=True, timeout=60)
    subprocess.run(["scp", "-O", "-q", *ssh, str(HMI_LIBS / "libAppFramework.A.so"),
                    str(HMI_LIBS / "libCoreFramework.A.so"), "qnx-build:" + folder + "/"], check=True, timeout=120)
    return "$HOME/" + folder

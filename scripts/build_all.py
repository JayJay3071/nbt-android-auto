"""Build every program of the installed package from this repository in the QNX 6.5.0 VM, booted with QEMU.

What it does:
  0. checks the files it needs in local/ (scripts/local_vm.py prints the list, with the CI secret of each), boots the
     VM from local/qnx.qcow2 with QEMU (fetched on Windows) and copies the two HMI libraries into it
  1. clones NBT-AAD once into local/reference-nbt-aad at commit 41975f2 (the checkout must stay unmodified)
  2. downloads Mbed TLS 3.6.7 once (SHA-256 checked, cached in local/), applies the legacy-UTCTime patch and the
     QNX configuration; clones FFmpeg n2.8.22 once into local/ for nbt_decoder (files SHA-256 checked, see
     scripts/ffmpeg_qnx.py) and assembles its assembly with yasm 1.3.0 (downloaded once on Windows); clones lwIP
     2.2.1, Monocypher 4.0.2, libopus 1.5.2 and FAAD2 2.11.2 once into local/ for nbt_carplay (commits checked,
     see scripts/carplay_deps.py)
  3. prepares the NBT-AAD core: upstream milestone-7 + scripts/aa_session_overlay.py + patches/*.patch + our
     Mbed TLS crypto backend (src/android_auto/aa_cryptor_mbedtls.cpp)
  4. sends everything plus src/ and scripts/build-qnx.sh to the VM and runs the build there
  5. fetches the programs into build/qnx-build-<time>/ and creates the plugin's text/image files
  6. optionally compares the result with an installer payload (byte by byte, also with symbols stripped)
  7. ends the VM and, with local/pem/{cert,key,ca}.pem, makes the installer payload (installer/make_payload.py)
  8. with --install: installs the payload on the car and reboots the head unit (installer/nbt_aa_installer.py; the
     root password comes from local/password.txt or is asked for at the start, so the rest runs unattended)

Requirements: Python 3.8+, OpenSSH (ssh/scp); --install also paramiko 3.x. On Linux / macOS git and
qemu-system-x86_64 on PATH (on Windows the build fetches its own git, MinGit, and QEMU).
Examples:
  python scripts/build_all.py --install
  python scripts/build_all.py --compare installer/payload
"""
import argparse
import getpass
import hashlib
import io
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request
from pathlib import Path

import local_vm
from aa_session_overlay import harden_session
from carplay_deps import add_carplay_deps
from ffmpeg_qnx import add_ffmpeg
from mbedtls_legacy_time import patch_x509
from mbedtls_empty_name import patch_x509_empty_name

ROOT = Path(__file__).resolve().parents[1]
HOST = "qnx-build"
NBT_AAD_URL = "https://github.com/Sq00ky/Supra-iDrive6-Android-Auto"
NBT_AAD = ROOT / "local/reference-nbt-aad"
NBT_AAD_REVISION = "41975f269b065dbdbc77af9f568387cd22b9ed27"
MBEDTLS_VERSION = "3.6.7"
MBEDTLS_SHA256 = "a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6"
MBEDTLS_URL = ("https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-%s/mbedtls-%s.tar.bz2"
               % (MBEDTLS_VERSION, MBEDTLS_VERSION))
# Mbed TLS options the QNX 6.5 gcc 4.4 cannot build
MBEDTLS_DISABLED = ["MBEDTLS_AESNI_C", "MBEDTLS_HAVE_ASM", "MBEDTLS_PADLOCK_C"]
# payload binaries built here (installer/payload/<name>)
PROGRAMS = {"oneplus_native": "rt", "native_service": "rt", "decode_runner": "rt", "fifo_http": "rt",
            "accessory_window": "rt", "nbt_knob": "rt", "nbt_hwvideo": "rt", "nbt_cluster": "rt",
            "libNbtAndroidAuto.so": "plugin", "nbt_key": "test",
            "nbt_a2i_beep": "test", "nbt_decoder": "rt", "nbt_carplay_probe": "test",
            "nbt_carplay": "rt"}


def git(*args, cwd=None):
    return subprocess.run(["git", *args], cwd=cwd, check=True, stdout=subprocess.PIPE).stdout.decode().strip()


class Archive:
    """Deterministic tar archive (fixed owner, mode and an old timestamp the VM clock accepts)."""

    def __init__(self, path):
        self.tar = tarfile.open(path, "w", format=tarfile.GNU_FORMAT)

    def add(self, name, data, mode=0o600):
        info = tarfile.TarInfo(name)
        info.size, info.mode, info.mtime = len(data), mode, 946684800
        self.tar.addfile(info, io.BytesIO(data))

    def close(self):
        self.tar.close()


def text(path):
    return path.read_bytes().replace(b"\r\n", b"\n")


def add_mbedtls(archive):
    cache = ROOT / "local" / ("mbedtls-%s.tar.bz2" % MBEDTLS_VERSION)
    cache.parent.mkdir(exist_ok=True)
    if not cache.exists():
        print("downloading", MBEDTLS_URL)
        urllib.request.urlretrieve(MBEDTLS_URL, cache)
    if hashlib.sha256(cache.read_bytes()).hexdigest() != MBEDTLS_SHA256:
        raise SystemExit("Mbed TLS archive: SHA-256 mismatch (%s)" % cache)
    top = "mbedtls-" + MBEDTLS_VERSION
    with tarfile.open(cache) as source:
        for item in source:
            path = Path(item.name)
            if path.is_absolute() or ".." in path.parts or path.parts[0] != top:
                raise SystemExit("Mbed TLS archive: unexpected path " + item.name)
            if not item.isfile():
                continue
            data = source.extractfile(item).read()
            if item.name == top + "/library/x509.c":
                data = patch_x509_empty_name(patch_x509(data.decode())).encode()
            if item.name.endswith("/include/mbedtls/mbedtls_config.h"):
                config = data.decode()
                for option in MBEDTLS_DISABLED:
                    config, count = re.subn(r"^#define " + option + r"\s*$", "/* QNX GCC 4.4: disabled " + option + " */",
                                            config, flags=re.M)
                    if count != 1:
                        raise SystemExit("Mbed TLS config: expected exactly one " + option)
                data = config.encode()
            archive.add(item.name, data, 0o700 if item.mode & 0o100 else 0o600)


def fetch_nbt_aad(checkout):
    """Clone NBT-AAD once; check out the pinned commit (fetched if an older clone does not have it)."""
    if not (checkout / ".git").exists():
        print("cloning", NBT_AAD_URL, flush=True)
        subprocess.run(["git", "clone", "--quiet", NBT_AAD_URL, str(checkout)], check=True)
    if git("-C", str(checkout), "rev-parse", "HEAD") == NBT_AAD_REVISION:
        return
    if git("-C", str(checkout), "status", "--porcelain"):
        raise SystemExit("NBT-AAD checkout must be unmodified (the patches are applied to a copy): " + str(checkout))
    if subprocess.run(["git", "-C", str(checkout), "cat-file", "-e", NBT_AAD_REVISION + "^{commit}"],
                      stderr=subprocess.DEVNULL).returncode != 0:
        subprocess.run(["git", "-C", str(checkout), "fetch", "--quiet", "origin"], check=True)
    subprocess.run(["git", "-C", str(checkout), "checkout", "--quiet", NBT_AAD_REVISION], check=True)


def add_nbt_aad(archive, checkout):
    if git("-C", str(checkout), "rev-parse", "HEAD") != NBT_AAD_REVISION:
        raise SystemExit("NBT-AAD checkout must be at commit " + NBT_AAD_REVISION)
    if git("-C", str(checkout), "status", "--porcelain"):
        raise SystemExit("NBT-AAD checkout must be unmodified (the patches are applied to a copy)")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        base = checkout / "milestone-7"
        for folder in ("src", "include"):
            for path in (base / folder).rglob("*"):
                if path.is_file():
                    target = work / "milestone-7" / path.relative_to(base)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(text(path))
        src = work / "milestone-7" / "src"
        # 1. checked edits of the session (stricter protocol phases, TLS error handling)
        session = src / "aa_session.cpp"
        session.write_bytes(harden_session(session.read_bytes().decode()).encode())
        # 2. Mbed TLS crypto backend instead of upstream's OpenSSL one
        (src / "aa_cryptor.cpp").write_bytes(text(ROOT / "src/android_auto/aa_cryptor_mbedtls.cpp"))
        (src / "aa_cryptor.hpp").write_bytes(text(ROOT / "src/android_auto/aa_cryptor.hpp"))
        # 3. patches/*.patch (paths milestone-7/src/...)
        for patch in sorted((ROOT / "patches").glob("*.patch")):
            subprocess.run(["git", "apply", "--whitespace=nowarn", str(patch)], cwd=work, check=True)
            print("applied", patch.name)
        for path in sorted((work / "milestone-7").rglob("*")):
            if path.is_file():
                archive.add("reference/" + path.relative_to(work / "milestone-7").as_posix(), path.read_bytes())


def add_repo_sources(archive):
    for folder in ("src/android_auto", "src/idrive", "src/carplay"):
        for path in sorted((ROOT / folder).rglob("*")):
            if path.is_file() and path.suffix in (".c", ".cpp", ".h", ".hpp"):
                archive.add(path.relative_to(ROOT).as_posix(), text(path))
    archive.add("build-qnx.sh", text(ROOT / "scripts/build-qnx.sh"), 0o700)


def add_expected(archive, payload):
    for name, folder in PROGRAMS.items():
        path = payload / folder / name
        if path.is_file():
            archive.add("expected/" + name, path.read_bytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--compare", type=Path, help="installer payload folder to compare with (e.g. installer/payload)")
    parser.add_argument("--version", help="version of the installer payload (default: today's date)")
    parser.add_argument("--install", action="store_true",
                        help="then install the payload on the car and reboot the head unit")
    parser.add_argument("--car", default="169.254.199.99", help="--install: the head unit's IP address")
    parser.add_argument("--force", action="store_true", help="--install: write every file, also the unchanged ones")
    args = parser.parse_args()

    if (ROOT / ".local").is_dir() and not local_vm.LOCAL.exists():
        raise SystemExit("the private files folder is called local now (it was .local): ren .local local")
    complete, payload = local_vm.checklist(need_payload=args.install)
    if not complete:
        raise SystemExit("missing files in local (above): nothing built")
    car = car_login(args.car) if args.install else None
    local_vm.use_mingit()
    fetch_nbt_aad(NBT_AAD)
    local_vm.protect_key()
    ssh = ["-F", str(local_vm.LOCAL / "ssh_config"), "-o", "UserKnownHostsFile=" + str(local_vm.LOCAL / "known_hosts"),
           "-i", str(local_vm.KEY), "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes"]
    process = local_vm.boot(ssh)
    try:
        out = build(ssh, local_vm.copy_hmi_libs(ssh), args.compare)
    finally:
        local_vm.stop(process)
    if payload:
        version = [args.version] if args.version else []
        subprocess.run([sys.executable, str(ROOT / "installer/make_payload.py"), *version, "--built", str(out),
                        "--pem-dir", str(local_vm.AA_PEM)], check=True)
    if car:
        install_on_car(*car, force=args.force)
    return 0


def installer():
    sys.path.insert(0, str(ROOT / "installer"))
    import nbt_aa_installer
    return nbt_aa_installer


def car_login(host):
    """The head unit's root password, from local/password.txt (first line) or asked for before the build, checked by
    logging in once, so the build runs unattended."""
    tool = installer()
    if tool.paramiko is None:
        raise SystemExit('--install needs paramiko: pip install "paramiko>=3.4,<4"')
    if local_vm.PASSWORD.is_file():
        lines = local_vm.PASSWORD.read_text(encoding="utf-8-sig").splitlines()
        password = lines[0] if lines else ""
    else:
        password = getpass.getpass("root password of the head unit %s: " % host)
    try:
        tool.Nbt(host, 22, "root", password=password).close()
    except tool.InstallError as error:
        raise SystemExit("head unit: %s" % error)
    return host, password


def install_on_car(host, password, force=False):
    """The fresh installer/payload onto the car (as installer --cli install), then the reboot."""
    tool = installer()
    try:
        nbt = tool.Nbt(host, 22, "root", password=password)
        try:
            tool.install(nbt, print, force=force)
            tool.reboot(nbt, print)
        finally:
            nbt.close()
    except tool.InstallError as error:
        raise SystemExit("head unit: %s" % error)


def build(ssh, hmi_libs, compare):
    """The build in the VM (over SSH); returns the local output folder build/qnx-build-<time>."""
    def remote(command, timeout=60):
        return subprocess.run(["ssh", *ssh, HOST, command], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              timeout=timeout)

    probe = remote('test "`uname -s`" = QNX && test "`uname -r`" = 6.5.0 && test "`id -u`" != 0 && echo VM_OK')
    if b"VM_OK" not in probe.stdout:
        raise SystemExit("The host is not a QNX 6.5.0 VM with a non-root user:\n" + probe.stdout.decode(errors="replace"))

    run_id = "qnx-build-" + time.strftime("%Y%m%dT%H%M%S")
    out = ROOT / "build" / run_id
    out.mkdir(parents=True)
    archive_path = out / "source.tar"
    archive = Archive(archive_path)
    add_mbedtls(archive)
    add_nbt_aad(archive, NBT_AAD)
    add_repo_sources(archive)
    try:
        add_ffmpeg(archive)   # FFmpeg for nbt_decoder; without it the other programs are still built
    except (OSError, subprocess.CalledProcessError, SystemExit) as error:
        print("FFmpeg not available, nbt_decoder is skipped:", error)
    try:
        add_carplay_deps(archive)   # lwIP, Monocypher, libopus, FAAD2 for nbt_carplay; without them it is skipped
    except (OSError, subprocess.CalledProcessError, SystemExit) as error:
        print("lwIP / Monocypher not available, nbt_carplay is skipped:", error)
    if compare:
        add_expected(archive, compare.resolve())
    archive.close()

    folder = ".nbt-build/" + run_id
    remote("umask 077; mkdir -p " + folder)
    subprocess.run(["scp", "-O", "-q", *ssh, str(archive_path), "%s:%s/source.tar" % (HOST, folder)],
                   check=True, timeout=300)
    print("building in the VM:", folder, flush=True)
    result = remote("cd %s && tar xf source.tar && HMI_LIBS=%s sh build-qnx.sh" % (folder, hmi_libs), timeout=1800)
    log = result.stdout.decode(errors="replace")
    (out / "build.log").write_text(log, encoding="utf-8")
    print(log[log.find("== oneplus_native"):] if "== oneplus_native" in log else log[-3000:])
    if result.returncode != 0 or "BUILD_QNX_DONE" not in log:
        remote("rm -rf " + folder)   # the log is kept locally; a full VM disk fails the next link (user 2026-11-12)
        raise SystemExit("VM build failed, full log: " + str(out / "build.log"))

    programs = out / "programs"
    programs.mkdir()
    for name in PROGRAMS:
        fetched = subprocess.run(["scp", "-O", "-q", *ssh, "%s:%s/out/%s" % (HOST, folder, name), str(programs / name)],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if fetched.returncode != 0:
            print("not built:", name)
    # every run made a new folder in the VM and nothing removed it: the VM disk filled up ("final link failed: Bad file
    # descriptor", user 2026-11-12). The programs are fetched now, so the folder goes.
    remote("rm -rf " + folder)
    resources = out / "plugin-resources"
    subprocess.run([sys.executable, str(ROOT / "src/idrive/make_aa_entry_resources.py"), str(resources)], check=True)
    shutil.copy(ROOT / "scripts/nbt-aa-boot.sh", programs / "boot.sh")
    shutil.copy(ROOT / "scripts/nbt-aa-restart.sh", programs / "restart.sh")
    print("programs:", programs)
    print("plugin XML/manifest/texts:", resources)
    return out


if __name__ == "__main__":
    raise SystemExit(main())

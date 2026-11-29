# Development guide

This page explains how the pieces are built and how to work on the car safely. **One command builds every program of
the installed package** with the QNX SDP 6.5.0 toolchain on your PC: `python scripts/build_all.py` (see
[Building everything](#building-everything)).
Built from this repository, the programs are byte-identical to the ones in installer 2026.11.10.2 (details below).

## What you need

- **QNX Software Development Platform 6.5.0** for Windows hosts (the win32 installer; its installed folder, e.g.
  `C:\QNX650`, goes to `local\QNX650`). It can be downloaded from QNX; it is not part of this repository. The compiler
  is `qcc -V4.4.2,gcc_ntox86` (C) / `gcc_ntox86_cpp` (C++). See [Setting up QNX 6.5.0](#setting-up-qnx-650) below.
- A Windows, macOS or Linux machine with Python 3.10+ for the installer and the helper scripts.
- An NBT with SSH root access for testing. A few proprietary libraries have to be copied **from your own NBT** for
  linking (see below). Never commit them.

Private files belong in `local/` and build output in `build/`; both are ignored by git.

## Setting up QNX 6.5.0

1. Download **QNX SDP 6.5.0** for Windows hosts (win32) from QNX, the same release (6.5.0 or 6.5.0 SP1) as the
   programs were built with so far.
2. Install it (e.g. to `C:\QNX650`) and activate it, then copy the installed folder to `local\QNX650\` of the
   repository, and `C:\Program Files\QNX Software Systems` (the license, in its `license\` folder; `qcc` stops with
   "license check failed" without it) to `local\qnxconfig\`. The build uses only these two: it sets `QNX_HOST`
   (`local\QNX650\host\win32\x86`), `QNX_TARGET` (`local\QNX650\target\qnx6`), `PATH` and `QNX_CONFIGURATION`
   (`local\qnxconfig`) itself, as `qnx650-env.bat` does.

To compile something by hand, in `cmd`:

```
C:\QNX650\qnx650-env.bat
```
```
qcc -V4.4.2,gcc_ntox86 -O2 -Wall -Wextra src\hello_nbt.c -o hello_nbt
```

## The build on this PC

`python scripts/build_all.py` compiles everything with `local\QNX650` and makes the installer payload when the Android
Auto certificates are there; CI does the same. It first checks the files you provide; when a required one is missing
it prints the checklist (green check: there, red cross: missing, dash: optional) and stops. The files, all in `local\`
(not committed; CI takes the same files from `local.7z`, see [Building on GitHub](#building-on-github)):

| File | Content | In `local.7z` (CI) |
|---|---|---|
| `QNX650\` | the QNX SDP 6.5.0 toolchain, see [Setting up QNX 6.5.0](#setting-up-qnx-650) | yes |
| `qnxconfig\` | its license: a copy of `C:\Program Files\QNX Software Systems` | yes |
| `hmi-libs\libAppFramework.A.so` | from the NBT's HMI library folder | yes |
| `hmi-libs\libCoreFramework.A.so` | from the NBT's HMI library folder | yes |
| `pem\cert.pem`, `pem\key.pem`, `pem\ca.pem` | Android Auto TLS identity, from `rt/` of a release payload (optional: without them no payload; needed for `--install`) | yes |
| `password.txt` | optional: the head unit's root password (first line) for `--install`; without it, it is asked for | no |

The HMI libraries are BMW software from your own NBT (copy them read only from the HMI's library directory): never
commit or publish them.

Fetched by the build itself, once, into `local\`: NBT-AAD at commit 41975f2 (`reference-nbt-aad\`; keep it
unmodified, the build applies our changes to a copy), Mbed TLS, FFmpeg (its compiled libraries are kept in
`ffmpeg-lib-<key>\` and reused), yasm, the CarPlay libraries, and on Windows MinGit 2.56.1 (`mingit-2.56.1\`: Git for
Windows' portable build, used for every git call of the build, so Git need not be installed). All are pinned and
checked (commit, SHA-256); nothing is installed.

## Building on GitHub

`.github/workflows/build.yml` builds everything on each push on a GitHub-hosted Windows runner and uploads the
programs, the plugin resources and the build log as an artifact (the run's page, "Artifacts"). The runner fills
`local/` from one encrypted archive, `local.7z`, and runs `scripts/build_all.py`, as on a PC.

`local.7z` holds the files of [The build on this PC](#the-build-on-this-pc) (not in the repository; at the top of the
archive or in one folder): `QNX650\`, `qnxconfig\`, `hmi-libs\` and `pem\` (without `pem\` no release is made; `password.txt` is
not needed and is ignored). Packed in `local\` with 7-Zip into `local.7z` next to it (ignored by git), AES-encrypted,
file names hidden too (`-mhe=on`; `-p` asks for the password):

```
cd local
```
```
"C:\Program Files\7-Zip\7z.exe" a -mhe=on -p ..\local.7z QNX650 qnxconfig hmi-libs pem
```

Upload it where the runner can download it, e.g. as an asset of a release. To use it on a PC: extract it into
`local\` in the repository folder (7-Zip: "Extract to local\"). Repository secrets (Settings > Secrets and variables >
Actions > Secrets):

| Name | Value |
|---|---|
| `VM_ARCHIVE_URL` | where `local.7z` is downloaded from (the name is from when it held a VM disk) |
| `RES_7Z_PASSWORD` | its password |

On the default branch the workflow also publishes a release `v<date>.<run number>-<first 8 characters of the commit>`:
the Windows installer `NBT-AndroidAuto-Installer-<version>.exe` (one file, the payload inside; built with
`installer/build_windows.ps1`), the Python installer (`nbt_aa_installer.py`, `requirements.txt`, its README and
the `payload/` made by `installer/make_payload.py --built`) as one ZIP, and `SHA256SUMS.txt`. The description links every commit since the previous release of the workflow.
GitHub adds the source archives to every release itself.

The workflow runs on pushes and by hand ("Run workflow"), never for pull requests, so other people's code never gets
the secrets.

## Building everything

Which program is built from which files: [src/README.md](../src/README.md).

Once: the files in `local\` of [The build on this PC](#the-build-on-this-pc). Every build:

```sh
python scripts/build_all.py --compare installer/payload
```

`--compare` is optional (an installer payload, for example unpacked from a release ZIP); `--version` sets the payload's
version (default: today's date); `-j N` runs N compilers at once (default: one per CPU). `--install` also installs the payload on the car and reboots the head unit (the root
password from `local\password.txt`, first line, else it is asked for first; `--car <ip>`, `--force` as in the installer): build and deploy in one command,
`python scripts\build_all.py --install`. The run takes about 5 minutes (most of it Mbed TLS) and leaves:

- `build/qnx-build-<time>/programs/` - all programs for the head unit, plus `boot.sh` / `restart.sh`
- `build/qnx-build-<time>/plugin-resources/` - plugin XML, manifest and the text/image ZIPs
- `build/qnx-build-<time>/build.log` - every compiler command and its output, with the comparison table
- `build/qnx-build-<time>/work/` - the sources as they were compiled
- `installer/payload/` - the installer payload, with the three `.pem` files in `local\pem\`

What `build_all.py` puts together and `scripts/build_qnx.py` compiles:

| Step | What |
|---|---|
| Mbed TLS 3.6.7 | release archive + `scripts/mbedtls_legacy_time.py` (old phone certificate dates) + QNX config (no AES-NI/ASM/PadLock), static libraries |
| NBT-AAD core `libnbt_aa_core.a` | upstream `milestone-7/src` + `scripts/aa_session_overlay.py` + `patches/*.patch` + our `aa_cryptor_mbedtls.cpp` (Mbed TLS instead of OpenSSL) |
| `oneplus_native` | `oneplus_aoa.c` (`-DNBT_AA_TLS_HANDSHAKE -DNBT_AA_CAPTURE`), `aa_video_capture.cpp`, `tls_usb_probe.cpp` + core + Mbed TLS, `-lsocket -lm -lusbdi` |
| `native_service`, `decode_runner` | C, `-O2` |
| `fifo_http`, `accessory_window` | C, no optimisation (as shipped) |
| `nbt_knob`, `nbt_hwvideo`, `nbt_cluster` | C++ `-O1`, with the MOST/DSI client from `knob/ref/` |
| `libNbtAndroidAuto.so` | C++ shared library without exceptions/RTTI, linked against the two HMI libraries |

**Verified on 2026-11-11** against installer 2026.11.10.2: `native_service`, `decode_runner`, `fifo_http`,
`accessory_window`, `nbt_knob`, `nbt_cluster` and `libNbtAndroidAuto.so` are byte-identical, `oneplus_native` is
identical apart from the symbol table (file names). `nbt_hwvideo` differs on purpose: the source has one more
read-only diagnostic option (`--registry-all`, 2026-11-08) than the shipped program.

## Installer and release

1. `build_all.py` runs `python installer/make_payload.py <version> --built build/qnx-build-<time> --pem-dir local/pem`
   itself (with the three PEM files): it collects everything into `installer/payload/` and writes `manifest.json` with SHA-256 per file. The PEM files are
   the public NBT-AAD head-unit identity; take them from `rt/` of a release payload. (Without `--built` the script
   uses the original developer's private build folders.)
2. `installer/build_windows.ps1` builds the Windows .exe, `installer/build_mac.sh` the macOS app (on a Mac).
   paramiko must stay below 4 (the NBT only offers `ssh-rsa`).
3. Test against the VM first: the installer has hidden options `--key <ssh key>` and `--root <test dir>` to install
   below a test folder instead of the system. Then test on a car.

Release assets: the Windows .exe, the Python package ZIP (installer + payload), and SHA-256 sums.

The older test scripts `scripts/Test-QnxTls.py`, `Test-AndroidAutoCore.py` and `Test-AndroidAutoSession.py` still run
the offline TLS and protocol tests (simulated phone) in the VM.

## Working on the car

`tools/nbt_ssh_session.py` keeps one SSH session open (you type the root password in your own terminal; it is never
stored) and `tools/nbt_request.py` sends single commands or scripts through it:

```sh
python tools/nbt_ssh_session.py
python tools/nbt_request.py "tr -d '\015' | sh -s list" --input-file scripts/car-dev-leftovers.sh
```

Pin the NBT host key in `local/nbt_known_hosts` first. The NBT shell lacks many tools (`head`, `printf`, `env`,
`which`); use `sed Nq`, `echo`, `ls -R`. Logs: `sloginfo`, `/fs/ram3/nbt-aa-boot.log`, the package `logs/` folder.

### Safety rules (learned the hard way)

- **Never stop or restart stock processes** such as `io-nme` or `HmiMain3D`. Stop only your own processes, with SIGTERM.
- **Do not revive the WAL sprite overlay** (`experiments/wal-overlay/`): unpaced sprite uploads deadlocked the
  `WalServer` and crashed the NVIDIA driver, which restarted the head unit. Paced ones too: the trip computer box as a
  sprite (one upload a second) ended in a Fifo Parse Error on WalServer's channel (2026-11-26). The box is now
  libnmsdk's subpicture (`docs/DECODER.md`).
- **No standalone EGL experiments** on the car; one crashed it. Never copy VM-only libraries to the car.
- Write files as `.tmp`, compare, then rename. Do not blindly repeat a command whose result is unknown.
- Test new things in RAM (`/fs/ram3/...`) first; it is gone after a restart.
- If the head unit hangs: hold the power button for about 30 s to restart the iDrive.

## Open topics

See [CONTRIBUTING.md](../CONTRIBUTING.md#where-help-is-needed).

# Development guide

This page explains how the pieces are built and how to work on the car safely. **One command builds every program of
the installed package** in the QNX VM: `python scripts/build_all.py` (see [Building everything](#building-everything)).
Built from this repository, the programs are byte-identical to the ones in installer 2026.11.10.2 (details below).

## What you need

- **QNX Software Development Platform 6.5.0 (x86)** installed in a VM disk (`.local/qnx.qcow2`; the build boots it
  with QEMU). It can be downloaded from QNX; it is not part of this repository. The compiler is `qcc -V4.4.2,gcc_ntox86` (C) / `gcc_ntox86_cpp` (C++).
  See [Setting up QNX 6.5.0](#setting-up-qnx-650) below.
- A Windows, macOS or Linux machine with Python 3.10+ for the installer and the helper scripts.
- An NBT with SSH root access for testing. A few proprietary libraries have to be copied **from your own NBT** for
  linking (see below). Never commit them.

Private files belong in `.local/` and build output in `build/`; both are ignored by git.

## Setting up QNX 6.5.0

1. Download **QNX 6.5.0** from QNX.
2. Install it in a VM. This video shows everything you need, step by step:
   [QNX 6.5.0 setup on YouTube](https://www.youtube.com/watch?v=3yjVaIwzPsc&t=182s).
3. Give it an unprivileged build user with key login (the public key from `.local/nbt_qnx_build_rsa.pub` in its
   `~/.ssh/authorized_keys`), and let it start its network and sshd by itself at boot: QEMU's network is DHCP on the
   e1000 card (`wm0`), e.g. in `/etc/rc.d/rc.local`: `dhcp.client -i wm0` and `/usr/sbin/sshd`.
4. The build boots the VM disk with QEMU: a VMware / VirtualBox disk is converted once with
   `qemu-img convert -f vmdk -O qcow2 QNX.vmdk .local/qnx.qcow2`. The clock is not an issue: QEMU starts the VM on
   2011-11-18 (QNX 6.5.0's license is expired at today's date).

The old QNX OpenSSH 5.2 needs `HostKeyAlgorithms +ssh-rsa`, `PubkeyAcceptedAlgorithms +ssh-rsa` and `MACs +hmac-sha1`
(`config/ssh_config.example` has them, only for this host). Environment for a build shell in the VM:

```sh
export QNX_HOST=/usr/qnx650/host/qnx6/x86
export QNX_TARGET=/usr/qnx650/target/qnx6
export PATH=$QNX_HOST/usr/bin:$PATH
```

## The build VM with QEMU

`python scripts/build_all.py` boots the build VM from `.local\qnx.qcow2` itself, builds, ends the VM, and makes the
installer payload when the Android Auto certificates are there. No VMware / VirtualBox and no host-only network; CI
does the same. It first checks the files you provide; when a required one is missing it prints the checklist (green check: there, red cross: missing, dash: optional) and stops. The
files, all in `.local\` (not committed; the CI secret with the same content in brackets):

| File | Content | |
|---|---|---|
| `qnx.qcow2` | the VM disk (fetch it however you get it) | `VM_ARCHIVE_URL` + `RES_7Z_PASSWORD` |
| `hmi-libs\libAppFramework.A.so` | from the NBT's HMI library folder | `HMI_LIBAPPFRAMEWORK` |
| `hmi-libs\libCoreFramework.A.so` | from the NBT's HMI library folder | `HMI_LIBCOREFRAMEWORK` |
| `ssh_config` | from `config/ssh_config.example`, with the VM's build user | `QNX_USER` |
| `known_hosts` | `[127.0.0.1]:2222 ssh-rsa AAAA...`: the VM's host key | `QNX_HOST_KEY` |
| `nbt_qnx_build_rsa` | the build user's private key (its ACL is set to you only: Windows' OpenSSH requires it) | `QNX_SSH_KEY` |
| `nbt_qnx_build_rsa.pub` | its public half (optional, for reference; it is in the VM) | - |
| `pem\cert.pem`, `pem\key.pem`, `pem\ca.pem` | Android Auto TLS identity, from `rt/` of a release payload (optional: without them no payload; needed for `--install`) | `HU_CERT_PEM`, `HU_KEY_PEM`, `HU_CA_PEM` |
| `password.txt` | optional: the head unit's root password (first line) for `--install`; without it, it is asked for | - |

The HMI libraries are BMW software from your own NBT (copy them read only from the HMI's library directory): never
commit or publish them.

Fetched by the build itself, once, into `.local\`: NBT-AAD at commit 41975f2 (`reference-nbt-aad\`; keep it
unmodified, the build applies our changes to a copy), Mbed TLS, FFmpeg and the CarPlay libraries, and on Windows
MinGit 2.56.1 (`mingit-2.56.1\`: Git for Windows' portable build, used for every git call of the build, so Git need not
be installed), 7-Zip 25.01 (`7zip-25.01\`, only to unpack QEMU) and QEMU: a pinned release of Stefan Weil's Windows build (`QEMU_VERSION` in
`scripts/local_vm.py`), unpacked from its installer into `.local\qemu-<version>\`. All are pinned and checked
(commit, SHA-256 / SHA-512); nothing is installed. QEMU runs with WHPX (Windows feature "Windows Hypervisor Platform";
enable it in `optionalfeatures`, reboot) and falls back to plain emulation, much slower, when WHPX is not there. On
Linux / macOS `git` and the `qemu-system-x86_64` on PATH are used (KVM / HVF). The disk is opened with `-snapshot`: every build
starts from the same clean VM; QEMU's output goes to `.local\qemu.log`.

To start the VM by hand (e.g. to look around in it):

```
qemu-system-x86_64 -accel whpx,kernel-irqchip=off -m 256 -drive file=qnx.qcow2,format=qcow2,if=ide -nic user,model=e1000,hostfwd=tcp::2222-:22 -rtc base=2011-11-18T00:00:00 -display none
```

then `ssh -F .local/ssh_config -i .local/nbt_qnx_build_rsa -o UserKnownHostsFile=.local/known_hosts qnx-build`.

## Building on GitHub

`.github/workflows/build.yml` builds everything on each push on a GitHub-hosted Ubuntu runner and uploads the programs,
the plugin resources and the build log as an artifact (the run's page, "Artifacts"). The runner writes the secrets
below into the `.local\` files of [The build VM with QEMU](#the-build-vm-with-qemu) and runs `scripts/build_all.py`,
as on a PC (QEMU with KVM).

The VM disk is not in the repository: the runner downloads `res.7z` (the VM disk `qnx.qcow2`, AES-encrypted with a
password; packed with `7z a -mhe=on -p res.7z qnx.qcow2`, so even the file names stay hidden) from a release. Converting
a VMware disk: see [Setting up QNX 6.5.0](#setting-up-qnx-650).

Repository secrets (Settings > Secrets and variables > Actions > Secrets):

| Name | Value |
|---|---|
| `RES_7Z_PASSWORD` | the password of `res.7z` and of the two library archives |
| `QNX_SSH_KEY` | the build user's private key (the contents of `nbt_qnx_build_rsa`) |
| `QNX_HOST_KEY` | the VM's public host key, the contents of its `/etc/ssh/ssh_host_rsa_key.pub` |
| `QNX_USER` | the VM's build user (not root) |
| `HMI_LIBAPPFRAMEWORK` | `libAppFramework.A.7z` (`libAppFramework.A.so` from the NBT, encrypted with the same password), base64-encoded |
| `HMI_LIBCOREFRAMEWORK` | `libCoreFramework.A.7z` (`libCoreFramework.A.so`), base64-encoded |
| `VM_ARCHIVE_URL` | where `res.7z` is downloaded from |
| `HU_CERT_PEM`, `HU_KEY_PEM`, `HU_CA_PEM` | the contents of `cert.pem`, `key.pem`, `ca.pem` from `rt/` of a release payload (the public NBT-AAD head-unit identity); without them no release is made |

A secret holds at most 48 KB. Base64 of a file in PowerShell, to the clipboard:
`[Convert]::ToBase64String([IO.File]::ReadAllBytes("$PWD\libCoreFramework.A.7z")) | Set-Clipboard`

On the default branch the workflow also publishes a release `v<date>.<run number>-<first 8 characters of the commit>`:
the Windows installer `NBT-AndroidAuto-Installer-<version>.exe` (one file, the payload inside; built on a Windows runner
with `installer/build_windows.ps1`), the Python installer (`nbt_aa_installer.py`, `requirements.txt`, its README and
the `payload/` made by `installer/make_payload.py --built`) as one ZIP, and `SHA256SUMS.txt`. The description links every commit since the previous release of the workflow.
GitHub adds the source archives to every release itself.

The workflow runs on pushes and by hand ("Run workflow"), never for pull requests, so other people's code never gets
the secrets.

## Building everything

Which program is built from which files: [src/README.md](../src/README.md).

Once: the files in `.local\` of [The build VM with QEMU](#the-build-vm-with-qemu). Every build:

```sh
python scripts/build_all.py --compare installer/payload
```

`--compare` is optional (an installer payload, for example unpacked from a release ZIP); `--version` sets the payload's
version (default: today's date). `--install` also installs the payload on the car and reboots the head unit (the root
password from `.local\password.txt`, first line, else it is asked for first; `--car <ip>`, `--force` as in the installer): build and deploy in one command,
`python scripts\build_all.py --install`. The run takes about 5 minutes (most of it Mbed TLS) and leaves:

- `build/qnx-build-<time>/programs/` - all programs for the head unit, plus `boot.sh` / `restart.sh`
- `build/qnx-build-<time>/plugin-resources/` - plugin XML, manifest and the text/image ZIPs
- `build/qnx-build-<time>/build.log` - the full VM log with the comparison table
- `installer/payload/` - the installer payload, with the three `.pem` files in `.local\pem\`

What `build_all.py` puts together (on your PC) and `scripts/build-qnx.sh` compiles (in the VM):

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

1. `build_all.py` runs `python installer/make_payload.py <version> --built build/qnx-build-<time> --pem-dir .local/pem`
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

Pin the NBT host key in `.local/nbt_known_hosts` first. The NBT shell lacks many tools (`head`, `printf`, `env`,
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

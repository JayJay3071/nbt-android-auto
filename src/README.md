# Source map

What runs on the head unit, which source files it is built from, and how the parts talk to each other. Build commands
and the QNX setup are in [docs/DEVELOPMENT.md](../docs/DEVELOPMENT.md). Old experiments are in
[experiments/](../experiments/), not here.

## The processes on the NBT

```
boot.sh (scripts/nbt-aa-boot.sh, started by the HMI plugin 15 s after the HMI)
 ├─ native_service ............ supervisor: finds the phone, starts one session after the other
 │   ├─ accessory_window ...... keeps the stock USB stack away from the phone (whole service life)
 │   ├─ nbt_knob .............. iDrive controller (MOST, observe-only) ──▶ input.fifo
 │   └─ per session:
 │       ├─ oneplus_native --switch-aa      phone ▶ Android Open Accessory mode
 │       ├─ fifo_http                       annexb.fifo ▶ http://127.0.0.1:18765
 │       ├─ decode_runner ▶ NmeCmdLine      stock Cinemo player draws into the stock video window
 │       ├─ nbt_hwvideo                     VideoApp (MOST) shows that window in front of iDrive
 │       └─ oneplus_native --capture-video  the Android Auto session:
 │             USB ▶ TLS/protocol (NBT-AAD core) ▶ H.264 ▶ annexb.fifo
 │             input.fifo ▶ key events ▶ phone
 │             navigation status ▶ nav.state
 └─ nbt_cluster ............... nav.state ▶ instrument cluster (MOST HUDTerminal): arrow, distance, street, shields,
                                roundabout exits, lanes (nav.state from Android Auto or from nbt_carplay)
libNbtAndroidAuto.so (loader) ▶ libNbtAndroidAutoMain.so (HMI plugin, slot A or B) ▶ page, settings, About, boot.sh
```

Runtime directory: `/fs/ram3/nbt-aa-native` (RAM). Installed package: `/var/opt/hmi/data/rw/NbtAndroidAutoRT` (the
settings, and the slots `slot-a/` and `slot-b/`, each a complete version) and `/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto`
(the loader and the manifest).

## Programs and their sources

| Program | Sources | Notes |
|---|---|---|
| `native_service` | `android_auto/nbt_native_service.c` | Start here: the file header explains the whole session flow and the mode files. |
| `oneplus_native` | `android_auto/oneplus_aoa.c` (main, USB/AOA), `android_auto/tls_usb_probe.cpp` (TLS over USB), `android_auto/aa_video_capture.cpp` (session glue: video queue, controller input, navigation), `android_auto/aa_cryptor_mbedtls.cpp` + the NBT-AAD core | Built with `-DNBT_AA_TLS_HANDSHAKE -DNBT_AA_CAPTURE`. |
| `fifo_http` | `android_auto/nbt_fifo_http.c` | |
| `decode_runner` | `android_auto/nbt_decode_runner.c` | Explains the NmeCmdLine options and why decoding stays in software. |
| `accessory_window` | `android_auto/accessory_window.c` | Adapted from NBT-AAD. |
| `nbt_knob` | `android_auto/knob/nbt_knob.cpp` + `knob/ref/` | |
| `nbt_hwvideo` | `android_auto/knob/nbt_hwvideo.cpp` + `knob/ref/` | Background: [docs/HW-VIDEO-PATH.md](../docs/HW-VIDEO-PATH.md). |
| `nbt_decoder` | `android_auto/decoder/nbt_decoder.c` + FFmpeg 2.8.22 (`decoder/ffmpeg/`, `scripts/ffmpeg_qnx.py`, `scripts/build_qnx.py`) | Decoder mode (default, `decoder.off` = the old path). Background: [docs/DECODER.md](../docs/DECODER.md). |
| `nbt_cluster` | `android_auto/knob/nbt_cluster.cpp` + `knob/ref/` | This project's version (roundabout exits and lanes for CarPlay). Background: [docs/CLUSTER-HUDTERMINAL.md](../docs/CLUSTER-HUDTERMINAL.md). |
| `nbt_carplay` | `carplay/` + lwIP, Monocypher, Mbed TLS, libopus, FAAD2 | An iPhone instead of an Android phone: the whole CarPlay session, same FIFOs and state files. GPLv3. Its route guidance for the cluster (`cp_iap2.c`, `nav.state`) is this project's. Background: [docs/CARPLAY.md](../docs/CARPLAY.md). |
| `libnbt_a2i_shim.so` | `carplay/nbt_a2i_shim.c`, `scripts/nbt-a2i-shim.sh` | CarPlay calls in the car's hands-free audio while "Maintain Bluetooth" is ticked. GPLv3. |
| `nbt_phone`, `nbt_phone_usb` | `android_auto/phone/` (`nbt_phone.c`, `nbt_phone_usb.c`, `phone_update.c`), the app in `../android/` | "Install update from phone": the NBT Updater app sends a release over USB, into the slot not running. `phone_update.c`'s header has the protocol; PC test `android_auto/phone/test_phone_update.py`. `nbt_phone.c` GPLv3, `nbt_phone_usb.c` adapted from NBT-AAD. |
| `nbt_reset` | `idrive/reboot/nbt_reset.c`, `idrive/reboot/hsfz.h` | "Reboot": diagnostic reset through the head unit's own diagnostic server. GPLv3. [idrive/reboot/README.md](idrive/reboot/README.md). |
| `libNbtAndroidAutoMain.so` | `idrive/aa_entry_plugin.cpp`, `idrive/nbt_image_abi.hpp`, `idrive/NbtAndroidAuto.xml`, `idrive/make_aa_entry_resources.py` | The plugin, in a slot. Links against two libraries from the head unit (see DEVELOPMENT.md). |
| `libNbtAndroidAuto.so` | `idrive/aa_loader.c`, `idrive/NbtAndroidAuto.manifest` | The loader iDrive loads: picks the slot, the USB stick, the broken mark; no library named. |

`android_auto/knob/ref/` is the MOST/DSI client and iDrive controller decoder from NBT-AAD (PolyForm Noncommercial,
notices kept in every file), adapted to this NBT.

`scripts/nbt-aa-boot.sh` (installed as `boot.sh`) starts with this project's restart guard: a head unit that
restarted three times in a row within three minutes of the service's start gets its next start without the service
(`boot.guard`, see the README).

## Kept in source, not built

The sound path of the versions 2026.11.24.2 to 2026.11.28 made the phone a Bluetooth music device of the car, with
title and cover under Multimedia. Since 2026.12.08 the sound is Valentin Radu's own audio source over USB, and these
files are neither built nor installed: `android_auto/nbt_a2i_play.c`, `nbt_aa_wms.c`, `nbt_ipod_tap.c`,
`nbt_aa_ipod.c`, `nbt_bt_inject.c`, with `scripts/nbt-aa-iap.sh`, `scripts/nbt-aa-bt-inject.sh` and `config/mfl.map`.
How that path was found out: [docs/history/HANDOFF-2026-11-12-AUDIO-STABILITY.md](../docs/history/HANDOFF-2026-11-12-AUDIO-STABILITY.md)
and [docs/history/HANDOFF-2026-11-24-IPOD-OVER-BLUETOOTH.md](../docs/history/HANDOFF-2026-11-24-IPOD-OVER-BLUETOOTH.md).

## The Android Auto core (not in this folder)

The protocol itself (version exchange, TLS, service discovery, channels) is **NBT-AAD's `AASession`**
([Sq00ky/Supra-iDrive6-Android-Auto](https://github.com/Sq00ky/Supra-iDrive6-Android-Auto), `milestone-7/src`, commit
`41975f2`). It is compiled from that upstream checkout with these changes:

- `android_auto/aa_cryptor_mbedtls.cpp` replaces upstream `aa_cryptor.cpp` (Mbed TLS 3.6.7 instead of OpenSSL).
- `scripts/aa_session_overlay.py` applies checked edits to upstream `aa_session.cpp` (stricter phase checks, TLS errors).
- [patches/nbt-aad-aa_session-byebye.patch](../patches/) adds the clean session end (`postByeBye`, ByeByeRequest /
  ByeByeResponse) that `aa_video_capture.cpp` uses.
- [patches/nbt-aad-sdr_builder-pixel-aspect.patch](../patches/) adds the pixel aspect ratio for the wide picture mode.
- [patches/nbt-aad-sdr_builder-video-fps.patch](../patches/) lets the service ask the phone for 60 fps (`NBT_VID_FPS`).
- [patches/nbt-aad-sdr_builder-driver-position.patch](../patches/) sends the driver's position (left / right) from
  `NBT_DRIVER_POSITION` (native_service: the car's driving side).
- [patches/nbt-aad-aa_session-video-acks.patch](../patches/) acknowledges video frames once the decoder took them (flow control).

`scripts/build_all.py` applies all of this automatically and builds every program (see DEVELOPMENT.md).
- `scripts/mbedtls_legacy_time.py` patches Mbed TLS to accept the old UTCTime format of some phone certificates.

## Tests and diagnostics (VM)

- `android_auto/test_*.c(pp)`: offline tests run in the QNX VM by `scripts/Test-QnxTls.py`,
  `scripts/Test-AndroidAutoCore.py` and `scripts/Test-AndroidAutoSession.py` (TLS in memory, a simulated phone,
  certificate formats, H.264 splitting, decoder supervision).
- `android_auto/usb_inventory.c`, `connection_inventory.c`, `tls_capabilities.c`: read-only diagnostics used while
  exploring the head unit.
- `idrive/check_plugin.c`: loads a plugin library in the VM to check its symbols, without starting it.
- `hello_nbt.c`: toolchain smoke test (`build.cmd`).

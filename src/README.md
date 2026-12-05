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
 │   ├─ nbt_decoder ........... annexb.fifo ▶ the head unit's video interface, 1280x480 (started once, kept)
 │   └─ per session:
 │       ├─ nbt_android_auto --switch-aa      phone ▶ Android Open Accessory mode
 │       ├─ nbt_carplay                     an iPhone instead: the whole CarPlay session, same FIFOs and state files
 │       ├─ fifo_http                       annexb.fifo ▶ http://127.0.0.1:18765
 │       ├─ decode_runner ▶ NmeCmdLine      stock Cinemo player draws into the stock video window
 │       ├─ nbt_hwvideo                     VideoApp (MOST) shows that window in front of iDrive
 │       └─ nbt_android_auto --capture-video  the Android Auto session:
 │             USB ▶ TLS/protocol (NBT-AAD core) ▶ H.264 ▶ annexb.fifo
 │             input.fifo ▶ key events ▶ phone
 │             navigation status ▶ nav.state, media status ▶ media.state
 │             media sound (PCM) ▶ audio.fifo
 │   └─ nbt_a2i_play .......... audio.fifo ▶ car amplifier (A2I); in iPod mode this is nbt_aa_wms (SBC sound device)
 ├─ iap.sh (iPod-over-Bluetooth mode, scripts/nbt-aa-iap.sh)
 │   ├─ nbt_ipod_tap .......... in front of the Bluetooth audio driver: phone counts as Apple device, sound = nbt_aa_wms
 │   └─ nbt_aa_ipod ........... Apple driver stand-in: titles, cover, length, skip keys (from media.state)
 └─ nbt_cluster ............... nav.state ▶ instrument cluster (MOST HUDTerminal): arrow, distance, street, shields
libNbtAndroidAuto.so (HMI plugin) ▶ menu entry, status page (reads /fs/ram3/nbt-aa-state), decoder and restart buttons
 └─ nbt_reset ................. "Restart NBT": diagnostic reset of the head unit through the car's gateway
```

Runtime directory: `/fs/ram3/nbt-aa-native` (RAM). Installed package: `/var/opt/hmi/data/rw/NbtAndroidAutoRT` and
`/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto`.

## Programs and their sources

| Program | Sources | Notes |
|---|---|---|
| `native_service` | `android_auto/nbt_native_service.c` | Start here: the file header explains the whole session flow and the mode files. |
| `nbt_android_auto` | `android_auto/nbt_android_auto.c` (main, USB/AOA), `android_auto/tls_usb_probe.cpp` (TLS over USB), `android_auto/aa_video_capture.cpp` (session glue: video queue, controller input, navigation), `android_auto/aa_audio.cpp` (Android Auto audio over A2I, see docs/AA-AUDIO-PLAN.md), `android_auto/aa_cryptor_mbedtls.cpp` + the NBT-AAD core | Built with `-DNBT_AA_TLS_HANDSHAKE -DNBT_AA_CAPTURE`. |
| `fifo_http` | `android_auto/nbt_fifo_http.cpp` | |
| `decode_runner` | `android_auto/nbt_decode_runner.cpp` | Explains the NmeCmdLine options and why decoding stays in software. |
| `accessory_window` | `android_auto/accessory_window.c` | Adapted from NBT-AAD. |
| `nbt_knob` | `android_auto/knob/nbt_knob.cpp` + `knob/ref/` | |
| `nbt_hwvideo` | `android_auto/knob/nbt_hwvideo.cpp` + `knob/ref/` | Background: [docs/HW-VIDEO-PATH.md](../docs/HW-VIDEO-PATH.md). |
| `nbt_decoder` | `android_auto/decoder/nbt_decoder.c` + FFmpeg 2.8.22 (`decoder/ffmpeg/`, `scripts/ffmpeg_qnx.py`, `scripts/build-ffmpeg-qnx.sh`) | Decoder mode (default, `decoder.off` = the old path). Background: [docs/DECODER.md](../docs/DECODER.md). |
| `nbt_a2i_play` | `android_auto/nbt_a2i_play.c` | JayJay3071's sound path (opt-in build): media sound into the amplifier (`sound.args`, `sound.nostop`). |
| `nbt_aa_wms` | `android_auto/nbt_aa_wms.c` | SBC encoder + sound device `/dev/wms/nbtaa` for the iPod mode. |
| `nbt_ipod_tap` | `android_auto/nbt_ipod_tap.c` | Filter in front of `/fs/avrcp0` (iPod mode). |
| `nbt_aa_ipod` | `android_auto/nbt_aa_ipod.c` | Takes `/fs/btipod`: track info and skip keys (iPod mode). |
| `nbt_bt_inject` | `android_auto/nbt_bt_inject.c` | Older alternative: titles on the phone's normal Bluetooth entry (when the iPod mode is off). |
| `nbt_cluster` | `android_auto/knob/nbt_cluster.cpp` + `knob/ref/` | Background: [docs/CLUSTER-HUDTERMINAL.md](../docs/CLUSTER-HUDTERMINAL.md). |
| `libNbtAndroidAuto.so` | `idrive/aa_entry_plugin.cpp`, `idrive/nbt_image_abi.hpp`, `idrive/NbtAndroidAuto.xml`, `idrive/NbtAndroidAuto.manifest`, `idrive/make_aa_entry_resources.py` | Links against two libraries from the head unit (see DEVELOPMENT.md). |

How the sound and the iPod mode were found out: [docs/history/HANDOFF-2026-11-12-AUDIO-STABILITY.md](../docs/history/HANDOFF-2026-11-12-AUDIO-STABILITY.md)
and [docs/history/HANDOFF-2026-11-24-IPOD-OVER-BLUETOOTH.md](../docs/history/HANDOFF-2026-11-24-IPOD-OVER-BLUETOOTH.md).

`android_auto/knob/ref/` is the MOST/DSI client and iDrive controller decoder from NBT-AAD (PolyForm Noncommercial,
notices kept in every file), adapted to this NBT.

## The Android Auto core (not in this folder)

The protocol itself (version exchange, TLS, service discovery, channels) is **NBT-AAD's `AASession`**
([Sq00ky/Supra-iDrive6-Android-Auto](https://github.com/Sq00ky/Supra-iDrive6-Android-Auto), `milestone-7/src`, commit
`cd1d9f8`). It is compiled from that upstream checkout with these changes:

- `android_auto/aa_cryptor_mbedtls.cpp` replaces upstream `aa_cryptor.cpp` (Mbed TLS 3.6.7 instead of OpenSSL).
- `scripts/aa_session_overlay.py` applies checked edits to upstream `aa_session.cpp` (stricter phase checks, TLS errors).
- [patches/nbt-aad-sdr_builder-pixel-aspect.patch](../patches/) adds the pixel aspect ratio for the wide picture mode.
- [patches/nbt-aad-sdr_builder-video-fps.patch](../patches/) lets the service ask the phone for 60 fps (`NBT_VID_FPS`).
- [patches/nbt-aad-aa_session-video-acks.patch](../patches/) acknowledges video frames once the decoder took them (flow control).
- [patches/jayjay-41975f2/](../patches/jayjay-41975f2/) holds JayJay3071's flow-control / media patch for the older core
  41975f2. It is not applied: the pinned core cd1d9f8 plus the patches above cover video acks and the media status.

`scripts/build_all.py` applies all of this automatically and builds every program (see DEVELOPMENT.md).
- `scripts/mbedtls_legacy_time.py` patches Mbed TLS to accept the old UTCTime format of some phone certificates.

## Tests and diagnostics (VM)

- `android_auto/test_*.c(pp)`: offline tests run in the QNX VM by `scripts/Test-QnxTls.py`,
  `scripts/Test-AndroidAutoCore.py` and `scripts/Test-AndroidAutoSession.py` (TLS in memory, a simulated phone,
  certificate formats, H.264 splitting, decoder supervision).
- `android_auto/usb_inventory.c`, `connection_inventory.cpp`, `tls_capabilities.cpp`: read-only diagnostics used while
  exploring the head unit.
- `idrive/check_plugin.cpp`: loads a plugin library in the VM to check its symbols, without starting it.
- `hello_nbt.cpp`: toolchain smoke test (`python3 scripts/qnx_vm_setup.py smoke-build`).

# Notices

## This project

Copyright (c) 2026 Valentin Radu, JayJay3071 and the NBT Android Auto contributors

Since version 2026.12.08 this repository is built on valinet's fork of it
(<https://github.com/valinet/nbt-android-auto>, commit `fbab094` of 2026-12-04), and it is licensed as that fork is:
under the PolyForm Noncommercial License 1.0.0 (see
[LICENSE-PolyForm-Noncommercial-1.0.0.md](LICENSE-PolyForm-Noncommercial-1.0.0.md),
`SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0`), except the files listed under
[GPLv3 parts by Valentin Radu](#gplv3-parts-by-valentin-radu) and [GPLv3 files of this project](#gplv3-files-of-this-project),
which are licensed under the GNU General Public License version 3. A file that carries an
`SPDX-License-Identifier` line is under the license named there.

Most of the files under the PolyForm Noncommercial License were written or reworked by Valentin Radu in his fork
(the service, the sound path, `nbt_knob` with the instrument cluster's lists, the iDrive pages, the build scripts);
they also contain code of this project's earlier versions and, where listed under [NBT-AAD](#nbt-aad), of NBT-AAD.
Changes this project made to them since (the restart guard in `scripts/nbt-aa-boot.sh`, the radio panel's skip keys
and the call list on a roller turn in `src/android_auto/knob/nbt_knob.cpp`) are under the license of the file.

Required Notice: Copyright (c) 2026 the NBT Android Auto contributors

Required Notice: Copyright (c) 2026 Valentin Radu <valentin.radu@valinet.ro>

Required Notice: Copyright (c) 2026 JayJay3071 and the NBT Android Auto contributors

Earlier versions: until 2026.11.24 the whole project was under the PolyForm Noncommercial License 1.0.0. In the
versions 2026.11.26 to 2026.11.28 this project's own code was under GPL-3.0-only, with Valentin Radu's agreement of
2026-11-25 for the parts of his fork those versions contained
(<https://github.com/JayJay3071/nbt-android-auto/issues/8#issuecomment-7148918117>). The published versions keep the
license they were published under.

## Binary releases

The installer and the payload of a release contain programs built from all parts of this repository. They are
distributed under the PolyForm Noncommercial License 1.0.0 (see
[LICENSE-PolyForm-Noncommercial-1.0.0.md](LICENSE-PolyForm-Noncommercial-1.0.0.md)): free for private and other
noncommercial use, no commercial use. The NBT-AAD parts and the fork's files require that; this project's own code is
included by its copyright holder; Valentin Radu's GPL programs are included under his permission, granted on
2026-11-24 (<https://github.com/JayJay3071/nbt-android-auto/issues/8#issuecomment-7147670516>), reproduced here in full
and unmodified, and also kept as [PERMISSION-valinet-binary-releases.txt](PERMISSION-valinet-binary-releases.txt):

```
Additional Permission for Binary Releases

I, Valentin Radu <valentin.radu@valinet.ro>, copyright holder 
of the files listed below (the "Contributions"), licensed under 
GPL-3.0-only, grant JayJay3071 the following additional permission:

1. You may compile the Contributions together with [nbt-android-auto](https://github.com/JayJay3071/nbt-android-auto) 
   and distribute the resulting binary releases of
   nbt-android-auto under the PolyForm Noncommercial License 1.0.0,
   without the GPL-3.0 conditions applying to those binaries.

2. Recipients of those binary releases receive a license to them
   from me under the PolyForm Noncommercial License 1.0.0.

3. Conditions. Every binary release must include:
   a) the Required Notice below;
   b) the full text of this permission;
   c) a link to [https://github.com/JayJay3071/nbt-android-auto], where the Contributions are
      available in source form under GPL-3.0-only.
   If the software has an About screen, credits screen, or
   similar user-visible information, items a) through c) must be
   reproduced there in full, unmodified.

4. This permission does not allow:
   a) distributing the Contributions in source form under any
      license other than GPL-3.0-only;
   b) granting commercial licenses to, or relicensing, the
      Contributions under any other terms;
   c) transferring or sublicensing this permission.

Required Notice: Copyright (c) 2026 Valentin Radu <valentin.radu@valinet.ro>

Covered files: everything file labeled GPL-3.0-only in the repository.
```

`nbt_carplay` is linked against FAAD2 (GNU GPL version 2 or later, see [libopus and FAAD2](#libopus-and-faad2)); that
binary is conveyed under the GNU General Public License version 3, with the additional permission for the head
unit's libraries given under [GPLv3 parts by Valentin Radu](#gplv3-parts-by-valentin-radu). It contains no NBT-AAD
code.

The source of every release is this repository, <https://github.com/JayJay3071/nbt-android-auto>, at the tag of the
release; `scripts/build_all.py` builds the programs from it and fetches the libraries named below in the versions
given there.

Required Notice: Copyright (c) 2026 Valentin Radu <valentin.radu@valinet.ro>

Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)

Required Notice: Copyright (c) 2026 JayJay3071 and the NBT Android Auto contributors

## NBT-AAD

Parts of this project are taken from or based on NBT-AAD by nanaisu,
<https://github.com/Sq00ky/Supra-iDrive6-Android-Auto>, licensed under the PolyForm Noncommercial License 1.0.0:

- `src/android_auto/knob/ref/` (MOST/DSI client, CCS controller decoding)
- `src/android_auto/aa_cryptor.hpp`, `src/android_auto/aa_cryptor_mbedtls.cpp`
- `src/android_auto/accessory_window.c`, `src/android_auto/oneplus_aoa.c`, `src/android_auto/tls_usb_probe.cpp`,
  `src/android_auto/phone/nbt_phone_usb.c`
- the Android Auto protocol core (`aa_session`, `sdr_builder`, `audio_acks`, `crash_handler`), which is built from the
  upstream repository at commit `41975f2` plus `scripts/aa_session_overlay.py` and [patches/](patches/) (both are
  modifications of NBT-AAD under the same license) and is contained in the `oneplus_native` binary
- the head-unit TLS identity `cert.pem` / `key.pem` / `ca.pem` shipped in the installer payload (the well-known
  Android Auto head-unit test identity, as embedded in upstream `aa_cryptor.cpp`; it is public and not a secret)

Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)

The license text is in [LICENSE-PolyForm-Noncommercial-1.0.0.md](LICENSE-PolyForm-Noncommercial-1.0.0.md) and also
kept next to the code in [src/android_auto/LICENSE.NBT-AAD.md](src/android_auto/LICENSE.NBT-AAD.md).

## GPLv3 parts by Valentin Radu

These files are licensed under the GNU General Public License version 3 (see
[LICENSE-GPL-3.0.txt](LICENSE-GPL-3.0.txt), `SPDX-License-Identifier: GPL-3.0-only`), with the additional
permission below, and for this project's binary releases with the one under [Binary releases](#binary-releases).
They contain no code from NBT-AAD:

- the decoder `nbt_decoder`: `src/android_auto/decoder/nbt_decoder.c`, `src/android_auto/decoder/ffmpeg/objects.txt`
  and `src/android_auto/decoder/ffmpeg/sources.txt`, and the FFmpeg build scripts `scripts/ffmpeg_qnx.py` and
  `scripts/build_qnx.py`
- its hardware decoding path: `src/android_auto/decoder/nbt_hwdec.h`
- its trip computer box: the icons in `src/android_auto/decoder/nbt_panel_font.h` (the glyph bitmaps rendered from
  DejaVu Sans stay under the DejaVu / Bitstream Vera font license, see [DejaVu fonts](#dejavu-fonts)) and their
  generator `scripts/gen_panel_font.py`
- its stability notice: `src/android_auto/decoder/nbt_notice.h`, `src/android_auto/decoder/nbt_boot_picture.h`, the
  generator `scripts/gen_notice_font.py` (the glyphs in `nbt_notice.font` stay under the DejaVu / Bitstream Vera
  font license, see [DejaVu fonts](#dejavu-fonts)) and the emulator's `scripts/emulator/notice_emu.c`
- `src/idrive/reboot/nbt_reset.c`, `src/idrive/reboot/hsfz.h`
- the loader `src/idrive/aa_loader.c`
- `scripts/nbt-gpu-watch.sh` (records iDrive's graphics hang)
- the CarPlay work: everything in `src/carplay/` (`nbt_carplay`, its parts and host tests, `lwip_port/`, the probe),
  `docs/CARPLAY.md`, `scripts/mbedtls_empty_name.py`, `scripts/carplay_deps.py`, `scripts/carplay_test.py`,
  `scripts/carplay_wireless_test.py`
- the wireless CarPlay bridge board: everything in `radxa/`, `docs/WIRELESS-BRIDGE.md`
- `docs/DECODER.md`, `docs/FORK-CHANGES.md`, `docs/WORKFLOW.md`, `docs/SSH-ACCESS-SERIAL.md`, `docs/WIRELESS.md`
- `src/android_auto/knob/kombi_list.hpp` with its host test `test_kombi_list_host.cpp` (the instrument cluster's list
  messages), `src/idrive/nbt_hmi_peek.c`, `scripts/nbt-a2i-shim.sh`, and every other file that carries
  `SPDX-License-Identifier: GPL-3.0-only` with his copyright line
- `scripts/build-ffmpeg-qnx.sh` (the FFmpeg build for a QNX VM, as used until 2026-11-29)

Changes made in this project, by JayJay3071, under the same license (GPL-3.0-only): in `src/carplay/cp_iap2.c` the
route guidance for the instrument cluster (iAP2 messages 5201, 5202 and 5204 into `nav.state`: manoeuvres, roundabout
exits, lanes), marked there; in `src/carplay/cp_usb.c` no time-limited USB transfers and in
`src/carplay/cp_lockdown.c` the pairing keys made once (both of 2026-11-26, taken into the fork by its author).

The other files in `src/android_auto/decoder/ffmpeg/` (`config.h`, `config.asm`, `avconfig.h`, `ffversion.h`) are
generated by FFmpeg's configure and stay under FFmpeg's license (LGPL 2.1 or later); `vdpau/vdpau.h` and
`vdpau/vdpau_x11.h` stay under libvdpau's MIT license (see [FFmpeg](#ffmpeg)).

Copyright (C) 2026 Valentin Radu

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, version 3.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

Additional permission under GNU GPL version 3 section 7: If you modify this program, or any covered work, by linking
or combining it with the libraries of the BMW NBT head unit (its operating system and its NVIDIA multimedia and
window libraries, such as `libnmsdk.so`, `libKD.so` and `libwal_nvidia.so`, and the libraries they use), containing
parts covered by the terms of their own licenses, the licensors of this program grant you additional permission to
convey the resulting work. Corresponding Source for a non-source form of such a combination shall not include the
source code for the parts of those libraries.

## GPLv3 files of this project

These files are this project's own (Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors) and are not
part of valinet's fork in this form. They are licensed under the GNU General Public License version 3 (see
[LICENSE-GPL-3.0.txt](LICENSE-GPL-3.0.txt), `SPDX-License-Identifier: GPL-3.0-only`), with the additional permission
below:

- the installer `installer/nbt_aa_installer.py` (this project's version: restart through the gateway, versions in
  the log, restart guard)
- `src/android_auto/knob/nbt_cluster.cpp` (the navigation in the instrument cluster, with roundabouts and lanes)
- `src/android_auto/phone/nbt_phone.c` (Install update from phone)
- the sound path of the versions 2026.11.24.2 to 2026.11.28 (the phone as a Bluetooth music device with title and
  cover), kept in source but not built or installed any more: `src/android_auto/nbt_a2i_play.c`, `nbt_aa_wms.c`,
  `nbt_ipod_tap.c`, `nbt_aa_ipod.c`, `nbt_bt_inject.c`, `h264_sps_timing.hpp`, `test_fifo_http.c`,
  `scripts/nbt-aa-iap.sh`, `scripts/nbt-aa-bt-inject.sh`, `config/mfl.map`, the car test scripts `scripts/car-*.sh`,
  the PowerShell helpers `scripts/Install-NbtDecoderBeta.ps1`, `Restore-NbtAaInstall.ps1`,
  `Start-NbtBtInjectTest.ps1`, `Start-NbtBtIpodTest.ps1` and `Update-NbtAaPackage.ps1`, and
  `experiments/ipod-usb-trials/`
- `docs/history/HANDOFF-2026-11-12-AUDIO-STABILITY.md`, `docs/history/HANDOFF-2026-11-24-IPOD-OVER-BLUETOOTH.md` and
  the pictures in `docs/images/`

    This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
    License as published by the Free Software Foundation, version 3.

    This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
    warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
    details.

Additional permission under GNU GPL version 3 section 7: If you modify this program, or any covered work, by linking
or combining it with (a) NBT-AAD (<https://github.com/Sq00ky/Supra-iDrive6-Android-Auto>) or the files of this
repository that are under the PolyForm Noncommercial License 1.0.0, or (b) the libraries of the BMW NBT head unit (its
operating system, its HMI framework and its multimedia and window libraries, and the libraries they use), containing
parts covered by the terms of their own licenses, the licensors of this program grant you additional permission to
convey the resulting work. Corresponding Source for a non-source form of such a combination shall not include the
source code for the parts of the head unit's libraries. The parts under the PolyForm Noncommercial License keep that
license, so a work that contains them may only be used and conveyed for noncommercial purposes.

## Mbed TLS

The QNX binaries are statically linked against Mbed TLS 3.6.7 (<https://github.com/Mbed-TLS/mbedtls>),
Copyright The Mbed TLS Contributors, licensed under the Apache License 2.0
(<https://www.apache.org/licenses/LICENSE-2.0>). Mbed TLS is not included in this repository; the build scripts
download the release archive.

## FFmpeg

`nbt_decoder` is statically linked against FFmpeg 2.8.22 (<https://ffmpeg.org/>, tag `n2.8.22`), built with only the
H.264 decoder and no GPL or non-free parts, licensed under the GNU Lesser General Public License 2.1 or later
(<https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html>). FFmpeg is not included in this repository; the build
scripts download that tag, and [scripts/ffmpeg_qnx.py](scripts/ffmpeg_qnx.py),
[scripts/build_qnx.py](scripts/build_qnx.py) and `src/android_auto/decoder/ffmpeg/` (configuration,
list of files with their SHA-256) rebuild the same libraries, so `nbt_decoder` can be relinked against a modified
FFmpeg. The assembly is built with yasm 1.3.0 (BSD), which is not part of the binaries.

FFmpeg's VDPAU interface is built in (for the car's hardware decoder, `--hw`); it needs libvdpau's header
`vdpau/vdpau.h`, kept in `src/android_auto/decoder/ffmpeg/vdpau/` under its MIT licence (Copyright (c) 2008-2015
NVIDIA Corporation, notice in the file). libvdpau itself is not used.

## lwIP and Monocypher

`nbt_carplay` (wired CarPlay) is statically linked against lwIP 2.2.1 (<https://savannah.nongnu.org/projects/lwip>,
tag `STABLE-2_2_1_RELEASE`) and Monocypher 4.0.2 (<https://monocypher.org>, tag `4.0.2`). Neither is included in this
repository; the build scripts fetch those tags (`scripts/carplay_deps.py`).

lwIP: Copyright (c) 2001, 2002 Swedish Institute of Computer Science. All rights reserved. Redistribution and use in
source and binary forms, with or without modification, are permitted provided that the following conditions are met:
1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
disclaimer. 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and
the following disclaimer in the documentation and/or other materials provided with the distribution. 3. The name of
the author may not be used to endorse or promote products derived from this software without specific prior written
permission. THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT
SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
SUCH DAMAGE.

Monocypher: dual-licensed, used here under CC0-1.0 (public domain) or, as a fallback, the 2-clause BSD license:
Copyright (c) 2017-2023, Loup Vaillant; Copyright (c) 2017-2019, Michael Savage; Copyright (c) 2017-2023, Fabio
Scotoni. All rights reserved. Redistribution and use in source and binary forms, with or without modification, are
permitted provided that the source code and binary redistributions retain this notice and its disclaimer (THE SOFTWARE
IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND).

## libopus and FAAD2

`nbt_carplay` (wireless CarPlay's audio) is also statically linked against libopus 1.5.2 (<https://opus-codec.org>,
GitHub `xiph/opus`, tag `v1.5.2`) and FAAD2 2.11.2 (<https://github.com/knik0/faad2>, tag `2.11.2`). Neither is
included in this repository; the build scripts fetch those tags (`scripts/carplay_deps.py`).

libopus: Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory
Maxwell, Mark Borgerding, Erik de Castro Lopo, Mozilla, Amazon. Redistribution and use in source and binary forms,
with or without modification, are permitted provided that the following conditions are met: - Redistributions of
source code must retain the above copyright notice, this list of conditions and the following disclaimer. -
Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following
disclaimer in the documentation and/or other materials provided with the distribution. - Neither the name of Internet
Society, IETF or IETF Trust, nor the names of specific contributors, may be used to endorse or promote products
derived from this software without specific prior written permission. THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT
HOLDERS AND CONTRIBUTORS ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.

FAAD2: Copyright (C) 2003-2005 M. Bakker, Nero AG, http://www.nero.com, and contributors; GNU General Public License,
version 2 or (at your option) any later version, used here under version 3 with the rest of `nbt_carplay`.

## xcertplay

The CarPlay protocol knowledge in `src/carplay/` (USB, iAP2, AirPlay messages, keys, HID descriptors, audio format
bits) follows xcertplay (<https://github.com/shilapi/xcertplay>, GPL-3.0), which was read as the reference; no Kotlin
code is included.

## DejaVu fonts

`src/android_auto/decoder/nbt_panel_font.h` and `src/android_auto/decoder/nbt_notice.font` hold glyph bitmaps
rendered from DejaVu Sans and DejaVu Sans Bold (<https://dejavu-fonts.github.io/>). Fonts are (c) Bitstream (see below); DejaVu changes are in public domain.
Bitstream Vera Fonts Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera is a trademark of
Bitstream, Inc. Permission is hereby granted, free of charge, to any person obtaining a copy of the fonts accompanying
this license ("Fonts") and associated documentation files, to reproduce and distribute the Font Software, including
without limitation the rights to use, copy, merge, publish, distribute, and/or sell copies of the Font Software, and
to permit persons to whom the Font Software is furnished to do so, subject to the conditions of the Bitstream Vera
Fonts license (<https://dejavu-fonts.github.io/License.html>), whose copyright and trademark notices are reproduced
here.

## Installer

The installer app bundles Python, Tcl/Tk and paramiko (LGPL-2.1, <https://www.paramiko.org/>) with its dependencies
(cryptography, bcrypt, PyNaCl, cffi; Apache-2.0/BSD/MIT), packed with PyInstaller (GPL-2.0 with bootloader
exception). Their licenses ship inside the packaged app; the Python version uses them as installed by `pip`.

## Not included

No BMW, Harman, NVIDIA, Cinemo or QNX software is included in this repository or its releases. The programs use the
libraries that are already installed on the head unit at run time. Building requires the QNX Software Development
Platform 6.5, which you have to obtain under its own license.

## Trademarks

The release package contains one picture, `carplay.oem-icon.png`: the BMW logo, which CarPlay shows as the icon that
leads back to the car's own menu. It is not part of this repository, and the licenses above do not cover it: the logo
belongs to BMW AG. Without the file `nbt_carplay` takes the logo that is stored on the head unit itself.

BMW and iDrive are trademarks of BMW AG. Android and Android Auto are trademarks of Google LLC. This project is not
affiliated with or endorsed by them.

# What our code can change on the car

Audit of 2026-12-07 (user, after the installer's slot cleanup ran `rm -rf <slot>/.` and `rm -rf <slot>/..` on the
car: it removed the slot it had just written). Every delete, move, process stop and write outside our own folders
that the code at this commit can do on the head unit, from reading the sources (`grep` for `rm`, `mv`, `unlink`,
`rename`, `rmdir`, `slay`, `kill`, `ln`, `pathmgr_symlink`, `system`, file opens for writing). Keep it current when
such code changes.

Our places:
- the package folder `/var/opt/hmi/data/rw/NbtAndroidAutoRT` (settings, slots, CarPlay pairing, logs);
- the plugin folder `/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto` (the loader and its manifest);
- RAM: `/fs/ram3/nbt-*` and the runtime folder `/fs/ram3/nbt-aa-native` (gone at every restart).

## Deletes and moves

All of them name fixed files or folders in our places, except the four that work from a listing (marked).

| Who | What |
|---|---|
| installer: install | the slot's `.tmp` files after a failed read-back; `plugin.new` / `plugin.old` (its staging, in the package folder) and the plugin folder swapped by two renames; **files in the slot that the package does not have (from a listing: since patch 77 without `.` and `..`)**; the slot's mark and `proven`; in the package folder the old layout's program files by their names from the package, `disabled`, `gateway`; the running slot's mark (`/fs/ram3/nbt-aa-slot/unproven`) |
| installer: uninstall | the loader's RAM link and info (`/fs/ram3/nbt-aa-slot`, `nbt-aa-slot-info`), then **the two folders** (by design: Uninstall removes what it installed, settings and pairing included) |
| boot.sh | flag and mode files in the runtime folder and the package folder (`a2i-shim.trying`); `logs.prev`, then `logs` renamed to `logs.prev`; `/fs/ram3/nbt-aa-logging` |
| restart.sh | the picture mode files in the package folder (after `cd` into it, the script stops if that fails); **snapshots beyond the newest 5 (from the glob `snapshots/restart-*.txt`)**; `service.lock` |
| native_service | its runtime files and FIFOs (relative names, its folder is `/fs/ram3/nbt-aa-native`), `/fs/ram3/nbt-aa-*` state files; **with persistent logging, the oldest session logs over 20 MB (from a listing of `logs` and `logs.prev`: regular files named `carplay-`, `nbt_decoder-`, `capture-`, `decoder-`, `hwvideo-`...`.log` only)** |
| plugin (in HmiMain3D) | settings files (fixed names) on a tick or "Reset values"; the slot file and a slot's mark; `/fs/ram3/nbt-aa-*` request and state files |
| nbt_knob, nbt_decoder, nbt_carplay, oneplus_native, decode_runner, nbt_reset | `/fs/ram3/nbt-*` files by name; nbt_knob also `panel-at-start`, `decoder.panelsize`, `decoder.panelpage2`, `decoder.altoverlay` in the package folder (the cluster's overlay menu); nbt_reset the running slot's mark |
| accessory_window `--selftest` | its own fixture folder in `/tmp` (only that test mode) |

The installer itself refuses, before sending, any command that changes files outside our places, has `.` or `..`
in a path, a wildcard or a variable, a relative path without a `cd` into our places (a `cd` holds only for what
follows it with `&&`), or stops a program not ours; also any program it does not run itself, a command
substitution, and a shell operator it does not follow, quoted ones included
(`refused()` in `installer/nbt_aa_installer.py`; `installer/test_installer_guard.py`, also in CI). `--dry-run`
(`build_all.py --install --dry-run`, `nbt_aa_installer.py --cli install --dry-run`) sends only commands that read
and prints the others.

## Processes stopped

| Who | Which |
|---|---|
| native_service | its own children (each in its own process group: SIGTERM, SIGKILL after 5 s) |
| native_service (Android Auto, old hardware video path) | `NmeCmdLine` by name: our copy of BMW's player started by decode_runner; the stock player does not run `NmeCmdLine` (it goes through mme / io-media-cinemo), but `slay` by name would also end one of BMW's if it ran |
| decode_runner | its own child |
| restart.sh, installer uninstall | `native_service`; boot.sh and uninstall `nbt_cluster` (ours) |
| **nbt_carplay** (`cp_usb.c`, `end_ipod_handlers`) | **the car's own iPod handler of the connected iPhone**: processes whose command line has `-dipod` and the iPhone's `busno=` / `devno=`, SIGTERM, SIGKILL after 3 s; only when the iPhone was plugged in before and those handlers hold its USB interfaces, so CarPlay can use them. The one stock process our code stops |

Never: natp, io-nme, HmiMain3D, WalServer or any other stock process (docs/DEVELOPMENT.md, safety rules).

## Outside our places

| Who | What |
|---|---|
| boot.sh (Maintain Bluetooth on only) | `ln -sP` of our shim as `/opt/speech/lib/liba2i_client.so`: a process manager link, in memory until the next restart; the file on flash is not touched |
| aa_loader (in HmiMain3D) | the link `/fs/ram3/nbt-aa-slot` to the running slot (process manager, memory) |
| nbt_reset (Reboot) | UDS 11 01 (reset) to the head unit's own diagnostic server |
| nbt_hwvideo (old hardware video path) | commands to the display manager device (`/dev/DisplayManager:0`), no file |

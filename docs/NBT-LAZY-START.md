# Opt-in lazy start of the Android Auto service (lazy.start)

**Experimental.** This changes only when the Android Auto service is started automatically after the head unit starts.
It is off unless you create the marker file below. It is not a fix for the deep-sleep problem in
[issue #51](https://github.com/JayJay3071/nbt-android-auto/issues/51).

## What the marker does

By default the HMI plugin starts the service on its own, 15 seconds after the head unit's HMI starts, by running
`boot.sh` in the package folder.

With the file `lazy.start` present in the package folder, that automatic start is skipped. The service is then started
when you open the "Android Auto / CarPlay" entry, as before. Without the file, nothing changes.

The file is read once when the plugin is created, which happens at each start of the HMI.

## Enable

On the head unit, create an empty file, for example with `touch` over SSH:

```
touch /var/opt/hmi/data/rw/NbtAndroidAutoRT/lazy.start
```

The full path is `/var/opt/hmi/data/rw/NbtAndroidAutoRT/lazy.start`.

It takes effect at the next start of the head unit.

## Disable (roll back)

Delete the file. It takes effect at the next start of the head unit (the next time the plugin is created). Until then,
the head unit keeps the behaviour it read at its last start.

## Limitations

- **Not a confirmed deep-sleep fix.** It only changes when the first automatic start happens. Issue #51 is still open.
- **Services already started keep running.** The marker only skips the initial autostart. A service that was started
  keeps running until the next start of the head unit; the marker does not stop it.
- **Opening the entry can start the service.** A restored HMI focus on the "Android Auto / CarPlay" entry can trigger
  the start, too.
- **Phone detection is deferred.** With `lazy.start`, automatic detection of a connected phone starts when the entry is
  opened, not when the head unit starts.
- **Not tested on a vehicle.** The change has only been checked with the host tests described below.
- **Not built with the official QNX SDP.** No production binary was built from this change with the QNX 6.5.0 SDP.

## Tests

- `python scripts/test_lazy_start_static.py` checks the structure of the marker logic in
  `src/idrive/aa_entry_plugin.cpp`.
- `src/idrive/test_aa_entry_lazy_start.cpp` is a host harness for the plugin (fake file system, clock, `spawn()` and
  threads). It builds with `g++ -m32` on a Linux host; see the comment at the top of the file for the command.

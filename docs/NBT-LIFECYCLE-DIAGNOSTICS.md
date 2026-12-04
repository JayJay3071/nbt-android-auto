# Opt-in MOST and HMI lifecycle diagnostics

These diagnostics add timestamped log lines that help to see when the head unit and the Android Auto service are
going down. They are for investigation only (see issue #51). They do not change what the service does.

## Summary

- **Disabled by default.** Without the marker file, the output and the behaviour are unchanged.
- **No additional MOST commands.** The diagnostics observe the existing MOST client; they send nothing.
- The existing MOST client is **not entirely passive**. It registers, subscribes to notifications and can transmit:
  `Client::send()` is used by `nbt_cluster` and `nbt_hwvideo`, and by `nbt_knob` only with `--send`.
- The MOST CleanUp notification (info 0x80000007) and the HMI plugin's `destroy()` are **unconfirmed** sleep signals.
  The diagnostics only record them.
- **No automatic shutdown** is implemented, and nothing here fixes the deep-sleep problem.

## Enable and disable

Enable by creating an empty file on the head unit:

    /var/opt/hmi/data/rw/NbtAndroidAutoRT/diag.extra

- `nbt_knob` and `nbt_cluster` read the file when they start. They take it into account at their next start.
- The HMI plugin reads the file in `create()`, so it takes effect when the HMI plugin is created (the next HMI start).

Disable by removing the file. The change applies at the next start of the same programs.

To apply a change, restart the head unit with the documented procedure in
[src/idrive/reboot/README.md](../src/idrive/reboot/README.md). Never run `/sbin/shutdown` on the head unit (see
[AGENTS.md](../AGENTS.md)).

## Where the lines appear

| Source | Log file on the head unit | Lines |
|---|---|---|
| `nbt_knob` (started by the native service) | `/fs/ram3/nbt-aa-native/knob.log` | `[MOST] diag.extra on: passive lifecycle diagnostics` at start, then the lines below |
| `nbt_cluster` (cluster guidance) | `/fs/ram3/nbt-cluster.log` | same as `nbt_knob` |
| HMI plugin | `/fs/ram3/nbt-aa-plugin.log` | `diag create` and `diag destroy` lines |

Formats (times are CLOCK_MONOTONIC, i.e. seconds since boot, with millisecond precision, 64-bit):

- `[MOST] diag t=SSSS.mmm link <state>`: a link state change (the same change as the `[MOST] link <state>` line).
- `[MOST] diag t=SSSS.mmm comm A->B` (or `comm ?->B` for the first value): a comm state change.
- `[MOST] diag t=SSSS.mmm cleanup id=0x80000007 len=N a=A b=B`: a CleanUp notification. `a` and `b` are the first two
  little-endian 16-bit fields of the payload, in decimal. `a=- b=-` when the payload is shorter than 4 bytes.
- `<monotonic seconds>.<ms> diag create, uptime s <seconds>` and `... diag destroy, uptime s <seconds>` in the
  plugin log (the plugin log prefixes each line with its own timestamp).

Budgets per Client object (one per program here): at most 64 comm/link lines and, separately, at most 16 CleanUp
lines. When a budget is used up, one cap line is printed and no further lines of that kind are logged:

- `[MOST] diag cap reached (64 lines): further comm/link diag lines dropped`
- `[MOST] diag cleanup cap reached (16 lines): further cleanup diag lines dropped`

The plugin logs at most one `create` and one `destroy` line per HMI start.

## Limits and risks

- **Not validated in a vehicle.** The tests run on a host only (see the pull request).
- **No official production binary** has been built with the QNX 6.5.0 toolchain for this change.
- **RAM logs are lost on power loss.** `/fs/ram3` is RAM. The existing boot script (`scripts/nbt-aa-boot.sh`) copies
  them to flash: the plugin log when it has changed, the tail of `knob.log` (300 lines) and of `nbt-cluster.log`
  (100 lines) on each state change and about once a minute while the service runs, and it keeps the log sets of the
  newest 60 service runs in `journal/`. The diagnostic lines can therefore persist in those copies. They add lines to
  existing copies; they add no new write paths.
- **Overhead is bounded but not zero.** The budgets limit the number of lines. The log writes and the periodic copies
  made by the boot script still cost some I/O.
- The plugin log is reset when it grows beyond 64 KB. This is the existing behaviour.
- The lines show timing only. They do not prove that a sleep is about to happen, and a CleanUp or `destroy()` may
  occur without a power-down.

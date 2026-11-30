# Car Panel (optional)

A second iDrive entry, **Multimedia → Car Panel**, with the car's live data on one page and a **fault code reader**
(read and clear the fault memory) that needs **no OBD or ENET adapter** for the head unit and the engine computer.

It is an **optional extra**: the installer only installs it when you tick *Car Panel* (or pass `--carpanel`). Without
the tick the car gets exactly what it got before, and a Car Panel installed earlier is removed.

Status: written for and tested on **one car** (2014 F07, original NBT, UK units). Read-only except the *Clear* button.
Not tested on other models, NBT software levels or the NBT Evo.

## What it shows (page *Car Panel*)

Seventeen lines, refreshed once a second while the page is open. A value the car does not report shows `--`.

| Line | Source |
|---|---|
| Speed; engine speed; throttle | iDrive's car data (CDS) |
| Range; fuel left | CDS |
| Consumption now | calculated from the engine's fuel counter (see limits) |
| Trip: start time, duration, distance; trip average consumption and speed | the instrument cluster, over MOST (`nbt_knob` writes them to RAM) |
| Trip fuel used | the cluster's trip average times the distance, combined with the drop in tank level |
| Trip on the flat | trip consumption with the climb taken out (needs GPS altitude) |
| Outside and inside temperature; coolant and oil temperature; battery charge; odometer | CDS |
| Lights; parking brake; park distance control | CDS |
| Altitude; heading; steering angle | CDS |
| EV range; high-voltage battery | CDS, only on cars that have them |

Units (km / miles, L/100 km / mpg, litres / gallons, °C / °F) follow what the car is set to.

### What it cannot do

- **Only what iDrive's car data and the cluster offer.** No live values from other control units (no boost, no
  temperatures of the gearbox, no individual sensors). No battery voltage and no oil pressure: this NBT's car data
  answers an error for both (car 2026-11-24).
- **Some values come late.** The car sends a property only when it changes, so e.g. the outside temperature can stay
  `--` for minutes after the page opens.
- **Estimates, not measurements:** *Consumption now* is derived from a wrapping fuel counter with an assumed scale
  (`decoder.fuelscale` in the package folder changes it); *Trip on the flat* assumes 2000 kg and a 25 % engine
  efficiency. Treat both as indications.
- No logging, graphs or export. No coding, adaptations, service functions or control of any car function.
- EV values are `--` on a petrol car (and were never seen on a real EV).

## Fault codes

**Car Panel → Fault codes ... → Read fault codes** runs `nbt_dtc`, which sends UDS *ReadDTCInformation* (`19 02 0C`)
to the control units and lists up to 16 codes as `<address> <unit>: <code> <text>`. Open a line for its details
(status bits, module). **Clear all fault codes ...** asks for a confirmation, then sends *ClearDiagnosticInformation*
(`14 FF FF FF`).

### Without an adapter (confirmed on the developer's car)

With nothing in the OBD port and no laptop on the ENET port:

| Unit | How | Status |
|---|---|---|
| **Head unit (NBT, address 63)** | the head unit's own diagnostic server (HSFZ port 6801 on `127.0.0.1`) | confirmed by the developer, 2026-11-30 |
| **Engine computer (DME, address 12; 13 is asked too)** | UDS through the MOST diagnostic tunnel (`nbt_knob --diag`, FBlock `06` instance `F0`, function `050`; the method iDriveDeck found) | confirmed by the developer, 2026-11-30 |
| Amplifier (37), cluster (60) | the head unit's own port | answered in the 2026-11-25 test, not rechecked |
| Every other unit | answers *unknown target* on that port | needs the gateway |

### With the gateway (ENET cable or OBD adapter)

With a laptop or adapter connected, the car's gateway (ZGW) routes to every control unit: **all 36 units of the
developer's car answered** (2026-11-25). `nbt_dtc` looks for the gateway itself, in this order: an address given on the
command line; `dtc.gateway` in the package folder; a gateway among the head unit's network neighbours (saved to
`dtc.gateway` when it answers); the answer to the HSFZ identification broadcast (UDP 6811); and last the head unit's
own port. A report of what it saw goes to `logs/dtc-probe.txt` for the next log pull.

### Texts

The code texts and unit names are **BMW's data**, so they are not in this repository and not in the release. You can
make them from your own ISTA / EDIABAS files and put them next to the program:

    python tools/build_dtc_texts.py --diagdoc <readable DiagDocDb.sqlite> --prg <folder with the EDIABAS .prg files>

The output goes to `.local/dtc-texts.txt` (ignored by git); `installer/make_payload.py` includes it in a payload you
build yourself. **Without the file the codes show as codes, without a text** (units: this car's list only).

### Clearing: read this first

Clearing erases the stored codes **and their freeze-frame data** in every unit that answered, and it cannot be undone.
It does not repair anything: a fault that is still there comes back. Without the gateway only the units listed above
are reached: the clear goes to those (head unit side and the engine computer), not to the whole car. Read and note the
codes first.

## Install and remove

- Installer window: tick **Car Panel** before *Install / Update*, then restart the head unit. Menu entry:
  **Multimedia → Car Panel** (after *Android Auto*).
- Without a window: `python installer/nbt_aa_installer.py --cli install --carpanel`.
- Install without the tick, or **Uninstall**: the Car Panel is removed.

It writes `/var/opt/hmi/data/rw/Plugins/NbtCarPanel/` (the plugin) and `nbt_dtc`, `dtc-texts.txt` (if the package has
it) in `/var/opt/hmi/data/rw/NbtAndroidAutoRT/`; later it adds `dtc.gateway` and `carpanel.trip` there (the trip's
start altitude and tank level, so a restart in the middle of a trip keeps them).

## For developers

- Build: `scripts/build_all.py` builds `libNbtCarPanel.so` (`src/idrive/car_panel_plugin.cpp`, its PluginApp declarations
  in `src/idrive/bmw_plugin_app.hpp`) and `nbt_dtc` (`src/idrive/dtc/nbt_dtc.c`); `make_aa_entry_resources.py` makes the
  XML, texts and the sixteen generated fault-code detail pages. `make_payload.py` puts them into the payload as the
  component `carpanel` (a `component` key in `manifest.json`); the installer filters on it.
- Data: the page reads the CDS properties it subscribes to (the first value of each goes to `/fs/ram3/nbt-carpanel.log`),
  `/fs/ram3/nbt-aa-tripkombi` (written by `nbt_knob` from the cluster's `E0/00` trip functions; `NBT_TRIP=0` switches
  that off) and, as a fill-in until CDS sends a value, the files the Android Auto plugin keeps in `/fs/ram3`.
- Logs: `logs/nbt-carpanel.log`, `logs/nbt-dtc.txt` (the last read) and `logs/nbt-car-sensors.log` are copied from RAM
  to the package folder by `boot.sh`; `nbt_dtc` writes `logs/dtc-probe.txt` itself. What the page shows right now:
  `/fs/ram3/nbt-carpanel.lines`.
- `nbt_knob --diag <ecu>,<uds hex>` sends one UDS request through the MOST tunnel and prints `DIAG <ecu> <reply hex>`.
- `scripts/test_installer_carpanel.py` tests the installer's optional handling against a simulated head unit.
- Never run `/sbin/shutdown` on the head unit (see [AGENTS.md](../AGENTS.md)); nothing here needs it.

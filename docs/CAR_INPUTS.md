# Inputs that only the car can give

Some values and behaviours in the code could not be learned from this repository, the knowledge base shared with us
or a PC. Each one is marked `CAR-INPUT(<id>)` in the code, with a provisional value that keeps things safe, and has a
section here: what is unknown and why it matters, what to do in the car, and what to send back.

Commands for the car follow [WORKFLOW.md](WORKFLOW.md#ssh-shortcut) (`%CAR%`), one per step, in `cmd` in the
repository folder. The car has no `head` (`sed -n 1,20p` instead) and its `grep` has no `-A` / `-B` / `-H`. A file to
the car: `%CAR% "cat > /path" < localfile`; from the car: `%CAR% "cat /path" > localfile`.

## drive-side-source

**Unknown:** where the car keeps whether it is left- or right-hand drive (vehicle order, coding, a MOST or DSI
property). CarPlay's dock and Android Auto's rail go to the driver's side, and nbt_decoder keeps its overlays clear of
them. Until it is known, native_service takes the side from `NBT_DRIVE_SIDE`, then the package file `drive-side`
(`left` / `right`), then `/fs/ram3/nbt-aa-drive-side-car` (nothing writes it yet), else left
(`nbt_native_service.c`, `drive_side()`). A right-hand drive car works today with the package file.

**In the car:**

1. What native_service decided at the last session:
```
%CAR% "cat /fs/ram3/nbt-aa-drive-side"
```
2. The same in its log:
```
%CAR% "grep 'driving side' /fs/ram3/nbt-aa-native/native.log"
```
3. Which of the car's own programs name a driving side (a search, not a known source; each line is a file that
   contains the word):
```
%CAR% "grep -l -i -e righthanddrive -e lefthanddrive -e drivingside -e handdrive /opt/hmi/bin/* /opt/sys/bin/* 2>/dev/null"
```
4. The same in the HMI's configuration files:
```
%CAR% "grep -r -l -i -e righthanddrive -e lefthanddrive -e drivingside -e handdrive /opt/hmi/etc /opt/conf /etc 2>/dev/null"
```
5. Only for a right-hand drive car, the override (applies at the next session):
```
%CAR% "echo right > /var/opt/hmi/data/rw/NbtAndroidAutoRT/drive-side"
```

**Send back:** the output of steps 1 to 4, and whether the car is left- or right-hand drive. If step 3 or 4 names a
file, its name is the lead to follow (then a MOST trace or that file's contents will be asked for).

## How the answers come back

Paste the outputs into the conversation (or attach the files fetched with `%CAR% "cat ..." > file`), each under the
id of its section.

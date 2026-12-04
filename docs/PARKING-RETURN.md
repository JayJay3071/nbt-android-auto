# The parking screen over CarPlay / Android Auto: why iDrive does not leave it

When the parking screen (PDC / park assist) comes up over our page and is switched off with its button, iDrive
stays on its inactive parking screen instead of returning. Over iDrive's own pages it returns to the page before.
On that inactive screen iDrive takes no focus event of ours; only a controller key gets it off (the plugin's
workaround: MENU, then our page again). This is what HmiMain3D does (analysed 2026-12-04, x86 build in the car,
addresses of that build).

## What happens

1. **The parking screen is a "macro application"** (application 10; side view 11, night vision 12), opened and
   closed by `CMacroKeysController` (`hmihome/legacycode/CMacroKeysController.cpp`) on the parking activation
   mode: "activating parking macro app", "closing macro AppParking" (0x81c95f4). Both go through
   `CHmiApplicationManager::activateMacroApplication(app, open)` (vtable slot 6, 0x80b64a8).
2. **Opening it saves the application to return to**: the active application at that moment, unless it is a macro
   application itself, goes into a global (0x98bf47c).
3. **Closing it returns there**, but not the same way for every application:
   - 0 or 14: state 0x35a;
   - **1 and 2 (radio, multimedia: the entertainment applications)**: the return is aligned with the current
     audio source (radio source: 1, media source: 2), then `CHmiBestStateService` is asked for the screen that
     belongs to that source. With one, the application is activated there. Without one ("No BestStateProvider for
     [EAudioSource] %d registered", `lib/hmientertainment/CHmiBestStateService.cpp`), the entertainment selection
     (state 0xe6a / 0xe6b) is meant to come instead;
   - any other application: that application is activated again, on its last page.
4. **Our plugin is `applicationType="Multimedia"`** (`src/idrive/NbtAndroidAuto.xml`), so while our page is up,
   iDrive counts the multimedia application as active, and the return after the parking screen is the screen of the
   **current audio source**. Ours is **f6** (Android Auto / CarPlay sound into io-amp `input_stereo_1`, since
   2026-11-18), a source without a screen of its own in the front HMI (as far as known a rear-seat source). There is
   nothing to return to: the parking screen stays.

The project's history agrees: on 2026-11-17, with AUX (`bb`) as our source, iDrive "returned to its last screen"
after the parking screen; from 2026-11-18 on (f6) it stayed on its inactive parking screen.

Screens of audio sources are registered by `CBestStateProviderAbstract` subclasses: `CMultimediaActivityBTAS`
(Bluetooth audio), `CMultimediaActivityWLAN`, `CMultimediaA4AService` (BMW's phone apps' audio over its own
protocol, with the remote app's page as the player), `CMultimediaOEService`, `CMultimediaDriveHUService`. A
plugin cannot register one. BMW's own TerminalUI app (`CTerminalUIApp`, plugin type `applicationType="TerminalUI"`)
gets its sound through the TerminalUI service's audio channel, a source iDrive knows; our sound bypasses that.

## The way out this points to

For an application other than radio / multimedia, iDrive activates the saved application again, on its last page.
So the plugin should not be a multimedia application: another `applicationType` ("TerminalUI" as BMW's own, or
"Custom" with a menu position as NBT-AAD and BMW's ActiveSeating). To be confirmed in the car: the saved value while
the parking screen is up (2 expected now), and which application our page is with another type.

Not "Custom": this NBT's HMI knows none of the placement attributes NBT-AAD uses with it (`insertStateID`,
`insertAfterFocusID`, `entryButtonFocusID` are NBT EVO's), and the type names are not in HmiMain3D at all (they come
from the HMI's data on the car), so which names are valid is only known from BMW's own plugins there.

## Checking it in the car

`nbt_hmi_peek` (in the package) reads the saved application from the running HmiMain3D through `/proc/<pid>/as`,
read only, after checking that the HMI is the analysed build. `/fs/ram3/nbt-pdc-observe` (RAM, gone after a
reboot) makes the plugin leave iDrive alone after the parking screen (no MENU / show). `plugin-type.sh TYPE` (in the
package) sets the installed description's `applicationType` (after a reboot), `plugin-type.sh restore` puts the
installed one back. When iDrive gives our page the focus back by itself before the parking assistant's off, the
plugin shows the picture again at the off (with the focus after it, as always).

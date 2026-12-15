# PPSSPP for WoPlay

The Switch host uses native PPSSPP and a single deko3d device for the game, notifications and pause menu. The Windows host uses the PPSSPP libretro runtime. The two hosts share the WoPlay menu and version, but their save state formats and option keys differ.

## Memory stick and saves

Both WoPlay hosts mount `system/ppsspp/<profileId>/memstick/` under the WoPlay data root as `ms0:/`. Each local player has a separate card. In-game saves live in `PSP/SAVEDATA/`, DLC in `PSP/GAME/`, textures in `PSP/TEXTURES/<discId>/`, and CWCheat files in `PSP/Cheats/<discId>.ini`. Back up the player's memory stick along with the separate WoPlay state directory `states/<profileId>/ppsspp/<gameUUID>/`. The cache remains shared under `system/ppsspp/cache/`.

The first game launch copies standard PSP data from the player's former per-game cards. Existing card files take priority, followed by the current game and then the other managed cards in UUID order. Savedata slots are kept intact. Conflicts remain in the original directories. Imported external cards are copied when their game is first opened. The adjacent `memstick-v1.json` records migration to avoid restoring deleted saves at every launch. Old source files stay in place, so allow enough free space for the copy.

The native WoPlay session host and Windows libretro host must include their `WOPLAY_PSP_MEMSTICK` hooks when rebuilding this core.

## Switch

Use the layout with GBAStationEX, mesa-switch, woplay-mgba, woplay-snes9x and woplay-azahar-rf next to this repository. Install the Switch dependencies in [the Switch build guide](../docs/switch.md) and provide a host Python with Mako for uam. From the repository root in MSYS2, run

```bash
export SWITCH_MESA_PREFIX="$PWD/../mesa-switch/mesa-unified-install-26.3.1/opt/devkitpro/portlibs/switch"
WOPLAY_SWITCH_MODULE=ON WOPLAY_LOCAL_MESA=1 bash scripts/build-switch.sh
python -B ../GBAStationEX/tools/cores/native/package.py . switch build-woplay-switch/PPSSPP.nro ../release/switch/modules/ppsspp/ppsspp-1.1.8-switch.zip
```

The script builds the shared menu in build-woplay-menu before linking the emulator. Rebuild that target after changing the shared SDK or the menu backend. The menu object exports only the bridge functions because PPSSPP links its own ImGui and glslang. The hardware build uses the regular PSP memory map. WOPLAY_EDEN_TEST is intended only for emulator tests and does not provide missing GPU instructions in the test emulator.

Run `python -B gbastation/scan_settings.py` after updating the launcher option list. Keep displayPresetOptions in module.json in sync with the display tabs. The multiplayer button opens the tab marked with `"multiplayer": true`.

## Windows

Point WOPLAY_PSP_RUNTIME to a clean, extracted Windows PPSSPP module containing the libretro DLL, resources, settings and system files. Use a MinGW shell with the WoPlay Windows build dependencies.

```bash
cmake -S gbastation/windows -B build-woplay-host-windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DWOPLAY_PSP_RUNTIME="$WOPLAY_PSP_RUNTIME"
cmake --build build-woplay-host-windows --target woplay-ppsspp woplay-ppsspp-launcher
python -B gbastation/windows/package.py "$WOPLAY_PSP_RUNTIME" build-woplay-host-windows ../release/windows-x64/modules/ppsspp/ppsspp-1.1.8-windows-x64.zip
```

## Switch automatic resume

The shared WoPlay pause menu stores `resume_on_launch` outside the typed module settings. Keep this key and PPSSPP's `General/AutoLoadSaveState` out of the generated Switch schema. Use the matching GBAStationEX native menu and host sources with `gbastation/psp_resume.hpp` when building the module.

A game inherits the global choice until the user sets a game override. The host reads `always` or `true` to load the automatic slot and `never` or `false` to start fresh. New choices are stored as strings. With neither choice set, games start fresh. The `save_on_exit` switch independently controls writing the automatic slot.

## Check a candidate

Launch through a WoPlay session. Open the menu with ZL + ZR or F1 on Windows. Visit multiplayer, back out, save and load a manual slot, then exit and check the independent automatic slot on the next launch. Test a real Ad Hoc session on two devices. On Switch, check repeated exits to WoPlay and exits to HOME from a shortcut on hardware.

# PPSSPP for WoPlay

The Switch host uses native PPSSPP and the game's Vulkan device. The Windows host uses the PPSSPP libretro runtime. The two hosts share the WoPlay menu and version, but their save state formats and option keys differ.

## Memory stick and saves

Both WoPlay hosts mount `system/ppsspp/<profileId>/memstick/` under the WoPlay data root as `ms0:/`. Each local player has a separate card. In-game saves live in `PSP/SAVEDATA/`, DLC in `PSP/GAME/`, textures in `PSP/TEXTURES/<discId>/`, and CWCheat files in `PSP/Cheats/<discId>.ini`. Back up the player's memory stick along with the separate WoPlay state directory `states/<profileId>/ppsspp/<gameUUID>/`. The cache remains shared under `system/ppsspp/cache/`.

The first game launch copies standard PSP data from the player's former per-game cards. Existing card files take priority, followed by the current game and then the other managed cards in UUID order. Savedata slots are kept intact. Conflicts remain in the original directories. Imported external cards are copied when their game is first opened. The adjacent `memstick-v1.json` records migration to avoid restoring deleted saves at every launch. Old source files stay in place, so allow enough free space for the copy.

The native WoPlay session host and Windows libretro host must include their `WOPLAY_PSP_MEMSTICK` hooks when rebuilding this core.

## Picture layout

In Picture, choose Fit, Fill, Integer or Custom. Integer 0 selects the largest whole PSP scale that fits. Custom frames store normalized bounds so the same preset works in handheld and docked modes. The Switch renderer uses the native presentation rectangle, including for masks drawn behind the game. On Windows the existing WoPlay layout editor is shared with mGBA.

## Game fonts

The WoPlay system setting `ppsspp_game_font` applies at the next game launch. Both hosts default to `ppsspp`, using the bundled fonts after game-provided fonts. Selecting `xmb` restores firmware font loading, including the disc updater and fallback to bundled fonts where needed. HD remasters that require HLE fonts keep that compatibility rule. Neither setting creates or deletes the old memory-stick override directory.

## Shared CWCheat database

Place a plain-text CWCheat database and per-game files together in `WoPlay/system/psp/`, for example `cheat.db` and `ULJM05800.ini`. Both hosts open only the current DISC_ID file. Use the nine-character ID without a dash in the filename. An INI may omit its `_S` header. Sections in either source must match the game (e.g. `_S ULJM-05800`). Reopen the game after replacing files.

The pause menu shows the database on the left and the INI on the right. Use down from the master switch, then left/right to switch lists. Each list remembers its row. Identical instructions share a switch and run once. Shared files are read-only and even `_C1` codes start off. The master and selections are stored per player in `system/ppsspp/<profileId>/memstick/PSP/Cheats/<discId>.woplay`. If the shared INI is missing, an adjacent legacy INI supplies codes and initial switches. Windows custom codes keep their own switches and take precedence over identical shared instructions. The offset cache for large databases under `system/ppsspp/cache/` can be deleted safely.

## Switch

Run `git submodule update --init --recursive` after checkout. The pinned `woplay-sdk` contains the host, rewind UI and graphics sources. Install the Mesa 26.3.1 Switch SDK in the toolchain. Install the Switch dependencies in [the Switch build guide](../docs/switch.md) and make glslc available on PATH or through VULKAN_SDK. From the repository root in MSYS2, run

```bash
export SWITCH_MESA_PREFIX="$MESA_SDK_DIR"
WOPLAY_SWITCH_MODULE=ON WOPLAY_LOCAL_MESA=1 bash scripts/build-switch.sh
python -B woplay-sdk/tools/cores/native/package.py . switch build-woplay-switch/PPSSPP.nro ../release/switch/modules/ppsspp/ppsspp-1.3.3-switch.zip
```

The script builds the shared menu in build-woplay-menu before linking the emulator. Rebuild that target after changing the shared SDK or a postprocessing shader. The menu object exports only the bridge functions because PPSSPP links its own ImGui and glslang. The hardware build uses the regular PSP memory map. The separate WOPLAY_EDEN_TEST build uses masked PSP memory and disables NVK constant buffers for Eden. Leave it off for hardware. The hardware module only prepares LSFG at boot when both the game's setting and the shared Lossless.dll are present. Restart the game to enable LSFG after a launch without it.

Run `python -B gbastation/scan_settings.py` after updating PPSSPP configuration declarations. WoPlay owns its tab order and maps the existing CPU/FastMemoryAccess option to the renamed FastMemoryAccessDebug INI key. Keep displayPresetOptions in module.json in sync with the display tabs. The multiplayer button opens the tab marked with `"multiplayer": true`.

## Windows

Build the libretro core from this checkout in a clean x64 Visual Studio developer shell with Ninja and CMake. Keep MinGW include and library paths out of the MSVC configuration.

```bash
cmake -S . -B build-woplay-libretro -G Ninja -DCMAKE_BUILD_TYPE=Release -DLIBRETRO=ON -DHEADLESS=OFF -DUNITTEST=OFF -DATLAS_TOOL=OFF -DUSE_SYSTEM_FFMPEG=OFF -DUSE_DISCORD=OFF -DUSE_MINIUPNPC=OFF -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl
cmake --build build-woplay-libretro --target ppsspp_libretro
```

Use a clean staging directory for WOPLAY_PSP_RUNTIME with the Windows WoPlay module descriptor, settings, frontend libraries and UI resources. Copy the new build-woplay-libretro/ppsspp_libretro.dll and the contents of build-woplay-libretro/assets to the runtime root and system/PPSSPP respectively. Include the matching x64 MSVC redistributable DLLs. Build the WoPlay host in a MinGW shell with the WoPlay Windows build dependencies.

```bash
cmake -S gbastation/windows -B build-woplay-host-windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DWOPLAY_PSP_RUNTIME="$WOPLAY_PSP_RUNTIME"
cmake --build build-woplay-host-windows --target woplay-ppsspp woplay-ppsspp-launcher
python -B gbastation/windows/package.py "$WOPLAY_PSP_RUNTIME" build-woplay-host-windows ../release/windows-x64/modules/ppsspp/ppsspp-1.1.21-windows-x64.zip
```

## Rewind and save groups

Assign the rewind binding to start recording. On Switch a snapshot is requested every two seconds by default while playing offline. Set the interval (1–10 seconds) and point limit (5–20, default 10) under Rewind. The menu averages completed compressed snapshots and their previews, excluding shared buffers. PPSSPP keeps the states in memory and compresses them on its save worker. The GPU produces a 320 x 180 preview for each point. Press rewind to open the timeline, move left or right, then select A to restore or B to cancel. The Windows host uses the same timeline with a 64 MiB compressed history budget.

Manual, automatic and rolling saves start with ten slots each and can be expanded separately. Quick save fills a vacant rolling slot first, then replaces the oldest. Quick load uses the latest rolling slot. Exit and startup use the automatic group. Switch files keep their existing game prefix for manual saves, append _auto or _cycle for the two rotating groups, and keep the same zero-based .ppst and .jpg pairs. The per-game _slots.ini records capacity, timestamps and write order. Back up the entire state directory. A Switch save stages a complete index before replacing the state. If interrupted, the next slot scan reads the pending index and either restores the old state and thumbnail or finishes the committed save. Leave any .pending, .rollback and .tmp files in place for this recovery.

## Switch automatic resume

The shared WoPlay pause menu stores `resume_on_launch` outside the typed module settings. Keep this key and PPSSPP's `General/AutoLoadSaveState` out of the generated Switch schema. Use the pinned SDK menu and host sources with `gbastation/psp_resume.hpp` when building the module.

A game inherits the global choice until the user sets a game override. The host reads `always` or `true` to load the automatic slot and `never` or `false` to start fresh. New choices are stored as strings. With neither choice set, games start fresh. The `save_on_exit` switch independently controls writing the automatic slot.

## Check a candidate

Launch through a WoPlay session. Open the menu with ZL + ZR or F1 on Windows. Visit multiplayer, back out, save and load a manual slot, then exit and check the independent automatic slot on the next launch. Test a real Ad Hoc session on two devices. On Switch, check repeated exits to WoPlay and exits to HOME from a shortcut on hardware.

## Fast-forward and undo

The Speed tab selects hold or toggle, 1.5×, 2× (default), 3×, 4× or uncapped speed, and relative volume. The upper right badge indicates the requested rate. Opening the menu ends fast-forward.

After loading a slot, double-tap ZL within three seconds to restore the previous progress. On Windows double-tapping F9 also works. The undo snapshot stays in memory and expires automatically. Disable this feature separately from backups of overwritten save slots.

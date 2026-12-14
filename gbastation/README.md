# PPSSPP for WoPlay

The Switch host uses native PPSSPP and the game's Vulkan device. The Windows host uses the PPSSPP libretro runtime. The two hosts share the WoPlay menu and version, but their save state formats and option keys differ.

## Switch

Use the layout with GBAStationEX, mesa-switch, woplay-mgba, woplay-snes9x and woplay-azahar-rf next to this repository. Install the Switch dependencies in [the Switch build guide](../docs/switch.md) and make glslc available on PATH or through VULKAN_SDK. From the repository root in MSYS2, run

```bash
export SWITCH_MESA_PREFIX="$PWD/../mesa-switch/mesa-unified-install-26.3.1/opt/devkitpro/portlibs/switch"
WOPLAY_SWITCH_MODULE=ON WOPLAY_LOCAL_MESA=1 bash scripts/build-switch.sh
python -B ../GBAStationEX/tools/cores/native/package.py . switch build-woplay-switch/PPSSPP.nro ../release/switch/modules/ppsspp/ppsspp-1.1.4-switch.zip
```

The script builds the shared menu in build-woplay-menu before linking the emulator. Rebuild that target after changing the shared SDK or a postprocessing shader. The menu object exports only the bridge functions because PPSSPP links its own ImGui and glslang. The hardware build uses the regular PSP memory map. WOPLAY_EDEN_TEST is intended only for emulator tests and does not provide missing GPU instructions in the test emulator.

Run `python -B gbastation/scan_settings.py` after updating the launcher option list. Keep displayPresetOptions in module.json in sync with the display tabs. The multiplayer button opens the tab marked with `"multiplayer": true`.

## Windows

Point WOPLAY_PSP_RUNTIME to a clean, extracted Windows PPSSPP module containing the libretro DLL, resources, settings and system files. Use a MinGW shell with the WoPlay Windows build dependencies.

```bash
cmake -S gbastation/windows -B build-woplay-host-windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DWOPLAY_PSP_RUNTIME="$WOPLAY_PSP_RUNTIME"
cmake --build build-woplay-host-windows --target woplay-ppsspp woplay-ppsspp-launcher
python -B gbastation/windows/package.py "$WOPLAY_PSP_RUNTIME" build-woplay-host-windows ../release/windows-x64/modules/ppsspp/ppsspp-1.1.4-windows-x64.zip
```

## Check a candidate

Launch through a WoPlay session. Open the menu with ZL + ZR or F1 on Windows. Visit multiplayer, back out, save and load a manual slot, then exit and check the independent automatic slot on the next launch. Test a real Ad Hoc session on two devices. On Switch, check repeated exits to WoPlay and exits to HOME from a shortcut on hardware.

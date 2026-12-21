// Copyright (c) 2012- PPSSPP Project.
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later.

#include <switch.h>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <string_view>
#include "Core/HLE/sceCtrl.h"
#include "Core/Config.h"
#include "Core/System.h"
#include "Common/TimeUtil.h"
#include "gbastation/switch/PlayShortcuts.h"
#include <atomic>
#include "Core/SaveState.h"
#include "Core/KeyMap.h"
#include "gbastation/switch/PauseBridge.h"
#include "native_game.h"
#include "woplay-sdk/modules/common/include/woplay/common/input_binding.hpp"

namespace WoPSP {
static SpeedKey speedKey;
static std::atomic<int> activeSpeed{-1};

int ActiveSpeed() {
	return activeSpeed.load(std::memory_order_relaxed);
}

void SpeedButton(bool down, bool allowed) {
	const bool active = speedKey.Update(down, allowed);
	auto &core = PSP_CoreParameter();
	core.fastForward = active && !speedKey.percent;
	core.fpsLimit = active && speedKey.percent ? FPSLimit::CUSTOM1 : FPSLimit::NORMAL;
	activeSpeed.store(active ? speedKey.percent : -1, std::memory_order_relaxed);
}

void StopSpeed() {
	SpeedButton(false, false);
}

const char *MenuShortcut() {
	const char *binding = wo_option("menu_hotkey", "ZL+ZR");
	return *binding && std::string_view(binding) != "None" ? binding : "ZL+ZR";
}

static bool MenuHeld(uint64_t buttons) {
	static constexpr struct { std::string_view name; uint64_t mask; } keys[] = {
		{"A", HidNpadButton_A}, {"B", HidNpadButton_B}, {"X", HidNpadButton_X},
		{"Y", HidNpadButton_Y}, {"L", HidNpadButton_L}, {"R", HidNpadButton_R},
		{"ZL", HidNpadButton_ZL}, {"ZR", HidNpadButton_ZR}, {"Plus", HidNpadButton_Plus},
		{"Minus", HidNpadButton_Minus}, {"Up", HidNpadButton_Up}, {"Down", HidNpadButton_Down},
		{"Left", HidNpadButton_Left}, {"Right", HidNpadButton_Right}, {"StickL", HidNpadButton_StickL},
		{"StickR", HidNpadButton_StickR}, {"LStickUp", HidNpadButton_StickLUp}, {"LStickDown", HidNpadButton_StickLDown},
		{"LStickLeft", HidNpadButton_StickLLeft}, {"LStickRight", HidNpadButton_StickLRight}, {"RStickUp", HidNpadButton_StickRUp},
		{"RStickDown", HidNpadButton_StickRDown}, {"RStickLeft", HidNpadButton_StickRLeft}, {"RStickRight", HidNpadButton_StickRRight},
	};
	return !gbastation::input_binding::heldChord(MenuShortcut(), [buttons](std::string_view part) {
		for (const auto &key : keys)
			if (part == key.name) return (buttons & key.mask) != 0;
		return false;
	}).empty();
}

bool MenuPressed() {
	static PadState pad{};
	static bool ready = false, held = false;
	if (!ready) {
		padInitializeAny(&pad);
		ready = true;
	}
	padUpdate(&pad);
	const auto buttons = padGetButtons(&pad);
	const bool down = MenuHeld(buttons);
	static UndoTap tap;
	const double now = time_now_d();
	if (tap.Poll(now, SaveState::RecentLoadDeadline(now), buttons & HidNpadButton_ZL, down || (buttons & HidNpadButton_ZR)))
		SaveState::UndoRecentLoad();
	const bool pressed = down && !held;
	held = down;
	return pressed;
}

static InputMapping Map(std::string_view button) {
	static const struct { const char *name; int code; int sign; } buttons[] = {
		{"A", NKCODE_BUTTON_3}, {"B", NKCODE_BUTTON_2}, {"X", NKCODE_BUTTON_1}, {"Y", NKCODE_BUTTON_4},
		{"L", NKCODE_BUTTON_6}, {"R", NKCODE_BUTTON_5}, {"Plus", NKCODE_BUTTON_10}, {"Minus", NKCODE_BUTTON_9},
		{"ZL", JOYSTICK_AXIS_LTRIGGER, 1}, {"ZR", JOYSTICK_AXIS_RTRIGGER, 1},
		{"Up", NKCODE_DPAD_UP}, {"Down", NKCODE_DPAD_DOWN}, {"Left", NKCODE_DPAD_LEFT}, {"Right", NKCODE_DPAD_RIGHT},
		{"StickL", NKCODE_BUTTON_THUMBL}, {"StickR", NKCODE_BUTTON_THUMBR},
		{"LStickUp", JOYSTICK_AXIS_Y, -1}, {"LStickDown", JOYSTICK_AXIS_Y, 1},
		{"LStickLeft", JOYSTICK_AXIS_X, -1}, {"LStickRight", JOYSTICK_AXIS_X, 1},
		{"RStickUp", JOYSTICK_AXIS_RZ, -1}, {"RStickDown", JOYSTICK_AXIS_RZ, 1},
		{"RStickLeft", JOYSTICK_AXIS_Z, -1}, {"RStickRight", JOYSTICK_AXIS_Z, 1},
	};
	for (auto b : buttons) {
		if (button == b.name)
			return b.sign ? InputMapping(DEVICE_ID_PAD_0, b.code, b.sign) : InputMapping(DEVICE_ID_PAD_0, b.code);
	}
	return {};
}

static void Bind(int key, std::string_view alternatives) {
	KeyMap::SetInputMapping(key, {}, true);
	while (!alternatives.empty()) {
		const size_t end = alternatives.find('|');
		auto chord = alternatives.substr(0, end);
		KeyMap::MultiInputMapping combo;
		while (!chord.empty()) {
			const size_t split = chord.find('+');
			const auto mapped = Map(chord.substr(0, split));
			if (!mapped.keyCode || combo.mappings.size() >= 3) {
				combo = {};
				break;
			}
			combo.mappings.push_back(mapped);
			if (split == chord.npos) break;
			chord.remove_prefix(split + 1);
		}
		if (!combo.empty()) KeyMap::SetInputMapping(key, combo, false);
		if (end == alternatives.npos) break;
		alternatives.remove_prefix(end + 1);
	}
}

void ApplyBindings() {
	const std::string filter = wo_option("filter", "0");
	g_Config.vPostShaderNames.clear();
	if (filter != "0" && std::string_view(wo_option("shaderEnabled", "false")) != "true")
		g_Config.vPostShaderNames.push_back(filter);
	Bind(VIRTKEY_PAUSE, "");
	Bind(VIRTKEY_SPEED_ANALOG, "");
	Bind(VIRTKEY_SPEED_CUSTOM1, "");
	Bind(VIRTKEY_SPEED_CUSTOM2, "");
	Bind(VIRTKEY_SPEED_TOGGLE, "");
	StopSpeed();
	speedKey.Configure(wo_option("fast_forward_mode", "hold"), wo_option("fast_forward_speed", "200"));
	g_Config.iAltSpeedPercent1 = speedKey.percent;
	g_Config.iAltSpeedVolume = std::clamp(std::atoi(wo_option("fast_forward_volume", "100")), 0, 100);
	SaveState::SetRecentLoadEnabled(std::string_view(wo_option("undo_load_state", "true")) != "false");
	Bind(CTRL_CIRCLE, wo_option("psp.key.circle", "A"));
	Bind(CTRL_CROSS, wo_option("psp.key.cross", "B"));
	Bind(CTRL_TRIANGLE, wo_option("psp.key.triangle", "X"));
	Bind(CTRL_SQUARE, wo_option("psp.key.square", "Y"));
	Bind(CTRL_LTRIGGER, wo_option("psp.key.l", "L"));
	Bind(CTRL_RTRIGGER, wo_option("psp.key.r", "R"));
	Bind(CTRL_START, wo_option("psp.key.start", "Plus"));
	Bind(CTRL_SELECT, wo_option("psp.key.select", "Minus"));
	Bind(CTRL_UP, wo_option("psp.key.up", "Up"));
	Bind(CTRL_DOWN, wo_option("psp.key.down", "Down"));
	Bind(CTRL_LEFT, wo_option("psp.key.left", "Left"));
	Bind(CTRL_RIGHT, wo_option("psp.key.right", "Right"));
	Bind(VIRTKEY_AXIS_Y_MAX, wo_option("psp.key.analogUp", "LStickUp"));
	Bind(VIRTKEY_AXIS_Y_MIN, wo_option("psp.key.analogDown", "LStickDown"));
	Bind(VIRTKEY_AXIS_X_MIN, wo_option("psp.key.analogLeft", "LStickLeft"));
	Bind(VIRTKEY_AXIS_X_MAX, wo_option("psp.key.analogRight", "LStickRight"));
	Bind(VIRTKEY_FASTFORWARD, wo_option("psp.key.fast", "StickR"));
	Bind(VIRTKEY_SAVE_STATE, wo_option("psp.key.quickSave", "None"));
	Bind(VIRTKEY_LOAD_STATE, wo_option("psp.key.quickLoad", "None"));
	const std::string_view rewind = wo_option("psp.key.rewind", "None");
	Bind(VIRTKEY_REWIND, rewind);
	// Off by default. Avoid periodic PSP snapshots until the player assigns rewind.
	const int interval = std::clamp(std::atoi(wo_option("rewind_interval_seconds", "2")), 1, 10);
	g_Config.iRewindSnapshotInterval = rewind.empty() || rewind == "None" ? 0 : interval;
	SaveState::SetRewindLimit(std::atoi(wo_option("rewind_max_frames", "10")));
	if (!g_Config.iRewindSnapshotInterval && SaveState::CanRewind())
		SaveState::DiscardRewind();
	KeyMap::UpdateNativeMenuKeys();
}

extern "C" void *__real_envGetHeapOverrideAddr();
extern "C" uint64_t __real_envGetHeapOverrideSize();

void RecordHeap(const char *phase) {
	if (!envHasHeapOverride() || !woplay_core_log_enabled(2)) return;
	uint64_t pos = 0;
	const uint64_t start = reinterpret_cast<uint64_t>(__real_envGetHeapOverrideAddr());
	const uint64_t size = __real_envGetHeapOverrideSize();
	if (R_FAILED(svcGetInfo(&pos, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0)) ||
		!pos || start < pos || !size || size > UINT64_MAX - start) return;
	const uint64_t end = start + size;
	size_t device = 0, ipc = 0, uncached = 0, borrowed = 0;
	while (pos < end) {
		MemoryInfo info{};
		u32 page;
		if (R_FAILED(svcQueryMemory(&info, &page, pos)) || info.addr + info.size <= pos) {
			woplay_core_log(3, "HBL", "PSP heap scan incomplete");
			return;
		}
		const uint64_t next = std::min(info.addr + info.size, end);
		if (info.device_refcount || (info.attr & MemAttr_IsDeviceMapped)) device += next - pos;
		if (info.ipc_refcount || (info.attr & MemAttr_IsIpcMapped)) ipc += next - pos;
		if (info.attr & MemAttr_IsUncached) uncached += next - pos;
		if (info.attr & MemAttr_IsBorrowed) borrowed += next - pos;
		pos = next;
	}
	char message[192];
	snprintf(message, sizeof(message), "PPSSPP %s device=%zu ipc=%zu uncached=%zu borrowed=%zu", phase, device, ipc, uncached, borrowed);
	woplay_core_log(2, "HBL", message);
}
}

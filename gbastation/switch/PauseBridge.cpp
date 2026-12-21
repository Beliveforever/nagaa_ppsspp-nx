// Copyright (c) 2012- PPSSPP Project.
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later.

#include "Common/GPU/Vulkan/VulkanContext.h"
#include "gbastation/switch/PauseBridge.h"
#include "vulkan_pause.h"
#include "native_game.h"
#include "Common/System/OSD.h"
#include "Common/TimeUtil.h"
#include "gbastation/switch/Notices.h"
#include <algorithm>
#include <atomic>
#include <mutex>

extern "C" void psp_effects_draw(VkPhysicalDevice, VkDevice, VkQueue, unsigned, VkCommandBuffer,
    VkImage, VkFormat, VkRenderPass, VkFramebuffer, unsigned, unsigned, unsigned, bool);
extern "C" void psp_effects_shutdown();

extern "C" void wo_psp_menu_error(const char *message) {
	woplay_core_log(4, "menu", message);
}

namespace WoPSP {
static std::mutex lock;
static WoPauseFrame frame{};
static bool visible, initialized, retiring;
static std::atomic<bool> reload{true};
static VkCommandBuffer commands;
static VkDevice device;

void ReloadEffects() { reload = true; }

void Open(const WoPauseFrame &snapshot) {
	std::lock_guard<std::mutex> guard(lock);
	frame = snapshot;
	visible = true;
}

void Close() {
	std::lock_guard<std::mutex> guard(lock);
	visible = false;
	retiring = initialized;
	frame = {};
}

int Poll(int *index, bool *changed) {
	std::lock_guard<std::mutex> guard(lock);
	*index = frame.index;
	*changed = frame.changed;
	frame.changed = 0;
	const int action = frame.action;
	if (action != WoCheat) frame.action = WoNone;
	return action;
}

void ResumeCheats() {
	std::lock_guard<std::mutex> guard(lock);
	frame.action = WoNone;
}

// The menu worker records only while the Vulkan submission thread is waiting
// for it. The render pass, image acquisition and presentation belong to PSP.
static bool Present(void *, uint32_t, uint32_t, void (*draw)(VkCommandBuffer, void *), void *data) {
	static bool first = true;
	if (first) {
		first = false;
		woplay_core_log(2, "PSP", "Recording shared menu draw calls");
	}
	draw(commands, data);
	return true;
}

static void Wait(void *) {
	if (device)
		PPSSPP_VK::vkDeviceWaitIdle(device);
}

static void End() {
	if (initialized) {
		Wait(nullptr);
		wo_glass_end();
		initialized = false;
	}
	retiring = false;
}

static void Setup(VulkanContext *vk, VkRenderPass pass) {
	if (device) return;
	device = vk->GetDevice();
	WoVulkanMenu menu{vk->GetInstance(), vk->GetCurrentPhysicalDevice(), device, vk->GetGraphicsQueue(),
		(uint32_t)vk->GetGraphicsQueueFamilyIndex(), (uint32_t)vk->GetInflightFrames(), pass,
		PPSSPP_VK::vkGetInstanceProcAddr, nullptr, Present, Wait};
	wo_vulkan_menu_setup(&menu);
}

struct Hit {
	float x, y, right, bottom;
	double start;
	std::string id;
};
static std::vector<Hit> hits;

int DialogButton(float x, float y) {
	std::lock_guard<std::mutex> guard(lock);
	for (const auto &h : hits) {
		if (x < h.x || x >= h.right || y < h.y || y >= h.bottom) continue;
		if (h.id == "woplay_confirm") return x > .5f ? 1 : -1;
		if (h.id == "woplay_alert") return 1;
	}
	return 0;
}

bool DismissNotice(float x, float y) {
	Hit found{};
	{
		std::lock_guard<std::mutex> guard(lock);
		auto it = std::find_if(hits.begin(), hits.end(), [=](const Hit &h) {
			return x >= h.x && y >= h.y && x < h.right && y < h.bottom;
		});
		if (it == hits.end() || it->id == "woplay_alert" || it->id == "woplay_confirm") return false;
		found = *it;
	}
	g_OSD.ClickMatchingEntry(found.id, found.start, time_now_d());
	return true;
}

static NoticeKind Kind(const OnScreenDisplay::Entry &entry) {
	if (entry.id == "woplay_menu") return NoticeKind::Menu;
	if (entry.id == "woplay_alert") return NoticeKind::Alert;
	if (entry.id == "woplay_confirm") return NoticeKind::Confirm;
	switch (entry.type) {
	case OSDType::MESSAGE_CENTERED_ERROR:
	case OSDType::MESSAGE_ERROR_DUMP:
	case OSDType::MESSAGE_ERROR: return NoticeKind::Error;
	case OSDType::MESSAGE_CENTERED_WARNING:
	case OSDType::MESSAGE_WARNING: return NoticeKind::Warning;
	case OSDType::MESSAGE_SUCCESS: return NoticeKind::Success;
	case OSDType::PROGRESS_BAR: return NoticeKind::Progress;
	case OSDType::STATUS_ICON:
		if (entry.iconName == "I_ROTATE_LEFT") return NoticeKind::Load;
		if (entry.iconName == "I_ROTATE_RIGHT") return NoticeKind::Save;
		return NoticeKind::Speed;
	default: return NoticeKind::Info;
	}
}

static void Notices(VulkanContext *vk, VkRenderPass pass) {
	hits.clear();
	const auto entries = g_OSD.Entries();
	const int speed = visible ? -1 : ActiveSpeed();
	if (entries.empty() && speed < 0) return;
	const double now = time_now_d();
	WoNotice notices[4]{};
	const OnScreenDisplay::Entry *sources[3]{};
	int count = 0;
	for (const auto &entry : entries) {
		if (now < entry.startTime || now >= entry.endTime) continue;
		const auto kind = Kind(entry);
		const bool dialog = kind == NoticeKind::Alert || kind == NoticeKind::Confirm;
		if (dialog) count = 0;
		if (count == 3 || (visible && kind == NoticeKind::Menu)) continue;
		const char *label = entry.text.c_str();
		if (kind == NoticeKind::Save) label = "正在保存游戏";
		if (kind == NoticeKind::Load) label = "正在读取游戏";
		if (!*label) continue;
		const float progress = kind == NoticeKind::Progress && entry.maxValue > entry.minValue ?
			std::clamp((entry.progress-entry.minValue)/(entry.maxValue-entry.minValue), 0.f, 1.f) : -1.f;
		float alpha = (float)std::min({1.0, (now-entry.startTime)*7.0, (entry.endTime-now)*5.0});
		sources[count] = &entry;
		notices[count++] = {kind, label, entry.text2.c_str(), alpha, progress};
		if (dialog) break;
	}
	const int interactive = count;
	if (speed >= 0 && (!count || (notices[0].kind != NoticeKind::Alert && notices[0].kind != NoticeKind::Confirm))) {
		const char *label = speed == 0 ? "无限制" : speed == 150 ? "1.5×" : speed == 300 ? "3×" : speed == 400 ? "4×" : "2×";
		notices[count++] = {NoticeKind::Rate, label, "", 1.f, -1.f};
	}
	if (!count) return;
	Setup(vk, pass);
	if (!psp_notices_draw(notices, count, vk->GetBackbufferWidth(), vk->GetBackbufferHeight(), now)) return;
	for (int i = 0; i < interactive; ++i) {
		const auto &n = notices[i];
		if (n.right > n.left)
			hits.push_back({n.left, n.top, n.right, n.bottom, sources[i]->startTime, sources[i]->id});
	}
}

void Compose(VulkanContext *vk, VkCommandBuffer cmd, VkImage image, VkRenderPass pass, VkFramebuffer target, int slot) {
	std::lock_guard<std::mutex> guard(lock);
	if (retiring) End();
	commands = cmd;
	if (!visible) {
		psp_effects_draw(vk->GetCurrentPhysicalDevice(), vk->GetDevice(), vk->GetGraphicsQueue(),
			vk->GetGraphicsQueueFamilyIndex(), cmd, image, vk->GetSwapchainFormat(), pass, target,
			vk->GetBackbufferWidth(), vk->GetBackbufferHeight(), slot, reload.exchange(false));
	} else if (!frame.action) {
		Setup(vk, pass);
		if (!initialized)
			woplay_core_log(2, "PSP", "WoPlay Vulkan pause opened");
		initialized = true;
		frame.renderWidth = vk->GetBackbufferWidth();
		frame.renderHeight = vk->GetBackbufferHeight();
		if (!wo_vulkan_menu_frame(&frame)) {
			woplay_core_log(4, "PSP", "Shared pause renderer unavailable");
			frame.action = -1;
		}
	}
	Notices(vk, pass);
	commands = VK_NULL_HANDLE;
}

void Shutdown() {
	std::lock_guard<std::mutex> guard(lock);
	End();
	wo_glass_shutdown();
	psp_notices_shutdown();
	const WoVulkanMenu empty{};
	wo_vulkan_menu_setup(&empty);
	device = VK_NULL_HANDLE;
	hits.clear();
	psp_effects_shutdown();
	reload = true;
}
}

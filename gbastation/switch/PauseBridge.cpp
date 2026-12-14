// Copyright (c) 2012- PPSSPP Project.
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later.

#include "Common/GPU/Vulkan/VulkanContext.h"
#include "gbastation/switch/PauseBridge.h"
#include "vulkan_pause.h"
#include "native_game.h"
#include <atomic>
#include <mutex>

extern "C" void psp_effects_draw(VkPhysicalDevice, VkDevice, VkQueue, unsigned, VkCommandBuffer,
    VkImage, VkFormat, VkRenderPass, VkFramebuffer, unsigned, unsigned, unsigned, bool);
extern "C" void psp_effects_shutdown();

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
	frame.action = WoNone;
	return action;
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
		const WoVulkanMenu empty{};
		wo_vulkan_menu_setup(&empty);
		initialized = false;
		device = VK_NULL_HANDLE;
	}
	retiring = false;
}

bool Overlay(VulkanContext *vk, VkRenderPass pass, VkCommandBuffer cmd) {
	std::lock_guard<std::mutex> guard(lock);
	if (retiring)
		End();
	if (!visible)
		return false;
	if (frame.action)
		return true;
	if (!initialized) {
		device = vk->GetDevice();
		WoVulkanMenu menu{vk->GetInstance(), vk->GetCurrentPhysicalDevice(), device, vk->GetGraphicsQueue(),
			(uint32_t)vk->GetGraphicsQueueFamilyIndex(), (uint32_t)vk->GetInflightFrames(), pass,
			PPSSPP_VK::vkGetInstanceProcAddr, nullptr, Present, Wait};
		wo_vulkan_menu_setup(&menu);
		initialized = true;
		woplay_core_log(2, "PSP", "WoPlay Vulkan pause opened");
	}
	frame.renderWidth = vk->GetBackbufferWidth();
	frame.renderHeight = vk->GetBackbufferHeight();
	commands = cmd;
	if (!wo_vulkan_menu_frame(&frame)) {
		woplay_core_log(4, "PSP", "Shared pause renderer unavailable");
		frame.action = -1;
	}
	commands = VK_NULL_HANDLE;
	return true;
}

void Effects(VulkanContext *vk, VkCommandBuffer cmd, VkImage image, VkRenderPass pass, VkFramebuffer target, int slot) {
	psp_effects_draw(vk->GetCurrentPhysicalDevice(), vk->GetDevice(), vk->GetGraphicsQueue(),
		vk->GetGraphicsQueueFamilyIndex(), cmd, image, vk->GetSwapchainFormat(), pass, target,
		vk->GetBackbufferWidth(), vk->GetBackbufferHeight(), slot, reload.exchange(false));
}

void Shutdown() {
	std::lock_guard<std::mutex> guard(lock);
	End();
	wo_glass_shutdown();
	psp_effects_shutdown();
	reload = true;
}
}

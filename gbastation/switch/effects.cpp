// Copyright (c) 2012- PPSSPP Project.
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later.

#include "woplay_effects.h"
#include "TicoVulkan.h"
#include "native_game.h"
#include "psp_layout.h"
#include <algorithm>
#include <array>

namespace {
using namespace TicoVulkan;
constexpr uint32_t vertex[] =
#include "screen.vert.inc"
;
constexpr uint32_t fragment[] =
#include "screen.frag.inc"
;

struct Effects {
	VkDevice device{};
	VkDescriptorSetLayout layout{};
	VkPipelineLayout pipelineLayout{};
	VkPipeline pipeline{};
	VkDescriptorPool pool{};
	VkSampler sampler{};
	std::array<Image, kFramesInFlight> sources{};
	std::array<VkDescriptorSet, kFramesInFlight> sets{};
	bool active = false;

	bool Init(VkRenderPass pass) {
		VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
		si.minFilter = si.magFilter = VK_FILTER_LINEAR;
		si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		if (vkCreateSampler(device, &si, nullptr, &sampler)) return false;
		VkDescriptorSetLayoutBinding bindings[2]{};
		for (unsigned i = 0; i < 2; ++i)
			bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
		VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		li.bindingCount = 2; li.pBindings = bindings;
		if (vkCreateDescriptorSetLayout(device, &li, nullptr, &layout)) return false;
		VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 20};
		VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		pi.setLayoutCount = 1; pi.pSetLayouts = &layout;
		pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &push;
		if (vkCreatePipelineLayout(device, &pi, nullptr, &pipelineLayout)) return false;
		VkDescriptorPoolSize count{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2*kFramesInFlight};
		VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		poolInfo.maxSets = kFramesInFlight; poolInfo.poolSizeCount = 1; poolInfo.pPoolSizes = &count;
		if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool)) return false;
		for (auto &set : sets) {
			VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
			allocation.descriptorPool = pool; allocation.descriptorSetCount = 1; allocation.pSetLayouts = &layout;
			if (vkAllocateDescriptorSets(device, &allocation, &set)) return false;
		}
		VkPipelineShaderStageCreateInfo stages[2]{};
		for (int i = 0; i < 2; ++i) {
			VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
			module.codeSize = i ? sizeof(fragment) : sizeof(vertex);
			module.pCode = i ? fragment : vertex;
			stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
			stages[i].pName = "main";
			if (vkCreateShaderModule(device, &module, nullptr, &stages[i].module)) {
				if (i) vkDestroyShaderModule(device, stages[0].module, nullptr);
				return false;
			}
		}
		VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
		VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
		ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
		vp.viewportCount = vp.scissorCount = 1;
		VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
		rs.lineWidth = 1;
		VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
		ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
		VkPipelineColorBlendAttachmentState color{};
		color.colorWriteMask = 15;
		VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
		blend.attachmentCount = 1; blend.pAttachments = &color;
		VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
		VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
		dyn.dynamicStateCount = 2; dyn.pDynamicStates = states;
		VkGraphicsPipelineCreateInfo pc{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
		pc.stageCount = 2; pc.pStages = stages; pc.pVertexInputState = &vi; pc.pInputAssemblyState = &ia;
		pc.pViewportState = &vp; pc.pRasterizationState = &rs; pc.pMultisampleState = &ms;
		pc.pDepthStencilState = &depth; pc.pColorBlendState = &blend; pc.pDynamicState = &dyn;
		pc.layout = pipelineLayout; pc.renderPass = pass;
		const auto result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pc, nullptr, &pipeline);
		for (auto &stage : stages) vkDestroyShaderModule(device, stage.module, nullptr);
		return result == VK_SUCCESS;
	}

	void Shutdown() {
		if (!device) return;
		vkDeviceWaitIdle(device);
		vkDestroyPipeline(device, pipeline, nullptr);
		vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
		vkDestroyDescriptorPool(device, pool, nullptr);
		vkDestroyDescriptorSetLayout(device, layout, nullptr);
		vkDestroySampler(device, sampler, nullptr);
		for (auto &source : sources) DestroyImage(source);
		WoEffects::Shutdown();
		*this = {};
	}
};
Effects fx;
}

extern "C" void psp_effects_shutdown() { fx.Shutdown(); }

// Copy the completed PSP display only when a post-process is selected. Reuse
// the game's render pass and framebuffer so no swapchain views outlive them.
extern "C" void psp_effects_draw(VkPhysicalDevice gpu, VkDevice dev, VkQueue queue, unsigned family,
		VkCommandBuffer cmd, VkImage image, VkFormat format, VkRenderPass pass, VkFramebuffer target,
		unsigned w, unsigned h, unsigned slot, bool reload) {
	if (slot >= kFramesInFlight || !image || !w || !h) return;
	if (reload) {
		if (!fx.device) {
			fx.device = dev;
			WoEffects::Setup(gpu, dev, queue, family);
		} else {
			vkQueueWaitIdle(queue);
		}
		fx.active = WoEffects::Reload() || WoEffects::Overlay(true) || WoEffects::Overlay(false);
		if (fx.active && !fx.pipeline && !fx.Init(pass)) {
			woplay_core_log(4, "PSP", "Display pipeline creation failed");
			fx.Shutdown();
		}
	}
	if (!fx.active) return;
	WoEffects::BeginFrame(slot);
	auto &src = fx.sources[slot];
	if (!src.image || src.width != w || src.height != h || src.format != format) {
		DestroyImage(src);
		if (!CreateImage(src, w, h, format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) {
			fx.active = false;
			return;
		}
	}
	// Replace the game's open pass with the filtered one. The caller draws
	// notifications last, so the selected shader cannot tint the UI.
	vkCmdEndRenderPass(cmd);
	TransitionImage(cmd, image, 1, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
	TransitionImage(cmd, src.image, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
	VkImageCopy copy{};
	copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	copy.extent = {w, h, 1};
	vkCmdCopyImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, src.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
	TransitionImage(cmd, src.image, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	TransitionImage(cmd, image, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
		VK_ACCESS_TRANSFER_READ_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
	const auto filtered = WoEffects::Process(cmd, 0, src.image, w, h, w, h);
	const auto mask = WoEffects::Overlay(true) ? WoEffects::Overlay(true) : WoEffects::Overlay(false);
	VkDescriptorImageInfo images[2] = {
		{fx.sampler, filtered ? filtered : src.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{fx.sampler, mask ? mask : src.view, mask ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
	VkWriteDescriptorSet writes[2]{};
	for (unsigned i = 0; i < 2; ++i) {
		auto &write = writes[i];
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = fx.sets[slot]; write.dstBinding = i;
		write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		write.descriptorCount = 1; write.pImageInfo = &images[i];
	}
	vkUpdateDescriptorSets(dev, 2, writes, 0, nullptr);
	VkClearValue clears[2]{};
	VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
	begin.renderPass = pass; begin.framebuffer = target;
	begin.renderArea.extent = {w, h};
	begin.clearValueCount = 2; begin.pClearValues = clears;
	vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
	VkViewport viewport{0, 0, float(w), float(h), 0, 1};
	vkCmdSetViewport(cmd, 0, 1, &viewport);
	vkCmdSetScissor(cmd, 0, 1, &begin.renderArea);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fx.pipeline);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fx.pipelineLayout, 0, 1, &fx.sets[slot], 0, nullptr);
	const auto r = psp_layout_rect(float(w), float(h));
	struct { int mode; float left, top, right, bottom; } params{!mask ? 0 : WoEffects::Overlay(true) ? 1 : 2,
		r.x / w, r.y / h, (r.x + r.width) / w, (r.y + r.height) / h};
	vkCmdPushConstants(cmd, fx.pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(params), &params);
	vkCmdDraw(cmd, 3, 1, 0, 0);
}

#pragma once

#include "gbastation/switch/RewindPreview.h"

namespace WoPSP {
// Called after the game's final render pass. Downsample on the GPU. Never
// flush the queue or read a swapchain-sized image back on the game thread.
inline void CapturePreview(VulkanContext *vk, VkCommandBuffer cmd, VkImage source) {
	auto point = TakePreview();
	if (!point || !source || !(vk->GetSurfaceCapabilities().supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
		return;
	const int w = WoPspMenu::width, h = WoPspMenu::height;
	const int bytes = w * h * 4;
	auto allocator = vk->Allocator();
	VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	imageInfo.imageType = VK_IMAGE_TYPE_2D;
	imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
	imageInfo.extent = {w, h, 1};
	imageInfo.mipLevels = imageInfo.arrayLayers = 1;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	VmaAllocationCreateInfo alloc{};
	alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;
	VmaAllocation gpuMem, cpuMem;
	VkImage small;
	if (vmaCreateImage(allocator, &imageInfo, &alloc, &small, &gpuMem, nullptr) != VK_SUCCESS) return;
	VkBuffer buffer;
	VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	info.size = bytes;
	alloc.usage = VMA_MEMORY_USAGE_GPU_TO_CPU;
	if (vmaCreateBuffer(allocator, &info, &alloc, &buffer, &cpuMem, nullptr) != VK_SUCCESS) {
		vmaDestroyImage(allocator, small, gpuMem);
		return;
	}

	auto transition = [&](VkImage image, VkImageLayout from, VkImageLayout to,
			VkAccessFlags before, VkAccessFlags after, VkPipelineStageFlags src, VkPipelineStageFlags dst) {
		VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		barrier.srcAccessMask = before;
		barrier.dstAccessMask = after;
		barrier.oldLayout = from;
		barrier.newLayout = to;
		barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = image;
		barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &barrier);
	};
	const auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
	const auto read = VK_ACCESS_TRANSFER_READ_BIT, write = VK_ACCESS_TRANSFER_WRITE_BIT;
	const auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	transition(source, vk->GetPresentLayout(), src, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, read,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, transfer);
	transition(small, VK_IMAGE_LAYOUT_UNDEFINED, dst, 0, write, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, transfer);
	VkImageBlit blit{};
	blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	blit.srcOffsets[1] = {vk->GetBackbufferWidth(), vk->GetBackbufferHeight(), 1};
	blit.dstOffsets[1] = {w, h, 1};
	vkCmdBlitImage(cmd, source, src, small, dst, 1, &blit, VK_FILTER_LINEAR);
	transition(source, src, vk->GetPresentLayout(), read, 0, transfer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
	transition(small, dst, src, write, read, transfer, transfer);
	VkBufferImageCopy copy{};
	copy.imageSubresource = blit.dstSubresource;
	copy.imageExtent = {w, h, 1};
	vkCmdCopyImageToBuffer(cmd, small, src, buffer, 1, &copy);
	VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	barrier.srcAccessMask = write;
	barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(cmd, transfer, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);

	vk->Delete().QueueCallback([=](VulkanContext *) {
		void *data = nullptr;
		if (vmaMapMemory(allocator, cpuMem, &data) == VK_SUCCESS) {
			if (vmaInvalidateAllocation(allocator, cpuMem, 0, bytes) == VK_SUCCESS) {
				auto pixels = static_cast<unsigned char *>(data);
				point->pixels.assign(pixels, pixels + bytes);
				for (int i = 3; i < bytes; i += 4) point->pixels[i] = 255;
				point->ready = true;
			}
			vmaUnmapMemory(allocator, cpuMem);
		}
		vmaDestroyBuffer(allocator, buffer, cpuMem);
		vmaDestroyImage(allocator, small, gpuMem);
	});
}
} // namespace WoPSP

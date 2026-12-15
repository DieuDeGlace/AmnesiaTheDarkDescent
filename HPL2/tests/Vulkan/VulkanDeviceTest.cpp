/*
 * Copyright © 2009-2020 Frictional Games
 * 
 * This file is part of Amnesia: The Dark Descent.
 * 
 * Amnesia: The Dark Descent is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version. 

 * Amnesia: The Dark Descent is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with Amnesia: The Dark Descent.  If not, see <https://www.gnu.org/licenses/>.
 */

//Milestone 1 test: device, frame loop and readback, offscreen (no window).
//Run with no arguments. Exit code 0 = pass.

#include "impl/vulkan/VulkanDevice.h"
#include "system/LowLevelSystem.h"
#include "system/String.h"

#include <vma/vk_mem_alloc.h>
#include <cstdio>
#include <cstring>

using namespace hpl;

//The engine's own entry point (WinMain) calls this. The test is a console program with its own
//main, so this is never called, it is only needed to link the engine library.
int hplMain(const tString &asCommandLine){ return 0;}

static int glFailures = 0;

static void Check(bool abX, const char *asWhat)
{
	printf("%s %s\n", abX ? "PASS" : "FAIL", asWhat);
	if(abX==false) ++glFailures;
}

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_device_test.log"));

	cVulkanDevice device;
	cVulkanDeviceSettings settings;
	settings.mbValidation = true;

	if(device.Init(settings)==false)
	{
		printf("FAIL device init\n");
		return 1;
	}
	printf("Device: %s\n", device.GetProperties().deviceName);

	const unsigned int lSize = 64;

	////////////////////////////
	// Offscreen color image
	VkImageCreateInfo imageInfo = {};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = VK_IMAGE_TYPE_2D;
	imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
	imageInfo.extent.width = lSize;
	imageInfo.extent.height = lSize;
	imageInfo.extent.depth = 1;
	imageInfo.mipLevels = 1;
	imageInfo.arrayLayers = 1;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

	VmaAllocationCreateInfo imageAllocInfo = {};
	imageAllocInfo.usage = VMA_MEMORY_USAGE_AUTO;

	VkImage image;
	VmaAllocation imageAlloc;
	Check(vmaCreateImage(device.GetAllocator(), &imageInfo, &imageAllocInfo, &image, &imageAlloc, NULL)==VK_SUCCESS, "create image");

	////////////////////////////
	// Readback buffer
	VkBufferCreateInfo bufferInfo = {};
	bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufferInfo.size = lSize*lSize*4;
	bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

	VmaAllocationCreateInfo bufferAllocInfo = {};
	bufferAllocInfo.usage = VMA_MEMORY_USAGE_AUTO;
	bufferAllocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

	VkBuffer buffer;
	VmaAllocation bufferAlloc;
	VmaAllocationInfo bufferAllocResult;
	Check(vmaCreateBuffer(device.GetAllocator(), &bufferInfo, &bufferAllocInfo, &buffer, &bufferAlloc, &bufferAllocResult)==VK_SUCCESS, "create readback buffer");

	////////////////////////////
	// Single time commands: put the image in a known layout
	VkCommandBuffer uploadCmd = device.BeginSingleTimeCommands();
	cVulkanDevice::TransitionImage(uploadCmd, image, VK_IMAGE_ASPECT_COLOR_BIT,
									VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
									VK_PIPELINE_STAGE_2_NONE, 0,
									VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
	device.EndSingleTimeCommands(uploadCmd);

	////////////////////////////
	// Frames, more than frames in flight so the ring wraps.
	//Each frame clears to a different color, the last one is read back.
	const int lFrames = 5;
	VkClearColorValue clearColor = {};
	for(int i=0; i<lFrames; ++i)
	{
		VkCommandBuffer cmd = device.BeginFrame();

		clearColor.float32[0] = (float)i / (float)(lFrames-1);
		clearColor.float32[1] = 0.5f;
		clearColor.float32[2] = 1.0f - clearColor.float32[0];
		clearColor.float32[3] = 1.0f;

		VkImageSubresourceRange range = {};
		range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		range.levelCount = 1;
		range.layerCount = 1;

		//Wait for the last frame's copy before clearing again
		cVulkanDevice::TransitionImage(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT,
										VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
										VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
										VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
		vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearColor, 1, &range);

		cVulkanDevice::TransitionImage(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT,
										VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
										VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
										VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

		VkBufferImageCopy region = {};
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.layerCount = 1;
		region.imageExtent.width = lSize;
		region.imageExtent.height = lSize;
		region.imageExtent.depth = 1;
		vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);

		cVulkanDevice::TransitionImage(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT,
										VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
										VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
										VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

		device.EndFrame();
	}
	Check(device.GetFrameCount()==(unsigned int)lFrames, "frame count");

	device.WaitIdle();

	////////////////////////////
	// Check the last clear color
	vmaInvalidateAllocation(device.GetAllocator(), bufferAlloc, 0, VK_WHOLE_SIZE);
	const unsigned char *pPixels = (const unsigned char*)bufferAllocResult.pMappedData;

	bool bAllMatch = true;
	for(unsigned int i=0; i<lSize*lSize; ++i)
	{
		const unsigned char *pPix = &pPixels[i*4];
		if(pPix[0]!=255 || pPix[1]<127 || pPix[1]>128 || pPix[2]!=0 || pPix[3]!=255) bAllMatch = false;
	}
	printf("First pixel: %d %d %d %d\n", pPixels[0], pPixels[1], pPixels[2], pPixels[3]);
	Check(bAllMatch, "readback matches last clear color");

	vmaDestroyBuffer(device.GetAllocator(), buffer, bufferAlloc);
	vmaDestroyImage(device.GetAllocator(), image, imageAlloc);

	int lValidationErrors = device.GetValidationErrorCount();
	device.Destroy();

	printf("Validation errors: %d\n", lValidationErrors);
	Check(lValidationErrors==0, "no validation errors");

	printf(glFailures==0 ? "ALL PASSED\n" : "%d FAILED\n", glFailures);
	return glFailures==0 ? 0 : 1;
}

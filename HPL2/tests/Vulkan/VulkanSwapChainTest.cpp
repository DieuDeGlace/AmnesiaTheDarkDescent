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

//Creates a swap chain for a hidden window (never shown, never activated), presents a few frames,
//resizes it and presents again, with the validation layer on.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanSwapChain.h"
#include "system/LowLevelSystem.h"

#include <cstdio>

using namespace hpl;

int hplMain(const tString &asCommandLine){ return 0;}

static int glFailed = 0;
static void Check(bool abOk, const char *asName)
{
	printf("%s %s\n", abOk ? "PASS" : "FAIL", asName);
	if(!abOk) ++glFailed;
}

//Clears the current swap chain image and presents it
static bool PresentFrame(cVulkanDevice& aDevice, cVulkanSwapChain& aSwapChain, float afShade)
{
	VkCommandBuffer cmd = aDevice.BeginFrame();
	cVulkanFrame *pFrame = aDevice.GetCurrentFrame();

	if(aSwapChain.Acquire(pFrame->mImageAvailable)==false)
	{
		aDevice.EndFrame();
		return false;
	}

	cVulkanDevice::TransitionImage(cmd, aSwapChain.GetImage(), VK_IMAGE_ASPECT_COLOR_BIT,
								   VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
								   VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
								   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

	VkClearColorValue color = {{ afShade, 0.2f, 0.4f, 1.0f }};
	VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	vkCmdClearColorImage(cmd, aSwapChain.GetImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);

	cVulkanDevice::TransitionImage(cmd, aSwapChain.GetImage(), VK_IMAGE_ASPECT_COLOR_BIT,
								   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
								   VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
								   VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);

	aDevice.EndFrame(pFrame->mImageAvailable, VK_PIPELINE_STAGE_2_TRANSFER_BIT, aSwapChain.GetPresentSemaphore());
	aSwapChain.Present();
	return true;
}

int main(int argc, char *argv[])
{
	SetLogFile(_W("vulkan_swapchain_test.log"));

	////////////////////////////
	// Hidden window: no WS_VISIBLE and ShowWindow is never called
	WNDCLASSA windowClass = {};
	windowClass.lpfnWndProc = DefWindowProcA;
	windowClass.hInstance = GetModuleHandle(NULL);
	windowClass.lpszClassName = "HplVulkanSwapChainTest";
	RegisterClassA(&windowClass);
	HWND hWnd = CreateWindowExA(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, windowClass.lpszClassName, "Vulkan test",
								WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, NULL, NULL, windowClass.hInstance, NULL);
	Check(hWnd != NULL, "create hidden window");
	Check(IsWindowVisible(hWnd)==FALSE, "window stays hidden");

	////////////////////////////
	// Device with a surface
	cVulkanDevice device;
	std::vector<const char*> vExtensions;
	cVulkanSwapChain::GetInstanceExtensions(vExtensions);
	Check(device.CreateInstance(vExtensions, true), "create instance");

	VkSurfaceKHR surface = cVulkanSwapChain::CreateSurface(device.GetInstance(), hWnd);
	Check(surface != VK_NULL_HANDLE, "create surface");

	cVulkanDeviceSettings settings;
	settings.mbValidation = true;
	settings.mSurface = surface;
	Check(device.Init(settings), "init device");
	Check(device.GetCmdPushDescriptorSet() != NULL, "push descriptors");

	////////////////////////////
	// Swap chain
	cVulkanSwapChain swapChain;
	Check(swapChain.Create(&device, surface, 320, 240, true), "create swap chain");
	printf("  size %dx%d, %d images, format %d\n", swapChain.GetWidth(), swapChain.GetHeight(), swapChain.GetImageCount(), swapChain.GetFormat());

	int lPresented = 0;
	for(int i=0; i<6; ++i) if(PresentFrame(device, swapChain, i/6.0f)) ++lPresented;
	printf("  presented %d of 6\n", lPresented);
	Check(lPresented > 0, "present frames");

	////////////////////////////
	// Resize, no vsync
	SetWindowPos(hWnd, NULL, 0, 0, 640, 480, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	Check(swapChain.Recreate(640, 480, false), "recreate swap chain");
	printf("  size %dx%d, present mode %d\n", swapChain.GetWidth(), swapChain.GetHeight(), swapChain.GetPresentMode());

	lPresented = 0;
	for(int i=0; i<6; ++i) if(PresentFrame(device, swapChain, i/6.0f)) ++lPresented;
	printf("  presented %d of 6\n", lPresented);
	Check(lPresented > 0, "present after resize");

	////////////////////////////
	// Mid frame flush
	VkCommandBuffer cmd = device.BeginFrame();
	cmd = device.FlushFrame();
	Check(cmd != VK_NULL_HANDLE, "flush frame");
	device.EndFrame();

	device.WaitIdle();
	Check(IsWindowVisible(hWnd)==FALSE, "window still hidden");

	swapChain.Destroy();
	vkDestroySurfaceKHR(device.GetInstance(), surface, NULL);
	int lErrors = device.GetValidationErrorCount();
	device.Destroy();
	DestroyWindow(hWnd);

	printf("Validation errors: %d\n", lErrors);
	Check(lErrors==0, "no validation errors");

	printf(glFailed==0 ? "ALL PASSED\n" : "%d FAILED\n", glFailed);
	return glFailed==0 ? 0 : 1;
}

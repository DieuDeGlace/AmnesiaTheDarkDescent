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

#ifdef WIN32
	#define VK_USE_PLATFORM_WIN32_KHR
	#define WIN32_LEAN_AND_MEAN
	#include <windows.h>
#endif

#include "impl/vulkan/VulkanSwapChain.h"
#include "impl/vulkan/VulkanDevice.h"

#include "system/LowLevelSystem.h"

#ifdef WIN32
	#include <vulkan/vulkan_win32.h>
#endif

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanSwapChain::cVulkanSwapChain()
	{
		mpDevice = NULL;
		mSurface = VK_NULL_HANDLE;
		mSwapChain = VK_NULL_HANDLE;
		mFormat = VK_FORMAT_UNDEFINED;
		mPresentMode = VK_PRESENT_MODE_FIFO_KHR;
		mlWidth = 0;
		mlHeight = 0;
		mbVSync = true;
		mbNeedsRecreate = false;
		mlImageIndex = 0;
	}

	cVulkanSwapChain::~cVulkanSwapChain()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	VkSurfaceKHR cVulkanSwapChain::CreateSurface(VkInstance aInstance, void *apNativeWindow)
	{
		VkSurfaceKHR surface = VK_NULL_HANDLE;
	#ifdef WIN32
		VkWin32SurfaceCreateInfoKHR createInfo = {};
		createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
		createInfo.hinstance = GetModuleHandle(NULL);
		createInfo.hwnd = (HWND)apNativeWindow;
		VkResult result = vkCreateWin32SurfaceKHR(aInstance, &createInfo, NULL, &surface);
		if(result != VK_SUCCESS)
		{
			Error("Could not create Vulkan window surface (error %d)\n", result);
			return VK_NULL_HANDLE;
		}
	#else
		Error("Vulkan window surfaces are only implemented on Windows\n");
	#endif
		return surface;
	}

	void cVulkanSwapChain::GetInstanceExtensions(std::vector<const char*>& avExtensions)
	{
		avExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
	#ifdef WIN32
		avExtensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
	#endif
	}

	//-----------------------------------------------------------------------

	bool cVulkanSwapChain::Create(cVulkanDevice *apDevice, VkSurfaceKHR aSurface, int alWidth, int alHeight, bool abVSync)
	{
		mpDevice = apDevice;
		mSurface = aSurface;
		mlWidth = alWidth;
		mlHeight = alHeight;
		mbVSync = abVSync;

		////////////////////////////
		// Format, plain 8 bit like the OpenGL default frame buffer (no sRGB conversion)
		unsigned int lCount=0;
		vkGetPhysicalDeviceSurfaceFormatsKHR(mpDevice->GetPhysicalDevice(), mSurface, &lCount, NULL);
		std::vector<VkSurfaceFormatKHR> vFormats(lCount);
		vkGetPhysicalDeviceSurfaceFormatsKHR(mpDevice->GetPhysicalDevice(), mSurface, &lCount, vFormats.data());
		if(vFormats.empty())
		{
			Error("Vulkan surface has no formats\n");
			return false;
		}

		mFormat = VK_FORMAT_UNDEFINED;
		for(size_t i=0; i<vFormats.size(); ++i)
		{
			if(vFormats[i].colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) continue;
			if(vFormats[i].format == VK_FORMAT_B8G8R8A8_UNORM || vFormats[i].format == VK_FORMAT_R8G8B8A8_UNORM)
			{
				mFormat = vFormats[i].format;
				break;
			}
		}
		if(mFormat == VK_FORMAT_UNDEFINED) mFormat = vFormats[0].format;

		return CreateSwapChain(VK_NULL_HANDLE);
	}

	//-----------------------------------------------------------------------

	bool cVulkanSwapChain::Recreate(int alWidth, int alHeight, bool abVSync)
	{
		if(mpDevice==NULL) return false;

		mlWidth = alWidth;
		mlHeight = alHeight;
		mbVSync = abVSync;

		mpDevice->WaitIdle();
		DestroyImageData();

		VkSwapchainKHR oldSwapChain = mSwapChain;
		mSwapChain = VK_NULL_HANDLE;
		bool bRet = CreateSwapChain(oldSwapChain);
		if(oldSwapChain) vkDestroySwapchainKHR(mpDevice->GetDevice(), oldSwapChain, NULL);
		return bRet;
	}

	//-----------------------------------------------------------------------

	void cVulkanSwapChain::Destroy()
	{
		if(mpDevice==NULL) return;

		mpDevice->WaitIdle();
		DestroyImageData();
		if(mSwapChain) vkDestroySwapchainKHR(mpDevice->GetDevice(), mSwapChain, NULL);
		mSwapChain = VK_NULL_HANDLE;
		mpDevice = NULL;
	}

	//-----------------------------------------------------------------------

	bool cVulkanSwapChain::Acquire(VkSemaphore aSignal)
	{
		if(mbNeedsRecreate || mSwapChain==VK_NULL_HANDLE)
		{
			if(Recreate(mlWidth, mlHeight, mbVSync)==false) return false;
		}

		VkResult result = vkAcquireNextImageKHR(mpDevice->GetDevice(), mSwapChain, UINT64_MAX, aSignal, VK_NULL_HANDLE, &mlImageIndex);
		if(result == VK_ERROR_OUT_OF_DATE_KHR)
		{
			mbNeedsRecreate = true;
			return false;
		}
		if(result == VK_SUBOPTIMAL_KHR)
		{
			//Still usable this frame, recreate next time
			mbNeedsRecreate = true;
		}
		else if(result != VK_SUCCESS)
		{
			Error("Could not get swap chain image (error %d)\n", result);
			return false;
		}

		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanSwapChain::Present()
	{
		VkSemaphore waitSemaphore = mvPresentSemaphores[mlImageIndex];

		VkPresentInfoKHR presentInfo = {};
		presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		presentInfo.waitSemaphoreCount = 1;
		presentInfo.pWaitSemaphores = &waitSemaphore;
		presentInfo.swapchainCount = 1;
		presentInfo.pSwapchains = &mSwapChain;
		presentInfo.pImageIndices = &mlImageIndex;

		VkResult result = vkQueuePresentKHR(mpDevice->GetQueue(), &presentInfo);
		if(result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
		{
			mbNeedsRecreate = true;
		}
		else if(result != VK_SUCCESS)
		{
			Error("Swap chain present failed (error %d)\n", result);
		}
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanSwapChain::CreateSwapChain(VkSwapchainKHR aOldSwapChain)
	{
		VkPhysicalDevice physicalDevice = mpDevice->GetPhysicalDevice();
		mbNeedsRecreate = false;

		VkSurfaceCapabilitiesKHR caps;
		vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, mSurface, &caps);

		////////////////////////////
		// Size, the surface decides if it knows its size
		VkExtent2D extent;
		if(caps.currentExtent.width != 0xFFFFFFFF)
		{
			extent = caps.currentExtent;
		}
		else
		{
			extent.width = (unsigned int)mlWidth;
			extent.height = (unsigned int)mlHeight;
		}
		if(extent.width < caps.minImageExtent.width) extent.width = caps.minImageExtent.width;
		if(extent.height < caps.minImageExtent.height) extent.height = caps.minImageExtent.height;
		if(extent.width > caps.maxImageExtent.width) extent.width = caps.maxImageExtent.width;
		if(extent.height > caps.maxImageExtent.height) extent.height = caps.maxImageExtent.height;

		//Minimized
		if(extent.width==0 || extent.height==0)
		{
			mbNeedsRecreate = true;
			return false;
		}
		mlWidth = (int)extent.width;
		mlHeight = (int)extent.height;

		////////////////////////////
		// Present mode: FIFO is vsync and always there. Without vsync, mailbox avoids tearing, immediate does not.
		mPresentMode = VK_PRESENT_MODE_FIFO_KHR;
		if(mbVSync==false)
		{
			unsigned int lCount=0;
			vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, mSurface, &lCount, NULL);
			std::vector<VkPresentModeKHR> vModes(lCount);
			vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, mSurface, &lCount, vModes.data());
			for(size_t i=0; i<vModes.size(); ++i)
			{
				if(vModes[i] == VK_PRESENT_MODE_MAILBOX_KHR) mPresentMode = VK_PRESENT_MODE_MAILBOX_KHR;
				if(vModes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR && mPresentMode != VK_PRESENT_MODE_MAILBOX_KHR)
					mPresentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
			}
		}

		unsigned int lImageCount = caps.minImageCount + 1;
		if(caps.maxImageCount > 0 && lImageCount > caps.maxImageCount) lImageCount = caps.maxImageCount;

		////////////////////////////
		// Create
		VkSwapchainCreateInfoKHR createInfo = {};
		createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
		createInfo.surface = mSurface;
		createInfo.minImageCount = lImageCount;
		createInfo.imageFormat = mFormat;
		createInfo.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
		createInfo.imageExtent = extent;
		createInfo.imageArrayLayers = 1;
		createInfo.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
		createInfo.preTransform = caps.currentTransform;
		createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
		createInfo.presentMode = mPresentMode;
		createInfo.clipped = VK_TRUE;
		createInfo.oldSwapchain = aOldSwapChain;

		if((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)==0)
			createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;

		VkResult result = vkCreateSwapchainKHR(mpDevice->GetDevice(), &createInfo, NULL, &mSwapChain);
		if(result != VK_SUCCESS)
		{
			Error("Could not create Vulkan swap chain (error %d)\n", result);
			mSwapChain = VK_NULL_HANDLE;
			return false;
		}

		////////////////////////////
		// Images
		unsigned int lCount=0;
		vkGetSwapchainImagesKHR(mpDevice->GetDevice(), mSwapChain, &lCount, NULL);
		mvImages.resize(lCount);
		vkGetSwapchainImagesKHR(mpDevice->GetDevice(), mSwapChain, &lCount, mvImages.data());
		mvLayouts.assign(lCount, VK_IMAGE_LAYOUT_UNDEFINED);

		VkSemaphoreCreateInfo semaphoreInfo = {};
		semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
		mvPresentSemaphores.resize(lCount);
		for(unsigned int i=0; i<lCount; ++i)
		{
			vkCreateSemaphore(mpDevice->GetDevice(), &semaphoreInfo, NULL, &mvPresentSemaphores[i]);
		}
		mlImageIndex = 0;

		Log(" Vulkan swap chain: %dx%d, %d images, %s\n", mlWidth, mlHeight, lCount,
			mPresentMode == VK_PRESENT_MODE_FIFO_KHR ? "vsync" : mPresentMode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "immediate");

		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanSwapChain::DestroyImageData()
	{
		for(size_t i=0; i<mvPresentSemaphores.size(); ++i)
		{
			vkDestroySemaphore(mpDevice->GetDevice(), mvPresentSemaphores[i], NULL);
		}
		mvPresentSemaphores.clear();
		mvImages.clear();
		mvLayouts.clear();
	}

	//-----------------------------------------------------------------------

}

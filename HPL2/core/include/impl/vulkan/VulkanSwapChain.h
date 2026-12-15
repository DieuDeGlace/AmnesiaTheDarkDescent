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

#ifndef HPL_VULKAN_SWAP_CHAIN_H
#define HPL_VULKAN_SWAP_CHAIN_H

#include <vulkan/vulkan.h>
#include <vector>

namespace hpl {

	//-----------------------------------------

	class cVulkanDevice;

	//-----------------------------------------

	/**
	 * The window's swap chain. The renderer draws into its own back buffer and copies it here at the end of the frame,
	 * so the swap chain images are only ever copy targets.
	 */
	class cVulkanSwapChain
	{
	public:
		cVulkanSwapChain();
		~cVulkanSwapChain();

		/**
		 * Creates a surface for a native window (a HWND on Windows).
		 */
		static VkSurfaceKHR CreateSurface(VkInstance aInstance, void *apNativeWindow);
		/**
		 * Instance extensions needed to create a surface.
		 */
		static void GetInstanceExtensions(std::vector<const char*>& avExtensions);

		bool Create(cVulkanDevice *apDevice, VkSurfaceKHR aSurface, int alWidth, int alHeight, bool abVSync);
		bool Recreate(int alWidth, int alHeight, bool abVSync);
		void Destroy();

		/**
		 * Gets the next image. aSignal is signaled once it can be written.
		 * \return false if the swap chain is out of date and was recreated (skip presenting this frame) or the window is minimized.
		 */
		bool Acquire(VkSemaphore aSignal);
		/**
		 * Presents the acquired image once GetPresentSemaphore() is signaled.
		 */
		void Present();

		VkImage GetImage(){ return mvImages[mlImageIndex];}
		VkSemaphore GetPresentSemaphore(){ return mvPresentSemaphores[mlImageIndex];}
		VkFormat GetFormat(){ return mFormat;}
		int GetWidth(){ return mlWidth;}
		int GetHeight(){ return mlHeight;}
		int GetImageCount(){ return (int)mvImages.size();}
		VkPresentModeKHR GetPresentMode(){ return mPresentMode;}

		/**
		 * Layout the current image was last left in, so the copy knows what to transition from.
		 */
		VkImageLayout GetImageLayout(){ return mvLayouts[mlImageIndex];}
		void SetImageLayout(VkImageLayout aLayout){ mvLayouts[mlImageIndex] = aLayout;}

	private:
		bool CreateSwapChain(VkSwapchainKHR aOldSwapChain);
		void DestroyImageData();

		cVulkanDevice *mpDevice;
		VkSurfaceKHR mSurface;
		VkSwapchainKHR mSwapChain;
		VkFormat mFormat;
		VkPresentModeKHR mPresentMode;
		int mlWidth;
		int mlHeight;
		bool mbVSync;
		bool mbNeedsRecreate;

		std::vector<VkImage> mvImages;
		std::vector<VkImageLayout> mvLayouts;
		std::vector<VkSemaphore> mvPresentSemaphores;	//One per image, presenting may still use it after the frame fence
		unsigned int mlImageIndex;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_SWAP_CHAIN_H

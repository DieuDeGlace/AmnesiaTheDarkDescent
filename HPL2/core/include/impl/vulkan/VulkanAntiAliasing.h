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

#ifndef HPL_VULKAN_ANTI_ALIASING_H
#define HPL_VULKAN_ANTI_ALIASING_H

#include "graphics/AntiAliasing.h"
#include "impl/vulkan/VulkanCompute.h"

namespace hpl {

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	/**
	 * Conservative Morphological Anti-Aliasing 2 by Intel, in compute. Only pixels at edges are changed.
	 */
	class cVulkanAntiAliasing : public iAntiAliasing
	{
	public:
		cVulkanAntiAliasing();
		~cVulkanAntiAliasing();

		bool Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice);
		void Destroy();

		void Render(const cVector2l& avSize, iTexture *apColor);

	private:
		bool CreatePass(cVulkanCompute& aPass, const tString& asName, const char *asSource);
		bool SetupBuffers(VkCommandBuffer aCmd, const cVector2l& avSize);
		void DestroyBuffers();

		cLowLevelGraphicsVulkan *mpGfx;
		cVulkanDevice *mpDevice;
		bool mbFormatWarned;
		bool mbNoMemory;

		cVulkanCompute mEdgePass;
		cVulkanCompute mGroupNumPass;
		cVulkanCompute mShapePass;
		cVulkanCompute mApplyPass;

		//Large enough for all sizes used so far
		cVector2l mvBufferSize;
		cVulkanComputeImage mEdgeImage;		//Two pixels in each, 4 bits per pixel
		cVulkanComputeImage mFirstItemImage;	//One for each 2x2 pixels
		VkBuffer mBuffer;						//Has all the lists, starts with the counters
		void *mpBufferAlloc;
		VkDeviceSize mvListOffset[3];
		VkDeviceSize mvListSize[3];
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_ANTI_ALIASING_H

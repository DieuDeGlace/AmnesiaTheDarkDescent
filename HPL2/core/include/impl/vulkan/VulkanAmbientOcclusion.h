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

#ifndef HPL_VULKAN_AMBIENT_OCCLUSION_H
#define HPL_VULKAN_AMBIENT_OCCLUSION_H

#include "graphics/AmbientOcclusion.h"
#include "impl/vulkan/VulkanCompute.h"

namespace hpl {

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	/**
	 * SSAO with the same look as the original, in compute. The depth is only unpacked once, few samples are needed since
	 * the pixels in each 4x4 block share theirs, and the filters use depth and normal to keep it sharp at edges.
	 */
	class cVulkanAmbientOcclusion : public iAmbientOcclusion
	{
	public:
		cVulkanAmbientOcclusion();
		~cVulkanAmbientOcclusion();

		bool Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice);
		void Destroy();

		void Render(const cAmbientOcclusionSettings& aSettings, const cMatrixf& a_mtxProjection, float afFarPlane,
					const cVector2l& avSize, iTexture *apColor, iTexture *apNormal, iTexture *apDepth);

	private:
		bool CreatePass(cVulkanCompute& aPass, const char *asName, const char *asSource, const int *apBindings, int alBindingNum);
		/**
		 * The images only grow, since reflections are rendered in another size than the screen.
		 */
		bool CreateImages(VkCommandBuffer aCmd, const cVector2l& avSize);

		cLowLevelGraphicsVulkan *mpGfx;
		cVulkanDevice *mpDevice;
		bool mbFormatWarned;

		cVulkanCompute mDepthPass;
		cVulkanCompute mOcclusionPass;
		cVulkanCompute mFilterPass;
		cVulkanCompute mApplyPass;

		cVulkanComputeImage mDepthImage;
		cVulkanComputeImage mOcclusionImage;
		cVulkanComputeImage mFilteredImage;
		cVector2l mvImageSize;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_AMBIENT_OCCLUSION_H

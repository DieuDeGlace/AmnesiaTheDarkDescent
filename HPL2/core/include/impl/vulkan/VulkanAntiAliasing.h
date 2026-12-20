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
	 * After that edges are mixed with the last frame, so that they do not crawl when the camera moves. There are no motion
	 * vectors, so it is only done for things that do not move by themselves.
	 */
	class cVulkanAntiAliasing : public iAntiAliasing
	{
	public:
		cVulkanAntiAliasing();
		~cVulkanAntiAliasing();

		bool Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice);
		void Destroy();

		void SetTemporalActive(bool abX){ mbTemporalActive = abX;}
		bool IsTemporalActive(){ return mbTemporalActive;}

		void Render(const cVector2l& avSize, iTexture *apColor, const cAntiAliasingCamera *apCamera=NULL);

	private:
		bool CreatePass(cVulkanCompute& aPass, const tString& asName, const char *asSource);
		void RenderSpatial(VkCommandBuffer aCmd, const cVector2l& avSize, VkImageView aColorView, bool abMarkLines);
		void RenderTemporal(VkCommandBuffer aCmd, const cVector2l& avSize, VkImageView aColorView, const cAntiAliasingCamera& aCamera);
		bool CreateTemporalPasses();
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

		////////////////////////////
		// Last frame
		cVulkanCompute mTemporalPass;
		cVulkanCompute mTemporalCopyPass;
		VkSampler mHistorySampler;
		cVulkanComputeImage mvHistoryImage[2];	//Color and distance
		cVector2l mvHistorySize;
		int mlHistoryIdx;						//The one with the last frame
		bool mbHistoryUsed;
		unsigned int mlHistoryFrame;
		cMatrixf m_mtxHistoryView;
		cMatrixf m_mtxHistoryProjection;
		bool mbTemporalActive;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_ANTI_ALIASING_H

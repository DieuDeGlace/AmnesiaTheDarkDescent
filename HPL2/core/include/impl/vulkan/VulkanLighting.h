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

#ifndef HPL_VULKAN_LIGHTING_H
#define HPL_VULKAN_LIGHTING_H

#include <vulkan/vulkan.h>

#include "graphics/Lighting.h"
#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanBvh.h"
#include "impl/vulkan/VulkanRayTracing.h"

namespace hpl {

	//-----------------------------------------

	class cVulkanDevice;

	//-----------------------------------------

	/**
	 * Vulkan implementation of the engine lighting layer. M1 stores the per-frame light packets,
	 * camera frame data and G-buffer references; the GI/ray tracing passes attach to RenderFrame.
	 */
	class cVulkanLighting : public iLighting
	{
	public:
		cVulkanLighting();
		~cVulkanLighting();

		bool Init(cVulkanDevice *apDevice);
		void Destroy();

		/////////////// iLighting ///////////////

		bool IsAvailable() override;
		void BeginFrame() override;
		void AddLight(const cLightingLight &aLight) override;
		void SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleCount) override;
		void SetGBuffer(	const cLightingFrame &aFrame,
							const iTexture *apGBufferTextures[4],
							iFrameBuffer *apGBufferFrameBuffer,
							iFrameBuffer *apAccumBuffer) override;
		void RenderFrame() override;

		/////////////// For tests and upcoming passes ///////////////

		static const int klMaxLights = 1024;

		int GetLightCount(){ return mlLightCount; }
		int GetFrameIndex(){ return mlFrameIndex; }
		bool HasGBuffer(){ return mbHasGBuffer; }
		bool WasRendered(){ return mbFrameRendered; }

		VkBuffer GetLightBuffer(){ return mbInitialized ? mvLightBuffer[mlFrameIndex] : VK_NULL_HANDLE; }
		VkBuffer GetFrameBuffer(){ return mbInitialized ? mvFrameBuffer[mlFrameIndex] : VK_NULL_HANDLE; }
		const cLightingLight* GetLightData(){ return (mbInitialized && mvpLightData[mlFrameIndex]) ? mvpLightData[mlFrameIndex] : NULL; }
		const void* GetFrameData(){ return (mbInitialized && mvpFrameData[mlFrameIndex]) ? mvpFrameData[mlFrameIndex] : NULL; }
		const iTexture* GetGBufferTexture(int alIdx){ return (alIdx>=0 && alIdx<4) ? mpGBufferTextures[alIdx] : NULL; }

		int GetStaticTriangleCount(){ return mStaticBvh.GetTriangleCount(); }
		const cVulkanBvh& GetStaticBvh(){ return mStaticBvh; }
		VkBuffer GetStaticNodeBuffer(){ return mVNodeBuffer; }
		VkBuffer GetStaticTriangleBuffer(){ return mVTriangleBuffer; }
		VkAccelerationStructureKHR GetAccelHandle(){ return mAccelStructure.GetHandle(); }

	private:
		cVulkanDevice *mpDevice;

		VkBuffer mvLightBuffer[kVulkanMaxFramesInFlight];
		void *mvpLightAlloc[kVulkanMaxFramesInFlight];
		cLightingLight *mvpLightData[kVulkanMaxFramesInFlight];

		VkBuffer mvFrameBuffer[kVulkanMaxFramesInFlight];
		void *mvpFrameAlloc[kVulkanMaxFramesInFlight];
		unsigned char *mvpFrameData[kVulkanMaxFramesInFlight];

		cVulkanBvh mStaticBvh;
		VkBuffer mVNodeBuffer;
		void *mpVNodeAlloc;
		VkBuffer mVTriangleBuffer;
		void *mpVTriangleAlloc;
		cVulkanAccelStructure mAccelStructure;

		int mlFrameIndex;
		int mlLightCount;
		bool mbInitialized;
		bool mbHasGBuffer;
		bool mbFrameRendered;

		const iTexture *mpGBufferTextures[4];
		iFrameBuffer *mpGBufferFrameBuffer;
		iFrameBuffer *mpAccumBuffer;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_LIGHTING_H

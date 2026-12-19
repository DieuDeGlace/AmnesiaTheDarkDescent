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
#include "impl/vulkan/VulkanCompute.h"

namespace hpl {

	//-----------------------------------------

	class cVulkanDevice;
	class cLowLevelGraphicsVulkan;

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

		/**
		 * Creates the GI compute pipelines (shader compiler on the low level graphics). Optional:
		 * without it RenderFrame stays a no-op.
		 */
		bool InitCompute(cLowLevelGraphicsVulkan *apGfx);
		void Destroy();

		/////////////// iLighting ///////////////

		bool IsAvailable() override;
		bool SupportsRayTracedPointLights() override;
		void SetPointFalloffTexture(iTexture *apTexture) override;
		void BeginFrame() override;
		void AddLight(const cLightingLight &aLight) override;
		void SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleCount) override;
		void SetDynamicGeometry(const cLightingTriangle *apTriangles, int alTriangleCount) override;
		void SetGBuffer(	const cLightingFrame &aFrame,
							const iTexture *apGBufferTextures[4],
							iFrameBuffer *apGBufferFrameBuffer,
							iFrameBuffer *apAccumBuffer) override;
		void RenderFrame() override;

		/////////////// For tests and upcoming passes ///////////////

		static const int klMaxLights = 1024;

		//World-space irradiance probe grid (SH L1), centered on the camera cell.
		//These are the maximum grid dimensions (quality preset "high"); the active preset
		//dims are smaller and passed to the shaders through the push constants.
		static const int klProbeGridX = 16;
		static const int klProbeGridY = 10;
		static const int klProbeGridZ = 16;
		static const int klProbeCount = klProbeGridX * klProbeGridY * klProbeGridZ;
		static const float kfProbeSpacing;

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
		VkBuffer GetProbeBuffer(){ return mVProbeBuffer; }
		bool IsGiReady(){ return mbComputeReady; }

		int GetDynamicTriangleCount(){ return mlDynamicTriangleCount; }
		VkBuffer GetDynamicNodeBuffer(){ return mVNodeBufferDyn; }
		VkBuffer GetDynamicTriangleBuffer(){ return mVTriangleBufferDyn; }

	private:
		bool EnsureGiTargets(int alWidth, int alHeight);
		bool EnsureShadowMaskTargets(int alWidth, int alHeight);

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
		VkDeviceSize mlNodeBytes;
		VkDeviceSize mlTriangleBytes;
		cVulkanAccelStructure mAccelStructure;

		cVulkanBvh mDynamicBvh;
		VkBuffer mVNodeBufferDyn;
		void *mpVNodeAllocDyn;
		void *mpVNodeDataDyn;
		VkBuffer mVTriangleBufferDyn;
		void *mpVTriangleAllocDyn;
		void *mpVTriangleDataDyn;
		VkDeviceSize mlNodeBytesDyn;
		VkDeviceSize mlTriangleBytesDyn;
		VkDeviceSize mlNodeCapacityDyn;
		VkDeviceSize mlTriangleCapacityDyn;
		int mlDynamicTriangleCount;
		int mlPrevDynamicTriCount;
		bool mbHardwareDynamicOk;
		bool mbDynamicWarned;

		cLowLevelGraphicsVulkan *mpGfx;
		cVulkanCompute mProbeSoftware;
		cVulkanCompute mProbeHardware;
		cVulkanCompute mGather;
		cVulkanCompute mUpsample;
		cVulkanCompute mDirectShadows;
		cVulkanCompute mPointShadowMaskSw;
		cVulkanCompute mDirectShadowsSw;
		const iTexture *mpFalloffTexture;
		bool mbDirectShadowEnabled;
		bool mbDirectShadowHardware;
		bool mbDirectShadowSoftware;
		int mlShadowMaskScale;
		int mlShadowMaskWidth;
		int mlShadowMaskHeight;
		VkImage mShadowMaskImage;
		void *mpShadowMaskAlloc;
		VkImageView mShadowMaskView;
		bool mbHasExtraGBuffer;
		bool mbComputeReady;
		bool mbHardwareProbeReady;
		bool mbGiFormatWarned;
		VkBuffer mVProbeBuffer;
		void *mpProbeAlloc;

		//Probe field as four hardware-filtered 3D textures (SH L1 coefficients, RGBA16F)
		VkImage mvProbeImage[4];
		void *mvpProbeImageAlloc[4];
		VkImageView mvProbeImageView[4];
		VkSampler mProbeSampler;

		//Low resolution indirect buffer: RGB indirect, A normalized linear depth
		VkImage mGiImage;
		void *mpGiImageAlloc;
		VkImageView mGiImageView;
		int mlGiWidth;
		int mlGiHeight;
		int mlGatherScale;

		//GI quality preset: grid dims, rays per probe and probe update amortization
		int mlProbeDimX;
		int mlProbeDimY;
		int mlProbeDimZ;
		int mlProbeRays;
		int mlProbeUpdateStride;
		int mlProbeUpdateOffset;
		int mlPrevBaseCell[3];
		bool mbHasPrevBaseCell;
		bool mbForceFullProbeUpdate;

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

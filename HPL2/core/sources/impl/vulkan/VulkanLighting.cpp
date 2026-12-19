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

#include "impl/vulkan/VulkanLighting.h"

#include "impl/vulkan/LowLevelGraphicsVulkan.h"
#include "impl/vulkan/VulkanTexture.h"
#include "impl/vulkan/VulkanLightingShaders.h"

#include "graphics/Texture.h"
#include "graphics/FrameBuffer.h"
#include "system/LowLevelSystem.h"

#include <vma/vk_mem_alloc.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace hpl {

	const float cVulkanLighting::kfProbeSpacing = 1.5f;

	//-----------------------------------------------------------------------

	static bool CreateLightingImage(cVulkanDevice *apDevice, VkImage *apImage, void **appAlloc, VkImageView *apView,
									int alWidth, int alHeight, int alDepth, VkFormat aFormat)
	{
		VkImageCreateInfo imageInfo = {};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = (alDepth > 1) ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
		imageInfo.format = aFormat;
		imageInfo.extent.width = (unsigned int)alWidth;
		imageInfo.extent.height = (unsigned int)alHeight;
		imageInfo.extent.depth = (unsigned int)(alDepth > 1 ? alDepth : 1);
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VmaAllocationCreateInfo allocInfo = {};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		VmaAllocation allocation = NULL;
		if(vmaCreateImage(apDevice->GetAllocator(), &imageInfo, &allocInfo, apImage, &allocation, NULL) != VK_SUCCESS)
			return false;
		*appAlloc = allocation;

		VkImageViewCreateInfo viewInfo = {};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = *apImage;
		viewInfo.viewType = (alDepth > 1) ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = aFormat;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.layerCount = 1;
		if(vkCreateImageView(apDevice->GetDevice(), &viewInfo, NULL, apView) != VK_SUCCESS)
			return false;

		VkCommandBuffer cmd = apDevice->BeginSingleTimeCommands();
		cVulkanDevice::TransitionImage(cmd, *apImage, VK_IMAGE_ASPECT_COLOR_BIT,
										VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
										VK_PIPELINE_STAGE_2_NONE, 0,
										VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
										VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
		apDevice->EndSingleTimeCommands(cmd);
		return true;
	}

	static void DestroyLightingImage(cVulkanDevice *apDevice, VkImage &aImage, void *&apAlloc, VkImageView &aView)
	{
		if(apDevice)
		{
			if(aView) vkDestroyImageView(apDevice->GetDevice(), aView, NULL);
			if(aImage) vmaDestroyImage(apDevice->GetAllocator(), aImage, (VmaAllocation)apAlloc);
		}
		aView = VK_NULL_HANDLE;
		aImage = VK_NULL_HANDLE;
		apAlloc = NULL;
	}

	//////////////////////////////////////////////////////////////////////////
	// GPU LAYOUTS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	class cLightingGpuFrame
	{
	public:
		float mvView[16];
		float mvProjection[16];
		float mfNearPlane;
		float mfFarPlane;
		int mlScreenWidth;
		int mlScreenHeight;
		int mlLightCount;
		int mlPadding[3];
		float mvInvView[16];
		float mvCameraPos[4];
	};

	//One irradiance probe: SH L1 coefficients, 64 bytes.
	class cLightingProbe
	{
	public:
		float mvC0[4];
		float mvC1X[4];
		float mvC1Y[4];
		float mvC1Z[4];
	};

	//Push constants shared by the probe update and gather shaders.
	class cLightingGiPush
	{
	public:
		int mvBaseCell[4];			//grid base cell (xyz)
		float mfSpacing;			//probe spacing
		float mfDimX;
		float mfDimY;
		float mfDimZ;
		float mfRayCount;			//rays per probe
		float mfUpdateStride;		//probe update amortization: update probes where index % stride == offset
		float mfUpdateOffset;
		float mfGiIntensity;		//indirect intensity multiplier (gather)
		int mvCounts[4];			//x: dynamic triangle count (0 = no dynamic geometry), y: gather scale
	};

	//Push constants of the full resolution bilateral upsample.
	class cLightingUpsamplePush
	{
	public:
		int mvDims[4];				//full width, full height, low width, low height
		int mlScale;
	};

	//Push constants of the point light direct shadow passes (hardware and software).
	class cLightingPointShadowPush
	{
	public:
		int mlDynTriCount;			//dynamic geometry triangle count (0 = no dynamic geometry)
		int mlMaskScale;			//software mask resolution divisor
		int mlWidth;				//full width
		int mlHeight;				//full height
		int mlUseExtra;				//1 = specular in GB3, 0 = specular packed in normal/depth alpha
		int mlPadding[3];
	};

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanLighting::cVulkanLighting()
		: mpDevice(NULL),
		  mlNodeBytes(0),
		  mlTriangleBytes(0),
		  mlNodeBytesDyn(0),
		  mlTriangleBytesDyn(0),
		  mlNodeCapacityDyn(0),
		  mlTriangleCapacityDyn(0),
		  mProbeSampler(VK_NULL_HANDLE),
		  mGiImage(VK_NULL_HANDLE),
		  mpGiImageAlloc(NULL),
		  mGiImageView(VK_NULL_HANDLE),
		  mlGiWidth(0),
		  mlGiHeight(0),
		  mlGatherScale(2),
		  mlDynamicTriangleCount(0),
		  mlPrevDynamicTriCount(0),
		  mbHardwareDynamicOk(true),
		  mbDynamicWarned(false),
		  mpFalloffTexture(NULL),
		  mbDirectShadowEnabled(false),
		  mbDirectShadowHardware(false),
		  mbDirectShadowSoftware(false),
		  mlShadowMaskScale(2),
		  mlShadowMaskWidth(0),
		  mlShadowMaskHeight(0),
		  mbHasExtraGBuffer(false),
		  mpGfx(NULL),
		  mbComputeReady(false),
		  mbHardwareProbeReady(false),
		  mbGiFormatWarned(false),
		  mlProbeDimX(12),
		  mlProbeDimY(8),
		  mlProbeDimZ(12),
		  mlProbeRays(8),
		  mlProbeUpdateStride(4),
		  mlProbeUpdateOffset(0),
		  mbHasPrevBaseCell(false),
		  mbForceFullProbeUpdate(true),
		  mlLightCount(0),
		  mbInitialized(false),
		  mbHasGBuffer(false),
		  mbFrameRendered(false),
		  mpGBufferFrameBuffer(NULL),
		  mpAccumBuffer(NULL)
	{
		mVNodeBuffer = VK_NULL_HANDLE;
		mpVNodeAlloc = NULL;
		mVTriangleBuffer = VK_NULL_HANDLE;
		mpVTriangleAlloc = NULL;
		mVProbeBuffer = VK_NULL_HANDLE;
		mpProbeAlloc = NULL;
		mShadowMaskImage = VK_NULL_HANDLE;
		mpShadowMaskAlloc = NULL;
		mShadowMaskView = VK_NULL_HANDLE;
		for(int i=0; i<4; ++i)
		{
			mvProbeImage[i] = VK_NULL_HANDLE;
			mvpProbeImageAlloc[i] = NULL;
			mvProbeImageView[i] = VK_NULL_HANDLE;
		}
		mVNodeBufferDyn = VK_NULL_HANDLE;
		mpVNodeAllocDyn = NULL;
		mpVNodeDataDyn = NULL;
		mVTriangleBufferDyn = VK_NULL_HANDLE;
		mpVTriangleAllocDyn = NULL;
		mpVTriangleDataDyn = NULL;
		mlPrevBaseCell[0] = 0;
		mlPrevBaseCell[1] = 0;
		mlPrevBaseCell[2] = 0;
		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			mvLightBuffer[i] = VK_NULL_HANDLE;
			mvpLightAlloc[i] = NULL;
			mvpLightData[i] = NULL;
			mvFrameBuffer[i] = VK_NULL_HANDLE;
			mvpFrameAlloc[i] = NULL;
			mvpFrameData[i] = NULL;
		}
		for(int i=0; i<4; ++i) mpGBufferTextures[i] = NULL;
	}

	cVulkanLighting::~cVulkanLighting()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanLighting::Init(cVulkanDevice *apDevice)
	{
		Destroy();
		if(apDevice==NULL) return false;

		mpDevice = apDevice;
		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			if(mpDevice->CreateMappedBuffer(	sizeof(cLightingLight) * klMaxLights, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false,
												&mvLightBuffer[i], &mvpLightAlloc[i], (void**)&mvpLightData[i])==false)
			{
				Destroy();
				return false;
			}
			if(mpDevice->CreateMappedBuffer(	sizeof(cLightingGpuFrame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false,
												&mvFrameBuffer[i], &mvpFrameAlloc[i], (void**)&mvpFrameData[i])==false)
			{
				Destroy();
				return false;
			}
		}

		if(mpDevice->CreateDeviceBuffer(sizeof(cLightingProbe) * klProbeCount, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
										&mVProbeBuffer, &mpProbeAlloc)==false)
		{
			Destroy();
			return false;
		}

		mbInitialized = true;
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::InitCompute(cLowLevelGraphicsVulkan *apGfx)
	{
		if(mbComputeReady) return true;
		if(apGfx==NULL || mpDevice==NULL) return false;
		mpGfx = apGfx;
		cVulkanShaderCompiler *pCompiler = apGfx->GetShaderCompiler();
		if(pCompiler==NULL) return false;

		////////////////////////////////
		// Quality preset via HPL_LIGHTING_QUALITY=low|medium|high (default medium).
		// mlGatherScale is the gather resolution divisor: low-res GI is 1/scale of the screen.
		const char *pQuality = getenv("HPL_LIGHTING_QUALITY");
		int lQuality = 1;
		if(pQuality)
		{
			if(strcmp(pQuality,"low")==0 || strcmp(pQuality,"0")==0) lQuality = 0;
			else if(strcmp(pQuality,"high")==0 || strcmp(pQuality,"2")==0) lQuality = 2;
		}
		if(lQuality==0)
		{
			mlProbeDimX = 10; mlProbeDimY = 6; mlProbeDimZ = 10;
			mlProbeRays = 4;
			mlProbeUpdateStride = 8;
			mlGatherScale = 4;
		}
		else if(lQuality==2)
		{
			mlProbeDimX = 16; mlProbeDimY = 10; mlProbeDimZ = 16;
			mlProbeRays = 16;
			mlProbeUpdateStride = 2;
			mlGatherScale = 1;
		}
		else
		{
			mlProbeDimX = 12; mlProbeDimY = 8; mlProbeDimZ = 12;
			mlProbeRays = 8;
			mlProbeUpdateStride = 4;
			mlGatherScale = 2;
		}
		mlProbeUpdateOffset = 0;
		mbHasPrevBaseCell = false;
		mbForceFullProbeUpdate = true;

		//Software point shadow mask resolution: quarter res on low, half res otherwise.
		//Can be overridden with HPL_POINT_SHADOW_SCALE=1..8 (1 = full resolution rays).
		mlShadowMaskScale = (lQuality==0) ? 4 : 2;
		const char *pShadowScale = getenv("HPL_POINT_SHADOW_SCALE");
		if(pShadowScale)
		{
			int lScaleOverride = atoi(pShadowScale);
			if(lScaleOverride >= 1 && lScaleOverride <= 8) mlShadowMaskScale = lScaleOverride;
		}

		//Point light shadow mode via HPL_POINT_SHADOWS=auto|hw|sw|off (default auto:
		//hardware ray query when available, software BVH traversal otherwise).
		int lPointShadowMode = 0;	//0 auto, 1 hardware, 2 software, 3 off
		const char *pPointShadows = getenv("HPL_POINT_SHADOWS");
		if(pPointShadows)
		{
			if(strcmp(pPointShadows,"off")==0 || strcmp(pPointShadows,"0")==0) lPointShadowMode = 3;
			else if(strcmp(pPointShadows,"sw")==0 || strcmp(pPointShadows,"software")==0) lPointShadowMode = 2;
			else if(strcmp(pPointShadows,"hw")==0 || strcmp(pPointShadows,"hardware")==0) lPointShadowMode = 1;
		}

		////////////////////////////////
		// Probe field as four RGBA16F 3D textures + linear sampler (hardware trilinear probe filtering)
		for(int i=0; i<4; ++i)
		{
			if(CreateLightingImage(	mpDevice, &mvProbeImage[i], &mvpProbeImageAlloc[i], &mvProbeImageView[i],
									mlProbeDimX, mlProbeDimY, mlProbeDimZ, VK_FORMAT_R16G16B16A16_SFLOAT)==false)
			{
				Error("Could not create the lighting probe 3D textures\n");
				Destroy();
				return false;
			}
		}
		{
			VkSamplerCreateInfo samplerInfo = {};
			samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
			samplerInfo.magFilter = VK_FILTER_LINEAR;
			samplerInfo.minFilter = VK_FILTER_LINEAR;
			samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
			samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			samplerInfo.maxLod = 0.0f;
			if(vkCreateSampler(mpDevice->GetDevice(), &samplerInfo, NULL, &mProbeSampler) != VK_SUCCESS)
			{
				Error("Could not create the lighting probe sampler\n");
				Destroy();
				return false;
			}
		}

		///////////////
		// Probe update (software BVH): lights, frame, static nodes, static tris, dynamic nodes,
		// dynamic tris, probes, probe textures c0/c1x/c1y/c1z
		cVulkanComputeBinding softwareBindings[11] = {
			cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(9, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(10, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
		};
		if(mProbeSoftware.Create(mpDevice, pCompiler, gpLightingProbeSoftware, "LightingProbeSoftware", softwareBindings, 11, sizeof(cLightingGiPush))==false)
		{
			Error("Could not create the lighting GI probe compute pipeline\n");
			Destroy();
			return false;
		}

		///////////////
		// Low resolution screen gather: frame, 4 probe sampler3D, diffuse/normal/depth storage
		// images, low-res indirect output image
		cVulkanComputeBinding gatherBindings[9] = {
			cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
			cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
			cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
			cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
			cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
		};
		if(mGather.Create(mpDevice, pCompiler, gpLightingGather, "LightingGather", gatherBindings, 9, sizeof(cLightingGiPush))==false)
		{
			Error("Could not create the lighting GI gather compute pipeline\n");
			Destroy();
			return false;
		}

		///////////////
		// Full resolution bilateral upsample: low-res GI, depth, accumulation
		cVulkanComputeBinding upsampleBindings[3] = {
			cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
		};
		if(mUpsample.Create(mpDevice, pCompiler, gpLightingUpsample, "LightingUpsample", upsampleBindings, 3, sizeof(cLightingUpsamplePush))==false)
		{
			Error("Could not create the lighting GI upsample compute pipeline\n");
			Destroy();
			return false;
		}

		///////////////
		// Point light direct shadows. Hardware ray query path when supported (unless forced to
		// software); software BVH mask + shade fallback for GPUs without ray query (or forced).
		if(lPointShadowMode!=3 && lPointShadowMode!=2 && mpDevice->GetRayQuerySupported())
		{
			cVulkanComputeBinding directBindings[9] = {
				cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
				cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
				cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
				cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
				cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
				cVulkanComputeBinding(7, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
				cVulkanComputeBinding(8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
			};
			if(mDirectShadows.Create(mpDevice, pCompiler, gpLightingDirectPointShadows, "LightingDirectPointShadows", directBindings, 9, sizeof(cLightingPointShadowPush)))
				mbDirectShadowHardware = true;
			else
				Warning("Could not create the hardware point light shadow pipeline\n");
		}
		if(lPointShadowMode!=3 && lPointShadowMode!=1)
		{
			cVulkanComputeBinding maskBindings[9] = {
				cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),	//frame
				cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),	//lights
				cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),	//static nodes
				cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),	//static triangles
				cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),	//dynamic nodes
				cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),	//dynamic triangles
				cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),		//normal
				cVulkanComputeBinding(7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),		//depth
				cVulkanComputeBinding(8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)		//shadow mask
			};
			cVulkanComputeBinding swDirectBindings[9] = {
				cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),	//frame
				cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),	//lights
				cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),		//diffuse
				cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),		//normal
				cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),		//depth
				cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),		//specular or dummy
				cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),		//accumulation
				cVulkanComputeBinding(7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER), //falloff LUT
				cVulkanComputeBinding(8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)		//shadow mask
			};
			bool bMaskOk = mPointShadowMaskSw.Create(mpDevice, pCompiler, gpLightingPointShadowMaskSoftware, "LightingPointShadowMaskSoftware", maskBindings, 9, sizeof(cLightingPointShadowPush));
			bool bDirectOk = mDirectShadowsSw.Create(mpDevice, pCompiler, gpLightingDirectPointShadowsSoftware, "LightingDirectPointShadowsSoftware", swDirectBindings, 9, sizeof(cLightingPointShadowPush));
			if(bMaskOk && bDirectOk)
			{
				mbDirectShadowSoftware = true;
			}
			else
			{
				mPointShadowMaskSw.Destroy();
				mDirectShadowsSw.Destroy();
				Warning("Could not create the software point light shadow pipelines\n");
			}
		}
		mbDirectShadowEnabled = mbDirectShadowHardware || mbDirectShadowSoftware;

		///////////////
		// Probe update (hardware ray query), optional. The acceleration structure comes with the static geometry.
		// Bindings: lights, frame, static tris, acceleration structure, dynamic tris, probes, probe textures
		if(mpDevice->GetRayQuerySupported())
		{
			cVulkanComputeBinding hardwareBindings[10] = {
				cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
				cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
				cVulkanComputeBinding(7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
				cVulkanComputeBinding(8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
				cVulkanComputeBinding(9, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
			};
			if(mProbeHardware.Create(mpDevice, pCompiler, gpLightingProbeHardware, "LightingProbeHardware", hardwareBindings, 10, sizeof(cLightingGiPush)))
				mbHardwareProbeReady = true;
			else
				Warning("Could not create the hardware ray query probe pipeline, using software traversal\n");
		}

		mbComputeReady = true;
		const char *pPointShadowLog = "";
		if(mbDirectShadowHardware) pPointShadowLog = ", point light ray shadows (hardware)";
		else if(mbDirectShadowSoftware) pPointShadowLog = ", point light ray shadows (software)";
		else if(lPointShadowMode==3) pPointShadowLog = ", point light ray shadows off";
		Log(" Lighting GI compute ready: software probe + gather%s (grid %dx%dx%d, %d rays, update 1/%d, gather 1/%d)%s\n",
			mbHardwareProbeReady ? ", hardware ray query probe" : "",
			mlProbeDimX, mlProbeDimY, mlProbeDimZ, mlProbeRays, mlProbeUpdateStride, mlGatherScale, pPointShadowLog);
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::Destroy()
	{
		mProbeSoftware.Destroy();
		mProbeHardware.Destroy();
		mGather.Destroy();
		mUpsample.Destroy();
		mDirectShadows.Destroy();
		mPointShadowMaskSw.Destroy();
		mDirectShadowsSw.Destroy();
		mbComputeReady = false;
		mbHardwareProbeReady = false;
		mbDirectShadowEnabled = false;
		mbDirectShadowHardware = false;
		mbDirectShadowSoftware = false;
		mpFalloffTexture = NULL;
		mbHasExtraGBuffer = false;
		mpGfx = NULL;
		mAccelStructure.Destroy();
		if(mpDevice)
		{
			for(int i=0; i<4; ++i)
				DestroyLightingImage(mpDevice, mvProbeImage[i], mvpProbeImageAlloc[i], mvProbeImageView[i]);
			if(mProbeSampler) vkDestroySampler(mpDevice->GetDevice(), mProbeSampler, NULL);
			mProbeSampler = VK_NULL_HANDLE;
			DestroyLightingImage(mpDevice, mGiImage, mpGiImageAlloc, mGiImageView);
			mlGiWidth = 0;
			mlGiHeight = 0;
			DestroyLightingImage(mpDevice, mShadowMaskImage, mpShadowMaskAlloc, mShadowMaskView);
			mlShadowMaskWidth = 0;
			mlShadowMaskHeight = 0;

			if(mVNodeBuffer) mpDevice->DestroyBuffer(mVNodeBuffer, mpVNodeAlloc);
			if(mVTriangleBuffer) mpDevice->DestroyBuffer(mVTriangleBuffer, mpVTriangleAlloc);
			if(mVNodeBufferDyn) mpDevice->DestroyBuffer(mVNodeBufferDyn, mpVNodeAllocDyn);
			if(mVTriangleBufferDyn) mpDevice->DestroyBuffer(mVTriangleBufferDyn, mpVTriangleAllocDyn);
			if(mVProbeBuffer) mpDevice->DestroyBuffer(mVProbeBuffer, mpProbeAlloc);
			mVNodeBuffer = VK_NULL_HANDLE;
			mpVNodeAlloc = NULL;
			mVTriangleBuffer = VK_NULL_HANDLE;
			mpVTriangleAlloc = NULL;
			mVNodeBufferDyn = VK_NULL_HANDLE;
			mpVNodeAllocDyn = NULL;
			mpVNodeDataDyn = NULL;
			mVTriangleBufferDyn = VK_NULL_HANDLE;
			mpVTriangleAllocDyn = NULL;
			mpVTriangleDataDyn = NULL;
			mVProbeBuffer = VK_NULL_HANDLE;
			mpProbeAlloc = NULL;
			mlNodeBytes = 0;
			mlTriangleBytes = 0;
			mlNodeBytesDyn = 0;
			mlTriangleBytesDyn = 0;
			mlNodeCapacityDyn = 0;
			mlTriangleCapacityDyn = 0;
			mlDynamicTriangleCount = 0;
			mlPrevDynamicTriCount = 0;
			mbHardwareDynamicOk = true;
			for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
			{
				if(mvLightBuffer[i]) mpDevice->DestroyBuffer(mvLightBuffer[i], mvpLightAlloc[i]);
				if(mvFrameBuffer[i]) mpDevice->DestroyBuffer(mvFrameBuffer[i], mvpFrameAlloc[i]);
				mvLightBuffer[i] = VK_NULL_HANDLE;
				mvpLightAlloc[i] = NULL;
				mvpLightData[i] = NULL;
				mvFrameBuffer[i] = VK_NULL_HANDLE;
				mvpFrameAlloc[i] = NULL;
				mvpFrameData[i] = NULL;
			}
		}
		mpDevice = NULL;
		mbInitialized = false;
		mbHasGBuffer = false;
		mbFrameRendered = false;
		mlLightCount = 0;
		mlFrameIndex = 0;
		mStaticBvh.Clear();
		mDynamicBvh.Clear();
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleCount)
	{
		if(mpDevice==NULL) return;

		//Drop the previous world
		mAccelStructure.Destroy();
		if(mVNodeBuffer) mpDevice->DestroyBuffer(mVNodeBuffer, mpVNodeAlloc);
		if(mVTriangleBuffer) mpDevice->DestroyBuffer(mVTriangleBuffer, mpVTriangleAlloc);
		mVNodeBuffer = VK_NULL_HANDLE;
		mpVNodeAlloc = NULL;
		mVTriangleBuffer = VK_NULL_HANDLE;
		mpVTriangleAlloc = NULL;
		mlNodeBytes = 0;
		mlTriangleBytes = 0;
		mStaticBvh.Clear();
		mDynamicBvh.Clear();
		mlDynamicTriangleCount = 0;
		mlPrevDynamicTriCount = 0;
		mbHardwareDynamicOk = true;
		mbHasPrevBaseCell = false;
		mbForceFullProbeUpdate = true;

		if(apTriangles==NULL || alTriangleCount<=0) return;

		//Convert to the padded BVH triangle layout
		std::vector<cVulkanBvhTriangle> vTriangles(alTriangleCount);
		for(int i=0; i<alTriangleCount; ++i)
		{
			cVulkanBvhTriangle &dst = vTriangles[i];
			const cLightingTriangle &src = apTriangles[i];
			memset(&dst, 0, sizeof(dst));
			for(int a=0; a<3; ++a)
			{
				dst.mvP0[a] = src.mvP0[a];
				dst.mvP1[a] = src.mvP1[a];
				dst.mvP2[a] = src.mvP2[a];
			}
			//Store the per-triangle albedo in the unused w components of the padded vertices
			dst.mvP0[3] = src.mvAlbedo[0];
			dst.mvP1[3] = src.mvAlbedo[1];
			dst.mvP2[3] = src.mvAlbedo[2];
		}

		if(mStaticBvh.Build(&vTriangles[0], alTriangleCount)==false)
		{
			Error("Could not build the lighting BVH\n");
			return;
		}

		const int lNodeCount = mStaticBvh.GetNodeCount();
		const int lTriangleCount = mStaticBvh.GetTriangleCount();
		const VkDeviceSize lNodeBytes = (VkDeviceSize)lNodeCount * sizeof(cVulkanBvhNode);
		const VkDeviceSize lTriangleBytes = (VkDeviceSize)lTriangleCount * sizeof(cVulkanBvhTriangle);

		void *pNodeData = NULL;
		if(mpDevice->CreateMappedBuffer(lNodeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false,
										&mVNodeBuffer, &mpVNodeAlloc, &pNodeData)==false)
		{
			Error("Could not create the lighting BVH node buffer\n");
			mStaticBvh.Clear();
			return;
		}
		memcpy(pNodeData, mStaticBvh.GetNodes(), (size_t)lNodeBytes);

		void *pTriangleData = NULL;
		if(mpDevice->CreateMappedBuffer(lTriangleBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false,
										&mVTriangleBuffer, &mpVTriangleAlloc, &pTriangleData)==false)
		{
			Error("Could not create the lighting BVH triangle buffer\n");
			mpDevice->DestroyBuffer(mVNodeBuffer, mpVNodeAlloc);
			mVNodeBuffer = VK_NULL_HANDLE;
			mpVNodeAlloc = NULL;
			mStaticBvh.Clear();
			return;
		}
		memcpy(pTriangleData, mStaticBvh.GetTriangles(), (size_t)lTriangleBytes);
		mlNodeBytes = lNodeBytes;
		mlTriangleBytes = lTriangleBytes;

		bool bHardware = false;
		if(mpDevice->GetRayQuerySupported())
		{
			//Build from the BVH-reordered triangles so the ray query primitive index matches the
			//triangle storage buffer (the probe shader reads hit normals from it).
			bHardware = mAccelStructure.Create(mpDevice, mStaticBvh.GetTriangles(), lTriangleCount);
			if(bHardware==false) Warning("Could not build the lighting acceleration structures, using software traversal\n");
		}

		Log(" Lighting static geometry: %d triangles, %d BVH nodes, hardware ray query %s\n",
			lTriangleCount, lNodeCount, bHardware ? "yes" : "no");
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::SetDynamicGeometry(const cLightingTriangle *apTriangles, int alTriangleCount)
	{
		if(mpDevice==NULL) return;

		int lCount = (apTriangles && alTriangleCount>0) ? alTriangleCount : 0;
		if(lCount > 0)
		{
			std::vector<cVulkanBvhTriangle> vTriangles(lCount);
			for(int i=0; i<lCount; ++i)
			{
				cVulkanBvhTriangle &dst = vTriangles[i];
				const cLightingTriangle &src = apTriangles[i];
				memset(&dst, 0, sizeof(dst));
				for(int a=0; a<3; ++a)
				{
					dst.mvP0[a] = src.mvP0[a];
					dst.mvP1[a] = src.mvP1[a];
					dst.mvP2[a] = src.mvP2[a];
				}
				dst.mvP0[3] = src.mvAlbedo[0];
				dst.mvP1[3] = src.mvAlbedo[1];
				dst.mvP2[3] = src.mvAlbedo[2];
			}

			if(mDynamicBvh.Build(&vTriangles[0], lCount)==false)
			{
				Error("Could not build the dynamic lighting BVH\n");
				mDynamicBvh.Clear();
				lCount = 0;
			}
		}
		else
		{
			mDynamicBvh.Clear();
		}

		int lTriangleCount = mDynamicBvh.GetTriangleCount();
		bool bBuffersOk = true;
		if(lTriangleCount > 0)
		{
			const VkDeviceSize lNodeBytes = (VkDeviceSize)mDynamicBvh.GetNodeCount() * sizeof(cVulkanBvhNode);
			const VkDeviceSize lTriBytes = (VkDeviceSize)lTriangleCount * sizeof(cVulkanBvhTriangle);

			if(lNodeBytes > mlNodeCapacityDyn)
			{
				if(mVNodeBufferDyn) mpDevice->DestroyBuffer(mVNodeBufferDyn, mpVNodeAllocDyn);
				mVNodeBufferDyn = VK_NULL_HANDLE;
				mpVNodeAllocDyn = NULL;
				mpVNodeDataDyn = NULL;
				mlNodeCapacityDyn = 0;
				if(mpDevice->CreateMappedBuffer(lNodeBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false,
												&mVNodeBufferDyn, &mpVNodeAllocDyn, &mpVNodeDataDyn)==false)
					bBuffersOk = false;
				else
					mlNodeCapacityDyn = lNodeBytes;
			}
			if(bBuffersOk && lTriBytes > mlTriangleCapacityDyn)
			{
				if(mVTriangleBufferDyn) mpDevice->DestroyBuffer(mVTriangleBufferDyn, mpVTriangleAllocDyn);
				mVTriangleBufferDyn = VK_NULL_HANDLE;
				mpVTriangleAllocDyn = NULL;
				mpVTriangleDataDyn = NULL;
				mlTriangleCapacityDyn = 0;
				if(mpDevice->CreateMappedBuffer(lTriBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false,
												&mVTriangleBufferDyn, &mpVTriangleAllocDyn, &mpVTriangleDataDyn)==false)
					bBuffersOk = false;
				else
					mlTriangleCapacityDyn = lTriBytes;
			}

			if(bBuffersOk)
			{
				memcpy(mpVNodeDataDyn, mDynamicBvh.GetNodes(), (size_t)lNodeBytes);
				memcpy(mpVTriangleDataDyn, mDynamicBvh.GetTriangles(), (size_t)lTriBytes);
				mlNodeBytesDyn = lNodeBytes;
				mlTriangleBytesDyn = lTriBytes;
			}
			else
			{
				Error("Could not create the dynamic lighting BVH buffers\n");
				mDynamicBvh.Clear();
				lTriangleCount = 0;
			}
		}
		if(lTriangleCount==0)
		{
			mlNodeBytesDyn = 0;
			mlTriangleBytesDyn = 0;
		}
		mlDynamicTriangleCount = lTriangleCount;

		//Hardware acceleration structure: rebuild the dynamic BLAS and the two-instance TLAS
		if(mpDevice->GetRayQuerySupported() && mAccelStructure.IsValid())
		{
			if(lTriangleCount > 0 || mlPrevDynamicTriCount > 0)
			{
				bool bOk = mAccelStructure.UpdateDynamic(mpDevice, lTriangleCount > 0 ? mDynamicBvh.GetTriangles() : NULL, lTriangleCount);
				if(bOk==false && mbDynamicWarned==false)
				{
					Warning("Could not update the dynamic lighting acceleration structure, using software traversal\n");
					mbDynamicWarned = true;
				}
				mbHardwareDynamicOk = bOk;
			}
		}
		else
		{
			mbHardwareDynamicOk = true;
		}
		mlPrevDynamicTriCount = lTriangleCount;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::EnsureGiTargets(int alWidth, int alHeight)
	{
		if(mpDevice==NULL) return false;
		int lScale = mlGatherScale < 1 ? 1 : mlGatherScale;
		int lGiWidth = (alWidth + lScale - 1) / lScale;
		int lGiHeight = (alHeight + lScale - 1) / lScale;
		if(lGiWidth < 1) lGiWidth = 1;
		if(lGiHeight < 1) lGiHeight = 1;

		if(mGiImage && mlGiWidth==lGiWidth && mlGiHeight==lGiHeight) return true;

		DestroyLightingImage(mpDevice, mGiImage, mpGiImageAlloc, mGiImageView);
		mlGiWidth = 0;
		mlGiHeight = 0;

		if(CreateLightingImage(mpDevice, &mGiImage, &mpGiImageAlloc, &mGiImageView, lGiWidth, lGiHeight, 1, VK_FORMAT_R16G16B16A16_SFLOAT)==false)
		{
			Error("Could not create the lighting GI low resolution target\n");
			return false;
		}
		mlGiWidth = lGiWidth;
		mlGiHeight = lGiHeight;
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::EnsureShadowMaskTargets(int alWidth, int alHeight)
	{
		if(mpDevice==NULL) return false;
		int lScale = mlShadowMaskScale < 1 ? 1 : mlShadowMaskScale;
		int lMaskWidth = (alWidth + lScale - 1) / lScale;
		int lMaskHeight = (alHeight + lScale - 1) / lScale;
		if(lMaskWidth < 1) lMaskWidth = 1;
		if(lMaskHeight < 1) lMaskHeight = 1;

		if(mShadowMaskImage && mlShadowMaskWidth==lMaskWidth && mlShadowMaskHeight==lMaskHeight) return true;

		DestroyLightingImage(mpDevice, mShadowMaskImage, mpShadowMaskAlloc, mShadowMaskView);
		mlShadowMaskWidth = 0;
		mlShadowMaskHeight = 0;

		if(CreateLightingImage(mpDevice, &mShadowMaskImage, &mpShadowMaskAlloc, &mShadowMaskView, lMaskWidth, lMaskHeight, 1, VK_FORMAT_R8_UINT)==false)
		{
			Error("Could not create the lighting point shadow mask target\n");
			return false;
		}
		mlShadowMaskWidth = lMaskWidth;
		mlShadowMaskHeight = lMaskHeight;
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::IsAvailable()
	{
		return mbInitialized;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::SupportsRayTracedPointLights()
	{
		if(mbInitialized==false || mbComputeReady==false || mbDirectShadowEnabled==false) return false;
		if(mbDirectShadowSoftware) return true;
		return mbDirectShadowHardware && mAccelStructure.IsValid();
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::SetPointFalloffTexture(iTexture *apTexture)
	{
		mpFalloffTexture = apTexture;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::BeginFrame()
	{
		if(mbInitialized==false || mpDevice==NULL) return;

		mlFrameIndex = mpDevice->GetCurrentFrameIndex();
		if(mlFrameIndex < 0 || mlFrameIndex >= kVulkanMaxFramesInFlight) mlFrameIndex = 0;
		mlLightCount = 0;
		mbHasGBuffer = false;
		mbFrameRendered = false;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::AddLight(const cLightingLight &aLight)
	{
		if(mbInitialized==false || mvpLightData[mlFrameIndex]==NULL) return;
		if(mlLightCount >= klMaxLights) return;

		mvpLightData[mlFrameIndex][mlLightCount] = aLight;
		++mlLightCount;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::SetGBuffer(	const cLightingFrame &aFrame,
										const iTexture *apGBufferTextures[4],
										iFrameBuffer *apGBufferFrameBuffer,
										iFrameBuffer *apAccumBuffer)
	{
		if(mbInitialized==false || mvpFrameData[mlFrameIndex]==NULL) return;

		cLightingGpuFrame *pFrame = (cLightingGpuFrame*)mvpFrameData[mlFrameIndex];
		memcpy(pFrame->mvView, aFrame.mvView, sizeof(pFrame->mvView));
		memcpy(pFrame->mvProjection, aFrame.mvProjection, sizeof(pFrame->mvProjection));
		pFrame->mfNearPlane = aFrame.mfNearPlane;
		pFrame->mfFarPlane = aFrame.mfFarPlane;
		pFrame->mlScreenWidth = aFrame.mlScreenWidth;
		pFrame->mlScreenHeight = aFrame.mlScreenHeight;
		pFrame->mlLightCount = mlLightCount;
		pFrame->mlPadding[0] = 0;
		pFrame->mlPadding[1] = 0;
		pFrame->mlPadding[2] = 0;
		memcpy(pFrame->mvInvView, aFrame.mvInvView, sizeof(pFrame->mvInvView));
		memcpy(pFrame->mvCameraPos, aFrame.mvCameraPos, sizeof(pFrame->mvCameraPos));

		for(int i=0; i<4; ++i) mpGBufferTextures[i] = apGBufferTextures ? apGBufferTextures[i] : NULL;
		mbHasExtraGBuffer = (apGBufferTextures!=NULL) && (apGBufferTextures[3]!=NULL);
		mpGBufferFrameBuffer = apGBufferFrameBuffer;
		mpAccumBuffer = apAccumBuffer;
		mbHasGBuffer = true;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::RenderFrame()
	{
		if(mbInitialized==false || mbHasGBuffer==false) return;
		mbFrameRendered = true;

		if(mpGfx==NULL || mbComputeReady==false) return;
		if(mStaticBvh.GetTriangleCount()==0 || mVNodeBuffer==VK_NULL_HANDLE || mVTriangleBuffer==VK_NULL_HANDLE) return;
		if(mVProbeBuffer==VK_NULL_HANDLE || mpAccumBuffer==NULL) return;
		if(mvpFrameData[mlFrameIndex]==NULL) return;

		////////////////////////////
		// G-buffer and accumulation storage views
		if(mpGBufferTextures[0]==NULL || mpGBufferTextures[1]==NULL || mpGBufferTextures[2]==NULL) return;
		cVulkanTexture *pDiffuse = const_cast<cVulkanTexture*>(static_cast<const cVulkanTexture*>(mpGBufferTextures[0]));
		cVulkanTexture *pNormal = const_cast<cVulkanTexture*>(static_cast<const cVulkanTexture*>(mpGBufferTextures[1]));
		cVulkanTexture *pDepth = const_cast<cVulkanTexture*>(static_cast<const cVulkanTexture*>(mpGBufferTextures[2]));
		iFrameBufferAttachment *pAccumAttach = mpAccumBuffer->GetColorBuffer(0);
		if(pAccumAttach==NULL) return;
		cVulkanTexture *pAccum = static_cast<cVulkanTexture*>(pAccumAttach->ToTexture());
		if(pAccum==NULL) return;

		if(pDiffuse->GetVulkanFormat()!=VK_FORMAT_R8G8B8A8_UNORM || pNormal->GetVulkanFormat()!=VK_FORMAT_R8G8B8A8_UNORM ||
			pDepth->GetVulkanFormat()!=VK_FORMAT_R8G8B8A8_UNORM || pAccum->GetVulkanFormat()!=VK_FORMAT_R8G8B8A8_UNORM)
		{
			if(mbGiFormatWarned==false)
			{
				Warning("Lighting GI needs the 32 bit RGBA G-buffer and accumulation buffer, skipped\n");
				mbGiFormatWarned = true;
			}
			return;
		}

		VkImageView diffuseView = pDiffuse->GetAttachmentView(0,0);
		VkImageView normalView = pNormal->GetAttachmentView(0,0);
		VkImageView depthView = pDepth->GetAttachmentView(0,0);
		VkImageView accumView = pAccum->GetAttachmentView(0,0);
		if(diffuseView==VK_NULL_HANDLE || normalView==VK_NULL_HANDLE || depthView==VK_NULL_HANDLE || accumView==VK_NULL_HANDLE) return;

		////////////////////////////
		// Probe grid centered on the camera cell (world aligned)
		cLightingGpuFrame *pFrame = (cLightingGpuFrame*)mvpFrameData[mlFrameIndex];
		int lWidth = pFrame->mlScreenWidth;
		int lHeight = pFrame->mlScreenHeight;
		if(lWidth <= 0 || lHeight <= 0) return;
		if(EnsureGiTargets(lWidth, lHeight)==false) return;

		int lBaseX = (int)floorf(pFrame->mvCameraPos[0] / kfProbeSpacing) - mlProbeDimX / 2;
		int lBaseY = (int)floorf(pFrame->mvCameraPos[1] / kfProbeSpacing) - mlProbeDimY / 2;
		int lBaseZ = (int)floorf(pFrame->mvCameraPos[2] / kfProbeSpacing) - mlProbeDimZ / 2;

		//Amortized probe updates: refresh a slice of the probes each frame. When the world or the
		//grid origin changes (grid is world aligned) refresh everything so no stale probes remain.
		int lUpdateStride;
		int lUpdateOffset;
		bool bFullUpdate = mbForceFullProbeUpdate || mbHasPrevBaseCell==false ||
							mlPrevBaseCell[0]!=lBaseX || mlPrevBaseCell[1]!=lBaseY || mlPrevBaseCell[2]!=lBaseZ;
		if(bFullUpdate)
		{
			lUpdateStride = 1;
			lUpdateOffset = 0;
			mlProbeUpdateOffset = 0;
			mlPrevBaseCell[0] = lBaseX;
			mlPrevBaseCell[1] = lBaseY;
			mlPrevBaseCell[2] = lBaseZ;
			mbHasPrevBaseCell = true;
			mbForceFullProbeUpdate = false;
		}
		else
		{
			lUpdateStride = mlProbeUpdateStride;
			lUpdateOffset = mlProbeUpdateOffset;
			mlProbeUpdateOffset = (mlProbeUpdateOffset + 1) % lUpdateStride;
		}

		cLightingGiPush push;
		push.mvBaseCell[0] = lBaseX;
		push.mvBaseCell[1] = lBaseY;
		push.mvBaseCell[2] = lBaseZ;
		push.mvBaseCell[3] = 0;
		push.mfSpacing = kfProbeSpacing;
		push.mfDimX = (float)mlProbeDimX;
		push.mfDimY = (float)mlProbeDimY;
		push.mfDimZ = (float)mlProbeDimZ;
		push.mfRayCount = (float)mlProbeRays;
		push.mfUpdateStride = (float)lUpdateStride;
		push.mfUpdateOffset = (float)lUpdateOffset;
		push.mfGiIntensity = 1.0f;
		push.mvCounts[0] = mlDynamicTriangleCount;
		push.mvCounts[1] = mlGatherScale;
		push.mvCounts[2] = 0;
		push.mvCounts[3] = 0;

		////////////////////////////
		// Compute is only allowed outside dynamic rendering. Direct light accumulation is done.
		mpGfx->EndRendering();
		VkCommandBuffer cmd = mpGfx->GetCommandBuffer();

		VkDescriptorBufferInfo lightInfo = {};
		lightInfo.buffer = mvLightBuffer[mlFrameIndex];
		lightInfo.offset = 0;
		lightInfo.range = sizeof(cLightingLight) * klMaxLights;

		VkDescriptorBufferInfo frameInfo = {};
		frameInfo.buffer = mvFrameBuffer[mlFrameIndex];
		frameInfo.offset = 0;
		frameInfo.range = sizeof(cLightingGpuFrame);

		VkDescriptorBufferInfo nodeInfo = {};
		nodeInfo.buffer = mVNodeBuffer;
		nodeInfo.offset = 0;
		nodeInfo.range = mlNodeBytes;

		VkDescriptorBufferInfo triInfo = {};
		triInfo.buffer = mVTriangleBuffer;
		triInfo.offset = 0;
		triInfo.range = mlTriangleBytes;

		VkDescriptorBufferInfo nodeInfoDyn = {};
		nodeInfoDyn.buffer = mVNodeBufferDyn ? mVNodeBufferDyn : mVNodeBuffer;
		nodeInfoDyn.offset = 0;
		nodeInfoDyn.range = mVNodeBufferDyn ? mlNodeBytesDyn : mlNodeBytes;

		VkDescriptorBufferInfo triInfoDyn = {};
		triInfoDyn.buffer = mVTriangleBufferDyn ? mVTriangleBufferDyn : mVTriangleBuffer;
		triInfoDyn.offset = 0;
		triInfoDyn.range = mVTriangleBufferDyn ? mlTriangleBytesDyn : mlTriangleBytes;

		VkDescriptorBufferInfo probeInfo = {};
		probeInfo.buffer = mVProbeBuffer;
		probeInfo.offset = 0;
		probeInfo.range = sizeof(cLightingProbe) * klProbeCount;

		////////////////////////////
		// Storage image descriptors for the probe textures (written by probe update, read by gather)
		VkDescriptorImageInfo probeImageInfos[4] = {};
		for(int i=0; i<4; ++i)
		{
			probeImageInfos[i].sampler = VK_NULL_HANDLE;
			probeImageInfos[i].imageView = mvProbeImageView[i];
			probeImageInfos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		}

		// Probe update: hardware ray query when the acceleration structure is there, else software BVH
		int lActiveProbes = mlProbeDimX * mlProbeDimY * mlProbeDimZ;
		unsigned int lProbeGroups = (unsigned int)((lActiveProbes + 63) / 64);
		bool bHardwareProbe = false;
		VkAccelerationStructureKHR tlas = mAccelStructure.GetHandle();
		if(mbHardwareProbeReady && mbHardwareDynamicOk && tlas!=VK_NULL_HANDLE)
		{
			VkAccelerationStructureKHR tlasLocal = tlas;
			VkWriteDescriptorSetAccelerationStructureKHR asWrite = {};
			asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
			asWrite.accelerationStructureCount = 1;
			asWrite.pAccelerationStructures = &tlasLocal;

			//Bindings: lights, frame, static tris, acceleration structure, dynamic tris, probes, probe textures
			VkDescriptorBufferInfo hwInfos[6] = { lightInfo, frameInfo, triInfo, triInfo, triInfoDyn, probeInfo };
			VkWriteDescriptorSet writes[10] = {};
			for(int i=0; i<10; ++i)
			{
				writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[i].dstBinding = (unsigned int)i;
				writes[i].descriptorCount = 1;
			}
			for(int i=0; i<6; ++i)
			{
				if(i==3) continue;
				writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[i].pBufferInfo = &hwInfos[i];
			}
			writes[3].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
			writes[3].pNext = &asWrite;
			for(int i=0; i<4; ++i)
			{
				writes[6 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
				writes[6 + i].pImageInfo = &probeImageInfos[i];
			}

			bHardwareProbe = mProbeHardware.Dispatch(cmd, writes, 10, &push, sizeof(push), lProbeGroups, 1, 1);
		}
		if(bHardwareProbe==false)
		{
			//Bindings: lights, frame, static nodes, static tris, dynamic nodes, dynamic tris, probes, probe textures
			VkDescriptorBufferInfo swInfos[7] = { lightInfo, frameInfo, nodeInfo, triInfo, nodeInfoDyn, triInfoDyn, probeInfo };
			VkWriteDescriptorSet swWrites[11] = {};
			for(int i=0; i<11; ++i)
			{
				swWrites[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				swWrites[i].dstBinding = (unsigned int)i;
				swWrites[i].descriptorCount = 1;
			}
			for(int i=0; i<7; ++i)
			{
				swWrites[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				swWrites[i].pBufferInfo = &swInfos[i];
			}
			for(int i=0; i<4; ++i)
			{
				swWrites[7 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
				swWrites[7 + i].pImageInfo = &probeImageInfos[i];
			}
			mProbeSoftware.Dispatch(cmd, swWrites, 11, &push, sizeof(push), lProbeGroups, 1, 1);
		}

		//Probe writes must be visible to the gather
		cVulkanDevice::AddFullBarrier(cmd);

		////////////////////////////
		// Low resolution screen-space gather with hardware-filtered 3D probe textures
		VkDescriptorImageInfo samplerInfos[4] = {};
		for(int i=0; i<4; ++i)
		{
			samplerInfos[i].sampler = mProbeSampler;
			samplerInfos[i].imageView = mvProbeImageView[i];
			samplerInfos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		}
		VkDescriptorImageInfo gbInfos[4] = {};
		gbInfos[0].imageView = diffuseView;
		gbInfos[1].imageView = normalView;
		gbInfos[2].imageView = depthView;
		gbInfos[3].imageView = mGiImageView;
		for(int i=0; i<4; ++i) gbInfos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

		VkWriteDescriptorSet gathers[9] = {};
		for(int i=0; i<9; ++i)
		{
			gathers[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			gathers[i].dstBinding = (unsigned int)i;
			gathers[i].descriptorCount = 1;
		}
		gathers[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		gathers[0].pBufferInfo = &frameInfo;
		for(int i=0; i<4; ++i)
		{
			gathers[1 + i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			gathers[1 + i].pImageInfo = &samplerInfos[i];
		}
		for(int i=0; i<4; ++i)
		{
			gathers[5 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			gathers[5 + i].pImageInfo = &gbInfos[i];
		}
		unsigned int lGiGroupsX = (unsigned int)((mlGiWidth + 7) / 8);
		unsigned int lGiGroupsY = (unsigned int)((mlGiHeight + 7) / 8);
		mGather.Dispatch(cmd, gathers, 9, &push, sizeof(push), lGiGroupsX, lGiGroupsY, 1);

		//Low-res deferred indirect writes must be visible to the upsample
		cVulkanDevice::AddFullBarrier(cmd);

		////////////////////////////
		// Full resolution depth-aware bilateral upsample into the accumulated direct lighting
		VkDescriptorImageInfo upInfos[3] = {};
		upInfos[0].imageView = mGiImageView;
		upInfos[1].imageView = depthView;
		upInfos[2].imageView = accumView;
		for(int i=0; i<3; ++i) upInfos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		VkWriteDescriptorSet upWrites[3] = {};
		for(int i=0; i<3; ++i)
		{
			upWrites[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			upWrites[i].dstBinding = (unsigned int)i;
			upWrites[i].descriptorCount = 1;
			upWrites[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			upWrites[i].pImageInfo = &upInfos[i];
		}
		cLightingUpsamplePush upPush;
		upPush.mvDims[0] = lWidth;
		upPush.mvDims[1] = lHeight;
		upPush.mvDims[2] = mlGiWidth;
		upPush.mvDims[3] = mlGiHeight;
		upPush.mlScale = mlGatherScale;
		unsigned int lUpGroupsX = (unsigned int)((lWidth + 7) / 8);
		unsigned int lUpGroupsY = (unsigned int)((lHeight + 7) / 8);
		mUpsample.Dispatch(cmd, upWrites, 3, &upPush, sizeof(upPush), lUpGroupsX, lUpGroupsY, 1);
		cVulkanDevice::AddFullBarrier(cmd);

		////////////////////////////
		// Point light direct shadows for the handled point lights. Hardware ray query when available,
		// software BVH mask + shade fallback otherwise.
		if(mbDirectShadowEnabled && mpFalloffTexture!=NULL)
		{
			//4 target G-buffer: specular in GB3.xy; 3 target layout (the default): specular is packed
			//in normal alpha (intensity) and depth alpha (power).
			bool bUseExtra = false;
			VkImageView specView = VK_NULL_HANDLE;
			if(mbHasExtraGBuffer && mpGBufferTextures[3]!=NULL)
			{
				cVulkanTexture *pSpec = const_cast<cVulkanTexture*>(static_cast<const cVulkanTexture*>(mpGBufferTextures[3]));
				if(pSpec && pSpec->GetVulkanFormat()==VK_FORMAT_R8G8B8A8_UNORM)
				{
					specView = pSpec->GetAttachmentView(0,0);
					if(specView!=VK_NULL_HANDLE) bUseExtra = true;
				}
			}
			//The shader only reads the specular binding when bUseExtra is set; bind the diffuse view
			//as a valid placeholder in the 3 render target layout.
			if(bUseExtra==false) specView = diffuseView;

			cVulkanTexture *pFalloff = mpFalloffTexture ? const_cast<cVulkanTexture*>(static_cast<const cVulkanTexture*>(mpFalloffTexture)) : NULL;
			cVulkanImage *pFalloffImage = pFalloff ? pFalloff->GetCurrentImage() : NULL;
			VkImageView falloffView = pFalloffImage ? pFalloffImage->mView : VK_NULL_HANDLE;
			VkSampler falloffSampler = VK_NULL_HANDLE;
			if(pFalloff && falloffView!=VK_NULL_HANDLE)
			{
				cVulkanSamplerKey key;
				pFalloff->GetSamplerKey(&key);
				falloffSampler = mpGfx->GetSampler(key);
			}

			cLightingPointShadowPush shadowPush;
			memset(&shadowPush, 0, sizeof(shadowPush));
			shadowPush.mlDynTriCount = mlDynamicTriangleCount > 0 ? mlDynamicTriangleCount : 0;
			shadowPush.mlMaskScale = mlShadowMaskScale < 1 ? 1 : mlShadowMaskScale;
			shadowPush.mlWidth = lWidth;
			shadowPush.mlHeight = lHeight;
			shadowPush.mlUseExtra = bUseExtra ? 1 : 0;

			if(falloffView!=VK_NULL_HANDLE && falloffSampler!=VK_NULL_HANDLE)
			{
				unsigned int lFullGroupsX = (unsigned int)((lWidth + 7) / 8);
				unsigned int lFullGroupsY = (unsigned int)((lHeight + 7) / 8);

				bool bHardwareDirect = mbDirectShadowHardware && mbHardwareDynamicOk && mAccelStructure.IsValid();
				VkAccelerationStructureKHR tlasDirect = bHardwareDirect ? mAccelStructure.GetHandle() : VK_NULL_HANDLE;
				if(tlasDirect!=VK_NULL_HANDLE)
				{
					//Bindings: frame, lights, diffuse, normal, depth, specular, accumulation, AS, falloff LUT
					VkDescriptorImageInfo directImages[5] = {};
					directImages[0].imageView = diffuseView;
					directImages[1].imageView = normalView;
					directImages[2].imageView = depthView;
					directImages[3].imageView = specView;
					directImages[4].imageView = accumView;
					for(int i=0; i<5; ++i) directImages[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

					VkDescriptorImageInfo falloffInfo = {};
					falloffInfo.sampler = falloffSampler;
					falloffInfo.imageView = falloffView;
					falloffInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

					VkWriteDescriptorSetAccelerationStructureKHR directAs = {};
					directAs.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
					directAs.accelerationStructureCount = 1;
					directAs.pAccelerationStructures = &tlasDirect;

					VkDescriptorBufferInfo directBufs[2] = { frameInfo, lightInfo };
					VkWriteDescriptorSet directWrites[9] = {};
					for(int i=0; i<9; ++i)
					{
						directWrites[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
						directWrites[i].dstBinding = (unsigned int)i;
						directWrites[i].descriptorCount = 1;
					}
					directWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					directWrites[0].pBufferInfo = &directBufs[0];
					directWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					directWrites[1].pBufferInfo = &directBufs[1];
					for(int i=0; i<5; ++i)
					{
						directWrites[2 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
						directWrites[2 + i].pImageInfo = &directImages[i];
					}
					directWrites[7].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
					directWrites[7].pNext = &directAs;
					directWrites[8].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					directWrites[8].pImageInfo = &falloffInfo;

					mDirectShadows.Dispatch(cmd, directWrites, 9, &shadowPush, sizeof(shadowPush), lFullGroupsX, lFullGroupsY, 1);
				}
				else if(mbDirectShadowSoftware && EnsureShadowMaskTargets(lWidth, lHeight))
				{
					//Pass 1: reduced resolution 8 bit shadow mask (one bit per handled point light)
					//Bindings: frame, lights, static nodes/tris, dynamic nodes/tris, normal, depth, mask
					VkDescriptorBufferInfo maskBufs[6] = { frameInfo, lightInfo, nodeInfo, triInfo, nodeInfoDyn, triInfoDyn };
					VkDescriptorImageInfo maskImages[3] = {};
					maskImages[0].imageView = normalView;
					maskImages[1].imageView = depthView;
					maskImages[2].imageView = mShadowMaskView;
					for(int i=0; i<3; ++i) maskImages[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

					VkWriteDescriptorSet maskWrites[9] = {};
					for(int i=0; i<9; ++i)
					{
						maskWrites[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
						maskWrites[i].dstBinding = (unsigned int)i;
						maskWrites[i].descriptorCount = 1;
					}
					for(int i=0; i<6; ++i)
					{
						maskWrites[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
						maskWrites[i].pBufferInfo = &maskBufs[i];
					}
					for(int i=0; i<3; ++i)
					{
						maskWrites[6 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
						maskWrites[6 + i].pImageInfo = &maskImages[i];
					}
					unsigned int lMaskGroupsX = (unsigned int)((mlShadowMaskWidth + 7) / 8);
					unsigned int lMaskGroupsY = (unsigned int)((mlShadowMaskHeight + 7) / 8);
					mPointShadowMaskSw.Dispatch(cmd, maskWrites, 9, &shadowPush, sizeof(shadowPush), lMaskGroupsX, lMaskGroupsY, 1);
					cVulkanDevice::AddFullBarrier(cmd);

					//Pass 2: full resolution shading with bilinearly filtered visibility mask
					//Bindings: frame, lights, diffuse, normal, depth, specular, accumulation, falloff LUT, mask
					VkDescriptorImageInfo directImages[5] = {};
					directImages[0].imageView = diffuseView;
					directImages[1].imageView = normalView;
					directImages[2].imageView = depthView;
					directImages[3].imageView = specView;
					directImages[4].imageView = accumView;
					for(int i=0; i<5; ++i) directImages[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

					VkDescriptorImageInfo falloffInfo = {};
					falloffInfo.sampler = falloffSampler;
					falloffInfo.imageView = falloffView;
					falloffInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

					VkDescriptorImageInfo maskInfo = {};
					maskInfo.imageView = mShadowMaskView;
					maskInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

					VkDescriptorBufferInfo directBufs[2] = { frameInfo, lightInfo };
					VkWriteDescriptorSet swDirectWrites[9] = {};
					for(int i=0; i<9; ++i)
					{
						swDirectWrites[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
						swDirectWrites[i].dstBinding = (unsigned int)i;
						swDirectWrites[i].descriptorCount = 1;
					}
					swDirectWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					swDirectWrites[0].pBufferInfo = &directBufs[0];
					swDirectWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					swDirectWrites[1].pBufferInfo = &directBufs[1];
					for(int i=0; i<5; ++i)
					{
						swDirectWrites[2 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
						swDirectWrites[2 + i].pImageInfo = &directImages[i];
					}
					swDirectWrites[7].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					swDirectWrites[7].pImageInfo = &falloffInfo;
					swDirectWrites[8].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
					swDirectWrites[8].pImageInfo = &maskInfo;

					mDirectShadowsSw.Dispatch(cmd, swDirectWrites, 9, &shadowPush, sizeof(shadowPush), lFullGroupsX, lFullGroupsY, 1);
				}
			}
		}

		//Indirect and point light writes must be visible to the later graphics passes reading the accumulation buffer
		mpGfx->FullBarrier();
	}

	//-----------------------------------------------------------------------

}

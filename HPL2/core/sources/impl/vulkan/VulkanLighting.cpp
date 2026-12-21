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

#include <math.h>
#include <string.h>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// SETTINGS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	class cLightingPreset
	{
	public:
		int mvProbes[3];			//Size of the grid
		int mlRaysPerProbe;			//Must be a multiple of 32, see the probe pass
		int mlProbesPerFrame;
	};

	//One for each eLightingQuality
	static const cLightingPreset gvPresets[eLightingQuality_LastEnum] =
	{
		{ {12, 8,12}, 32,  96 },	//Off, not used
		{ {12, 8,12}, 32,  96 },
		{ {16,10,16}, 32, 256 },
		{ {24,12,24}, 64, 512 },
	};

	static const float kfProbeSpacing = 1.5f;
	static const float kfRange = 30.0f;			//The farthest probes plus a good part of the length of their rays
	static const int klMaxShadowLights = 16;	//The shadow map has 4 bits for each
	static const float kfBounceStrength = 1.25f;	//Physical light only. Makes up for light that bounces more than once.
	static const size_t klMaxLights = 1024;
	static const int klFogScale = 4;			//Same as in the fog passes
	static const int klGatherScale = 4;			//Same as in GatherToScreen

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// SHADER DATA
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	//Same numbers as in VulkanLightingShaders.h
	enum eLightingBinding
	{
		eLightingBinding_Frame,
		eLightingBinding_Lights,
		eLightingBinding_Instances,
		eLightingBinding_TopLevel,
		eLightingBinding_ProbeUpdates,
		eLightingBinding_ProbeImages,				//4 of them
		eLightingBinding_ProbeTextures = 9,			//4 of them
		eLightingBinding_Diffuse = 13,
		eLightingBinding_Normal,
		eLightingBinding_Depth,
		eLightingBinding_Specular,
		eLightingBinding_Accum,
		eLightingBinding_Shadows,
		eLightingBinding_FilteredShadows,
		eLightingBinding_Falloff,
		eLightingBinding_SmoothShadows,
		eLightingBinding_ShadowEdges,
		eLightingBinding_Fog,
		eLightingBinding_FilteredFog,
		eLightingBinding_Gather,
		eLightingBinding_OldGatherLight,
		eLightingBinding_NewGatherLight,
		eLightingBinding_OldGatherDistance,
		eLightingBinding_NewGatherDistance,
		eLightingBinding_FilteredGather,
	};

	static VkDescriptorType GetBindingType(int alBinding)
	{
		if(alBinding == eLightingBinding_Frame) return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		if(alBinding == eLightingBinding_TopLevel) return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
		if(alBinding < eLightingBinding_ProbeImages) return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		if(alBinding == eLightingBinding_Falloff) return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		if(alBinding >= eLightingBinding_ProbeTextures && alBinding < eLightingBinding_Diffuse) return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
	}

	//-----------------------------------------------------------------------

	/**
	 * Same layout as cFrame in the shaders
	 */
	class cLightingGpuFrame
	{
	public:
		float mvInvView[16];
		float mvCameraPos[4];
		float mvFarPlane[4];
		int mvScreen[4];
		int mvShadowSize[4];
		int mvProbeBase[4];
		int mvProbeDims[4];
		float mvProbeParams[4];
		int mvCounts[4];
		int mvGather[4];
		float mvOldView[16];
		float mvOldFarPlane[4];
	};

	//-----------------------------------------------------------------------

	static int GetShadowScale(eShadowMapResolution aResolution)
	{
		switch(aResolution)
		{
		case eShadowMapResolution_Low:		return 4;
		case eShadowMapResolution_Medium:	return 2;
		default:							return 1;
		}
	}

	static unsigned int GetGroupNum(int alPixels)
	{
		return (unsigned int)(alPixels + 7) / 8;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanLighting::cVulkanLighting()
	{
		mpGfx = NULL;
		mpDevice = NULL;
		mbReady = false;
		mbFormatWarned = false;
		mProbeSampler = VK_NULL_HANDLE;
		mbResetProbes = true;
		mlNextProbe = 0;
		mlShadowWidth = 0;
		mlShadowHeight = 0;
		mlFogWidth = 0;
		mlFogHeight = 0;
		mlGatherWidth = 0;
		mlGatherHeight = 0;
		mlGatherImage = 0;
		mbGatherUsed = false;
		mlGatherFrame = 0;
		memset(mvOldView, 0, sizeof(mvOldView));
		memset(mvOldFarPlane, 0, sizeof(mvOldFarPlane));
		mlTimedFrames = 0;
		for(int i=0; i<3; ++i) mvProbeBase[i] = 0;
		for(int i=0; i<eLightingPass_LastEnum; ++i) mvPassTimes[i] = 0;
		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			mvTimerPools[i] = VK_NULL_HANDLE;
			mvTimersWritten[i] = false;
		}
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

	bool cVulkanLighting::Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice)
	{
		Destroy();

		mpGfx = apGfx;
		mpDevice = apDevice;

		if(mScene.Init(mpDevice, mSettings.mbSoftwareRays)==false || CreatePasses()==false)
		{
			Destroy();
			return false;
		}

		////////////////////////////
		// The probe textures wrap
		VkSamplerCreateInfo samplerInfo = {};
		samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		samplerInfo.magFilter = VK_FILTER_LINEAR;
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		if(vkCreateSampler(mpDevice->GetDevice(), &samplerInfo, NULL, &mProbeSampler) != VK_SUCCESS)
		{
			Error("Could not create the lighting probe sampler\n");
			Destroy();
			return false;
		}

		////////////////////////////
		// Timers, the lighting works without them too
		if(mpDevice->GetProperties().limits.timestampComputeAndGraphics)
		{
			VkQueryPoolCreateInfo poolInfo = {};
			poolInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			poolInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
			poolInfo.queryCount = eLightingPass_LastEnum + 1;
			for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
			{
				if(vkCreateQueryPool(mpDevice->GetDevice(), &poolInfo, NULL, &mvTimerPools[i]) != VK_SUCCESS) mvTimerPools[i] = VK_NULL_HANDLE;
			}
		}

		Log(" Ray traced lighting is ready, rays are traced in %s\n", mScene.IsSoftware() ? "software" : "hardware");
		mbReady = true;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::Destroy()
	{
		if(mpDevice==NULL) return;

		LogTimers();
		mpDevice->WaitIdle();

		mScene.Destroy();
		DestroyPasses();
		for(int i=0; i<4; ++i) mvProbeImages[i].Destroy(mpDevice);
		mShadowImage.Destroy(mpDevice);
		mFilteredShadowImage.Destroy(mpDevice);
		mSmoothShadowImage.Destroy(mpDevice);
		mShadowEdgeImage.Destroy(mpDevice);
		mFogImage.Destroy(mpDevice);
		mFilteredFogImage.Destroy(mpDevice);
		DestroyGatherImages();
		mlShadowWidth = 0;
		mlShadowHeight = 0;
		mlFogWidth = 0;
		mlFogHeight = 0;

		if(mProbeSampler) vkDestroySampler(mpDevice->GetDevice(), mProbeSampler, NULL);
		mProbeSampler = VK_NULL_HANDLE;
		for(int i=0; i<kVulkanMaxFramesInFlight; ++i)
		{
			mpDevice->DeferDelete(eVulkanDeferredType_QueryPool, (unsigned long long)mvTimerPools[i]);
			mvTimerPools[i] = VK_NULL_HANDLE;
			mvTimersWritten[i] = false;
		}

		mvLights.clear();
		mvDirectLights.clear();
		mvShadowLights.clear();
		mbResetProbes = true;
		mbReady = false;
		mpDevice = NULL;
		mpGfx = NULL;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::SetSettings(const cLightingSettings& aSettings)
	{
		const bool bNewGrid = aSettings.mQuality != mSettings.mQuality;
		const bool bNewTracing = aSettings.mbSoftwareRays != mSettings.mbSoftwareRays;
		mSettings = aSettings;
		if(mpDevice==NULL) return;

		//Images are created again when they are needed
		if(bNewGrid)
		{
			for(int i=0; i<4; ++i) mvProbeImages[i].Destroy(mpDevice);
			mbResetProbes = true;
		}
		if(mSettings.mbDetailedIndirectLight==false) mbGatherUsed = false;
		//The static geometry is lost, so this must be done before it is set
		if(bNewTracing) Init(mpGfx, mpDevice);
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::IsActive()
	{
		return mbReady && mSettings.mQuality != eLightingQuality_Off;
	}

	float cVulkanLighting::GetRange()
	{
		return kfRange;
	}

	int cVulkanLighting::GetMaxShadowLights()
	{
		return IsActive() && mSettings.mbShadows ? klMaxShadowLights : 0;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleNum)
	{
		if(mbReady==false) return;

		LogTimers();

		mScene.SetStaticGeometry(apTriangles, alTriangleNum);
		mbResetProbes = true;
		mbGatherUsed = false;
		Log(" Lighting geometry: %d static triangles\n", alTriangleNum);
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::BeginFrame()
	{
		if(IsActive()==false) return;

		//Starts a new frame if there is none, the memory of the frame can not be used before that
		mpGfx->GetCommandBuffer();

		mScene.BeginFrame();
		mvLights.clear();
		mvDirectLights.clear();
		mvShadowLights.clear();
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::AddObject(const cLightingMesh& aMesh, const cMatrixf& a_mtxWorld, bool abCastShadows)
	{
		if(IsActive()) mScene.AddObject(aMesh, a_mtxWorld, abCastShadows);
	}

	void cVulkanLighting::AddLight(const cLightingLight& aLight)
	{
		if(mvLights.size() < klMaxLights) mvLights.push_back(aLight);
	}

	void cVulkanLighting::AddDirectLight(const cLightingLight& aLight)
	{
		if(mvDirectLights.size() < klMaxLights) mvDirectLights.push_back(aLight);
	}

	void cVulkanLighting::AddShadowLight(const cLightingLight& aLight)
	{
		if((int)mvShadowLights.size() < GetMaxShadowLights()) mvShadowLights.push_back(aLight);
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::RenderFrame(	const cLightingFrame& aFrame, iTexture *apGBufferTextures[4],
										iTexture *apFalloffMap, iFrameBuffer *apAccumBuffer)
	{
		if(IsActive()==false) return;

		//Compute is not allowed while rendering
		mpGfx->EndRendering();
		VkCommandBuffer cmd = mpGfx->GetCommandBuffer();

		const int lShadowScale = GetShadowScale(mSettings.mShadowResolution);
		if(	CreateProbeImages(cmd)==false ||
			CreateShadowImages(cmd, (aFrame.mlScreenWidth + lShadowScale-1) / lShadowScale, (aFrame.mlScreenHeight + lShadowScale-1) / lShadowScale)==false ||
			CreateFogImages(cmd, (aFrame.mlScreenWidth + klFogScale-1) / klFogScale, (aFrame.mlScreenHeight + klFogScale-1) / klFogScale)==false ||
			CreateGatherImages(cmd, (aFrame.mlScreenWidth + klGatherScale-1) / klGatherScale, (aFrame.mlScreenHeight + klGatherScale-1) / klGatherScale)==false)
			return;

		cVulkanComputeResources resources;
		if(SetFrameResources(resources, aFrame, apGBufferTextures, apFalloffMap, apAccumBuffer)==false) return;

		////////////////////////////
		// Geometry
		mpGfx->WriteFrameTimer(eVulkanFrameTimer_LightingStart);
		ReadTimers();
		WriteTimer(cmd, 0);
		if(mScene.Build(cmd)==false) return;
		if(mScene.IsSoftware()==false) resources.SetAccelerationStructure(eLightingBinding_TopLevel, mScene.GetTopLevel());

		UpdateProbeGrid(aFrame.mvCameraPos);
		if(UploadFrameData(resources, aFrame, apGBufferTextures[3]!=NULL)==false) return;
		WriteTimer(cmd, 1);

		////////////////////////////
		// Probes, shadows and haze do not need each other
		mProbePass.Dispatch(cmd, resources, (unsigned int)mvProbeUpdates.size() / 4);
		WriteTimer(cmd, 2);

		if(mvShadowLights.empty()==false)
		{
			const unsigned int lGroupsX = GetGroupNum(mlShadowWidth);
			const unsigned int lGroupsY = GetGroupNum(mlShadowHeight);
			mShadowPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
			cVulkanDevice::AddComputeBarrier(cmd);
			mShadowFilterPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
			if(mSettings.mShadowQuality != eShadowMapQuality_Low)
			{
				cVulkanDevice::AddComputeBarrier(cmd);
				mShadowSmoothPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
			}
			else
			{
				//Hard shadows have no edges to smooth out
				resources.SetImage(eLightingBinding_SmoothShadows, mFilteredShadowImage.mView);
			}
		}
		WriteTimer(cmd, 3);

		if(HasFog())
		{
			const unsigned int lGroupsX = GetGroupNum(mlFogWidth);
			const unsigned int lGroupsY = GetGroupNum(mlFogHeight);
			mFogPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
			cVulkanDevice::AddComputeBarrier(cmd);
			mFogFilterPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
		}
		cVulkanDevice::AddComputeBarrier(cmd);
		WriteTimer(cmd, 4);

		////////////////////////////
		// Indirect light on the screen, needs the probes
		if(mSettings.mbDetailedIndirectLight)
		{
			const unsigned int lGroupsX = GetGroupNum(mlGatherWidth);
			const unsigned int lGroupsY = GetGroupNum(mlGatherHeight);
			mGatherPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
			cVulkanDevice::AddComputeBarrier(cmd);
			mGatherTemporalPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
			cVulkanDevice::AddComputeBarrier(cmd);
			mGatherFilterPass.Dispatch(cmd, resources, lGroupsX, lGroupsY);
			cVulkanDevice::AddComputeBarrier(cmd);

			mbGatherUsed = true;
			mlGatherFrame = mpDevice->GetFrameCount();
			mlGatherImage = 1 - mlGatherImage;
		}
		WriteTimer(cmd, 5);

		////////////////////////////
		// Add the light to the screen
		mComposePass.Dispatch(cmd, resources, GetGroupNum(aFrame.mlScreenWidth), GetGroupNum(aFrame.mlScreenHeight));
		WriteTimer(cmd, 6);
		mpGfx->WriteFrameTimer(eVulkanFrameTimer_LightingEnd);

		mpGfx->FullBarrier();
	}

	//-----------------------------------------------------------------------

	float cVulkanLighting::GetPassTime(eLightingPass aPass)
	{
		return mlTimedFrames > 0 ? (float)(mvPassTimes[aPass] / mlTimedFrames) : 0;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanLighting::CreatePasses()
	{
		const char *pProbeParts[] = { gpLightingCommon, gpLightingTrace, gpLightingDirectLight, gpLightingProbePass };
		const int vProbeBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Lights, eLightingBinding_Instances, eLightingBinding_TopLevel, eLightingBinding_ProbeUpdates,
			eLightingBinding_ProbeImages, eLightingBinding_ProbeImages+1, eLightingBinding_ProbeImages+2, eLightingBinding_ProbeImages+3
		};

		const char *pShadowParts[] = { gpLightingCommon, gpLightingTrace, gpLightingGBuffer, gpLightingShadowPass };
		const int vShadowBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Lights, eLightingBinding_Instances, eLightingBinding_TopLevel,
			eLightingBinding_Normal, eLightingBinding_Depth, eLightingBinding_Shadows
		};

		const char *pFilterParts[] = { gpLightingCommon, gpLightingGBuffer, gpLightingShadowFilterPass };
		const int vFilterBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Normal, eLightingBinding_Depth, eLightingBinding_Shadows, eLightingBinding_FilteredShadows,
			eLightingBinding_ShadowEdges
		};

		const char *pSmoothParts[] = { gpLightingCommon, gpLightingGBuffer, gpLightingShadowSmoothPass };
		const int vSmoothBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Normal, eLightingBinding_Depth, eLightingBinding_FilteredShadows, eLightingBinding_SmoothShadows,
			eLightingBinding_ShadowEdges
		};

		const char *pFogParts[] = { gpLightingCommon, gpLightingTrace, gpLightingGBuffer, gpLightingFogPass };
		const int vFogBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Lights, eLightingBinding_Instances, eLightingBinding_TopLevel,
			eLightingBinding_Normal, eLightingBinding_Depth, eLightingBinding_Fog
		};

		const char *pFogFilterParts[] = { gpLightingCommon, gpLightingFogFilterPass };
		const int vFogFilterBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Lights, eLightingBinding_Fog, eLightingBinding_FilteredFog
		};

		const char *pGatherParts[] = { gpLightingCommon, gpLightingTrace, gpLightingDirectLight, gpLightingGBuffer, gpLightingProbeLight, gpLightingGatherPass };
		const int vGatherBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Lights, eLightingBinding_Instances, eLightingBinding_TopLevel,
			eLightingBinding_ProbeTextures, eLightingBinding_ProbeTextures+1, eLightingBinding_ProbeTextures+2, eLightingBinding_ProbeTextures+3,
			eLightingBinding_Normal, eLightingBinding_Depth, eLightingBinding_Gather
		};

		const char *pGatherTemporalParts[] = { gpLightingCommon, gpLightingGBuffer, gpLightingGatherTemporalPass };
		const int vGatherTemporalBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Normal, eLightingBinding_Depth, eLightingBinding_Gather, eLightingBinding_OldGatherLight,
			eLightingBinding_NewGatherLight, eLightingBinding_OldGatherDistance, eLightingBinding_NewGatherDistance
		};

		const char *pGatherFilterParts[] = { gpLightingCommon, gpLightingGBuffer, gpLightingGatherFilterPass };
		const int vGatherFilterBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Normal, eLightingBinding_Depth, eLightingBinding_NewGatherLight, eLightingBinding_FilteredGather
		};

		const char *pComposeParts[] = { gpLightingCommon, gpLightingGBuffer, gpLightingProbeLight, gpLightingComposePass };
		const int vComposeBindings[] = {
			eLightingBinding_Frame, eLightingBinding_Lights,
			eLightingBinding_ProbeTextures, eLightingBinding_ProbeTextures+1, eLightingBinding_ProbeTextures+2, eLightingBinding_ProbeTextures+3,
			eLightingBinding_Diffuse, eLightingBinding_Normal, eLightingBinding_Depth, eLightingBinding_Specular, eLightingBinding_Accum,
			eLightingBinding_Falloff, eLightingBinding_SmoothShadows, eLightingBinding_FilteredFog,
			eLightingBinding_FilteredGather
		};

		return	CreatePass(mProbePass, "LightingProbes", pProbeParts, 4, vProbeBindings, 9) &&
				CreatePass(mShadowPass, "LightingShadows", pShadowParts, 4, vShadowBindings, 7) &&
				CreatePass(mShadowFilterPass, "LightingShadowFilter", pFilterParts, 3, vFilterBindings, 6) &&
				CreatePass(mShadowSmoothPass, "LightingShadowSmooth", pSmoothParts, 3, vSmoothBindings, 6) &&
				CreatePass(mFogPass, "LightingFog", pFogParts, 4, vFogBindings, 7) &&
				CreatePass(mFogFilterPass, "LightingFogFilter", pFogFilterParts, 2, vFogFilterBindings, 4) &&
				CreatePass(mGatherPass, "LightingGather", pGatherParts, 6, vGatherBindings, 11) &&
				CreatePass(mGatherTemporalPass, "LightingGatherTemporal", pGatherTemporalParts, 3, vGatherTemporalBindings, 8) &&
				CreatePass(mGatherFilterPass, "LightingGatherFilter", pGatherFilterParts, 3, vGatherFilterBindings, 5) &&
				CreatePass(mComposePass, "LightingCompose", pComposeParts, 4, vComposeBindings, 15);
	}

	bool cVulkanLighting::CreatePass(	cVulkanCompute& aPass, const char *asName, const char **apParts, int alPartNum,
										const int *apBindings, int alBindingNum)
	{
		tString sSource = mScene.IsSoftware() ? gpLightingHeaderSoftware : gpLightingHeaderHardware;
		for(int i=0; i<alPartNum; ++i) sSource += apParts[i];

		std::vector<cVulkanComputeBinding> vBindings;
		for(int i=0; i<alBindingNum; ++i)
		{
			if(apBindings[i] == eLightingBinding_TopLevel && mScene.IsSoftware()) continue;
			vBindings.push_back(cVulkanComputeBinding(apBindings[i], GetBindingType(apBindings[i])));
		}

		return aPass.Create(mpDevice, mpGfx->GetShaderCompiler(), sSource, asName, &vBindings[0], (int)vBindings.size());
	}

	void cVulkanLighting::DestroyPasses()
	{
		mProbePass.Destroy();
		mShadowPass.Destroy();
		mShadowFilterPass.Destroy();
		mShadowSmoothPass.Destroy();
		mFogPass.Destroy();
		mFogFilterPass.Destroy();
		mGatherPass.Destroy();
		mGatherTemporalPass.Destroy();
		mGatherFilterPass.Destroy();
		mComposePass.Destroy();
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::CreateProbeImages(VkCommandBuffer aCmd)
	{
		if(mvProbeImages[0].mImage) return true;

		const int *pDims = gvPresets[mSettings.mQuality].mvProbes;
		for(int i=0; i<4; ++i)
		{
			if(mvProbeImages[i].Create(mpDevice, aCmd, pDims[0], pDims[1], pDims[2], VK_FORMAT_R16G16B16A16_SFLOAT)==false) return false;
		}
		mbResetProbes = true;
		return true;
	}

	bool cVulkanLighting::CreateShadowImages(VkCommandBuffer aCmd, int alWidth, int alHeight)
	{
		if(mShadowImage.mImage && alWidth == mlShadowWidth && alHeight == mlShadowHeight) return true;

		mShadowImage.Destroy(mpDevice);
		mFilteredShadowImage.Destroy(mpDevice);
		mSmoothShadowImage.Destroy(mpDevice);
		mShadowEdgeImage.Destroy(mpDevice);
		mlShadowWidth = alWidth;
		mlShadowHeight = alHeight;
		return	mShadowImage.Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R32G32_UINT) &&
				mFilteredShadowImage.Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R32G32B32A32_UINT) &&
				mSmoothShadowImage.Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R32G32B32A32_UINT) &&
				mShadowEdgeImage.Create(mpDevice, aCmd, GetGroupNum(alWidth), GetGroupNum(alHeight), 1, VK_FORMAT_R32_UINT);
	}

	bool cVulkanLighting::CreateFogImages(VkCommandBuffer aCmd, int alWidth, int alHeight)
	{
		if(mFogImage.mImage && alWidth == mlFogWidth && alHeight == mlFogHeight) return true;

		mFogImage.Destroy(mpDevice);
		mFilteredFogImage.Destroy(mpDevice);
		mlFogWidth = alWidth;
		mlFogHeight = alHeight;
		return	mFogImage.Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R16G16B16A16_SFLOAT) &&
				mFilteredFogImage.Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R16G16B16A16_SFLOAT);
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::CreateGatherImages(VkCommandBuffer aCmd, int alWidth, int alHeight)
	{
		if(mGatherImage.mImage && alWidth == mlGatherWidth && alHeight == mlGatherHeight) return true;

		DestroyGatherImages();
		mlGatherWidth = alWidth;
		mlGatherHeight = alHeight;
		for(int i=0; i<2; ++i)
		{
			if(	mvGatherLightImages[i].Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R16G16B16A16_SFLOAT)==false ||
				mvGatherDistanceImages[i].Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R32_SFLOAT)==false)
				return false;
		}
		return	mFilteredGatherImage.Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R16G16B16A16_SFLOAT) &&
				mGatherImage.Create(mpDevice, aCmd, alWidth, alHeight, 1, VK_FORMAT_R16G16B16A16_SFLOAT);
	}

	void cVulkanLighting::DestroyGatherImages()
	{
		mGatherImage.Destroy(mpDevice);
		mFilteredGatherImage.Destroy(mpDevice);
		for(int i=0; i<2; ++i)
		{
			mvGatherLightImages[i].Destroy(mpDevice);
			mvGatherDistanceImages[i].Destroy(mpDevice);
		}
		mlGatherWidth = 0;
		mlGatherHeight = 0;
		mbGatherUsed = false;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::HasFog()
	{
		return	mSettings.mbPhysicalLight && mSettings.mfFogStrength > 0 &&
				(mvShadowLights.empty()==false || mvDirectLights.empty()==false);
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::UpdateProbeGrid(const float *apCameraPos)
	{
		const cLightingPreset& preset = gvPresets[mSettings.mQuality];
		const int *pDims = preset.mvProbes;

		int vBase[3], vOldBase[3];
		for(int i=0; i<3; ++i)
		{
			vOldBase[i] = mvProbeBase[i];
			vBase[i] = (int)floorf(apCameraPos[i] / kfProbeSpacing + 0.5f) - pDims[i]/2;
			mvProbeBase[i] = vBase[i];
		}

		////////////////////////////
		// Goes through all probes if the grid has moved, to find those that are new.
		const int lProbeNum = pDims[0] * pDims[1] * pDims[2];
		const bool bMoved = mbResetProbes || memcmp(vBase, vOldBase, sizeof(vBase)) != 0;
		const int lFirst = bMoved ? 0 : mlNextProbe;
		const int lCheckNum = bMoved ? lProbeNum : preset.mlProbesPerFrame;

		mvProbeUpdates.clear();
		for(int i=0; i<lCheckNum; ++i)
		{
			//Place in the textures, and the cell in the grid that uses it
			const int lIdx = (lFirst + i) % lProbeNum;
			const int vTexel[3] = { lIdx % pDims[0], (lIdx / pDims[0]) % pDims[1], lIdx / (pDims[0] * pDims[1]) };
			int vCell[3];
			bool bNew = mbResetProbes;
			for(int j=0; j<3; ++j)
			{
				int lOffset = (vTexel[j] - vBase[j]) % pDims[j];
				if(lOffset < 0) lOffset += pDims[j];
				vCell[j] = vBase[j] + lOffset;
				if(vCell[j] < vOldBase[j] || vCell[j] >= vOldBase[j] + pDims[j]) bNew = true;
			}

			//The others take turns
			const bool bTurn = (lIdx - mlNextProbe + lProbeNum) % lProbeNum < preset.mlProbesPerFrame;
			if(bNew==false && bTurn==false) continue;

			mvProbeUpdates.insert(mvProbeUpdates.end(), vCell, vCell + 3);
			mvProbeUpdates.push_back(bNew ? 1 : 0);
		}

		mlNextProbe = (mlNextProbe + preset.mlProbesPerFrame) % lProbeNum;
		mbResetProbes = false;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::SetFrameResources(cVulkanComputeResources& aResources, const cLightingFrame& aFrame, iTexture *apGBufferTextures[4],
											iTexture *apFalloffMap, iFrameBuffer *apAccumBuffer)
	{
		////////////////////////////
		// Screen
		iFrameBufferAttachment *pAccumBuffer = apAccumBuffer->GetColorBuffer(0);
		VkImageView diffuseView = cVulkanTexture::GetStorageView(apGBufferTextures[0]);
		VkImageView normalView = cVulkanTexture::GetStorageView(apGBufferTextures[1]);
		VkImageView depthView = cVulkanTexture::GetStorageView(apGBufferTextures[2]);
		VkImageView specularView = apGBufferTextures[3] ? cVulkanTexture::GetStorageView(apGBufferTextures[3]) : diffuseView; //Not read if there is none
		VkImageView accumView = pAccumBuffer ? cVulkanTexture::GetStorageView(pAccumBuffer->ToTexture(), VK_FORMAT_R16G16B16A16_SFLOAT) : VK_NULL_HANDLE;
		if(!diffuseView || !normalView || !depthView || !specularView || !accumView)
		{
			if(mbFormatWarned==false) Warning("Ray traced lighting needs 32 bit RGBA for the G-buffer and 64 bit for the accumulation buffer\n");
			mbFormatWarned = true;
			return false;
		}
		aResources.SetImage(eLightingBinding_Diffuse, diffuseView);
		aResources.SetImage(eLightingBinding_Normal, normalView);
		aResources.SetImage(eLightingBinding_Depth, depthView);
		aResources.SetImage(eLightingBinding_Specular, specularView);
		aResources.SetImage(eLightingBinding_Accum, accumView);
		aResources.SetImage(eLightingBinding_Shadows, mShadowImage.mView);
		aResources.SetImage(eLightingBinding_FilteredShadows, mFilteredShadowImage.mView);
		aResources.SetImage(eLightingBinding_SmoothShadows, mSmoothShadowImage.mView);
		aResources.SetImage(eLightingBinding_ShadowEdges, mShadowEdgeImage.mView);
		aResources.SetImage(eLightingBinding_Fog, mFogImage.mView);
		aResources.SetImage(eLightingBinding_FilteredFog, mFilteredFogImage.mView);
		aResources.SetImage(eLightingBinding_Gather, mGatherImage.mView);
		aResources.SetImage(eLightingBinding_OldGatherLight, mvGatherLightImages[1 - mlGatherImage].mView);
		aResources.SetImage(eLightingBinding_NewGatherLight, mvGatherLightImages[mlGatherImage].mView);
		aResources.SetImage(eLightingBinding_OldGatherDistance, mvGatherDistanceImages[1 - mlGatherImage].mView);
		aResources.SetImage(eLightingBinding_NewGatherDistance, mvGatherDistanceImages[mlGatherImage].mView);
		aResources.SetImage(eLightingBinding_FilteredGather, mFilteredGatherImage.mView);

		////////////////////////////
		// Light
		for(int i=0; i<4; ++i)
		{
			aResources.SetImage(eLightingBinding_ProbeImages + i, mvProbeImages[i].mView);
			aResources.SetImage(eLightingBinding_ProbeTextures + i, mvProbeImages[i].mView, mProbeSampler);
		}

		cVulkanTexture *pFalloff = static_cast<cVulkanTexture*>(apFalloffMap);
		cVulkanImage *pFalloffImage = pFalloff ? pFalloff->GetCurrentImage() : NULL;
		if(pFalloffImage==NULL) return false;

		cVulkanSamplerKey samplerKey;
		pFalloff->GetSamplerKey(&samplerKey);
		aResources.SetImage(eLightingBinding_Falloff, pFalloffImage->mView, mpGfx->GetSampler(samplerKey));
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::UploadFrameData(cVulkanComputeResources& aResources, const cLightingFrame& aFrame, bool abHasSpecularMap)
	{
		const cLightingPreset& preset = gvPresets[mSettings.mQuality];

		cLightingGpuFrame frame = {};
		memcpy(frame.mvInvView, aFrame.mvInvView, sizeof(frame.mvInvView));
		for(int i=0; i<3; ++i)
		{
			frame.mvCameraPos[i] = aFrame.mvCameraPos[i];
			frame.mvProbeBase[i] = mvProbeBase[i];
			frame.mvProbeDims[i] = preset.mvProbes[i];
		}
		frame.mvFarPlane[0] = aFrame.mfFarPlane / aFrame.mvProjection[0];
		frame.mvFarPlane[1] = aFrame.mfFarPlane / aFrame.mvProjection[5];
		frame.mvFarPlane[2] = aFrame.mfFarPlane;
		frame.mvFarPlane[3] = HasFog() ? mSettings.mfFogStrength : 0;
		frame.mvScreen[0] = aFrame.mlScreenWidth;
		frame.mvScreen[1] = aFrame.mlScreenHeight;
		frame.mvScreen[2] = GetShadowScale(mSettings.mShadowResolution);
		frame.mvScreen[3] = mSettings.mShadowQuality == eShadowMapQuality_High ? 2 : 1;
		frame.mvShadowSize[0] = mlShadowWidth;
		frame.mvShadowSize[1] = mlShadowHeight;
		frame.mvShadowSize[2] = mSettings.mShadowQuality != eShadowMapQuality_Low ? 1 : 0;
		frame.mvShadowSize[3] = abHasSpecularMap ? 1 : 0;
		frame.mvProbeBase[3] = preset.mlRaysPerProbe;
		frame.mvProbeDims[3] = (int)(mvShadowLights.size() + mvDirectLights.size());
		frame.mvProbeParams[0] = kfProbeSpacing;
		frame.mvProbeParams[1] = mSettings.mbPhysicalLight ? 1.0f : 0.0f;
		frame.mvProbeParams[2] = mSettings.mbPhysicalLight ? kfBounceStrength : 1.0f;
		frame.mvCounts[0] = (int)mvShadowLights.size();
		frame.mvCounts[1] = (int)(mvShadowLights.size() + mvDirectLights.size() + mvLights.size());
		frame.mvCounts[2] = mScene.GetInstanceNum();
		frame.mvCounts[3] = (int)mpDevice->GetFrameCount();

		////////////////////////////
		// The last frame must be the one right before this
		frame.mvGather[0] = mSettings.mbDetailedIndirectLight ? 1 : 0;
		frame.mvGather[1] = mbGatherUsed && mlGatherFrame + 1 == (unsigned long long)mpDevice->GetFrameCount() ? 1 : 0;
		frame.mvGather[2] = mlGatherWidth;
		frame.mvGather[3] = mlGatherHeight;
		memcpy(frame.mvOldView, mvOldView, sizeof(mvOldView));
		memcpy(frame.mvOldFarPlane, mvOldFarPlane, sizeof(mvOldFarPlane));

		//The camera only turns and moves, so the inverse is simple
		const float *pInvView = aFrame.mvInvView;
		for(int i=0; i<3; ++i)
		{
			mvOldView[i*4+3] = 0;
			for(int j=0; j<3; ++j)
			{
				mvOldView[i*4+j] = pInvView[j*4+i];
				mvOldView[i*4+3] -= pInvView[j*4+i] * pInvView[j*4+3];
			}
			mvOldView[12+i] = 0;
		}
		mvOldView[15] = 1;
		memcpy(mvOldFarPlane, frame.mvFarPlane, sizeof(mvOldFarPlane));

		const VkDeviceSize lAlign = 256;	//The most any GPU asks for
		const std::vector<cLightingLight> *vLightLists[3] = { &mvShadowLights, &mvDirectLights, &mvLights };	//The order the shaders use
		const VkDeviceSize lLightBufferSize = (frame.mvCounts[1] + 1) * sizeof(cLightingLight);	//Never 0
		const VkDeviceSize lProbeSize = mvProbeUpdates.size() * sizeof(int);

		cVulkanFrameAlloc frameData, lights, probes;
		if(	mScene.AllocUpload(sizeof(frame), lAlign, &frameData)==false ||
			mScene.AllocUpload(lLightBufferSize, lAlign, &lights)==false ||
			mScene.AllocUpload(lProbeSize, lAlign, &probes)==false)
			return false;

		memcpy(frameData.mpData, &frame, sizeof(frame));
		unsigned char *pLightData = (unsigned char*)lights.mpData;
		for(int i=0; i<3; ++i)
		{
			const size_t lSize = vLightLists[i]->size() * sizeof(cLightingLight);
			if(lSize > 0) memcpy(pLightData, &(*vLightLists[i])[0], lSize);
			pLightData += lSize;
		}
		memcpy(probes.mpData, &mvProbeUpdates[0], (size_t)lProbeSize);

		const cVulkanFrameAlloc& instances = mScene.GetInstanceData();
		aResources.SetBuffer(eLightingBinding_Frame, frameData.mBuffer, frameData.mlOffset, sizeof(frame));
		aResources.SetBuffer(eLightingBinding_Lights, lights.mBuffer, lights.mlOffset, lLightBufferSize);
		aResources.SetBuffer(eLightingBinding_ProbeUpdates, probes.mBuffer, probes.mlOffset, lProbeSize);
		aResources.SetBuffer(eLightingBinding_Instances, instances.mBuffer, instances.mlOffset, mScene.GetInstanceDataSize());
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::ReadTimers()
	{
		const int lFrame = mpDevice->GetCurrentFrameIndex();
		if(mvTimersWritten[lFrame]==false) return;
		mvTimersWritten[lFrame] = false;

		//The GPU is done with the last frame that used the same index. If not all were written, the result is not ready.
		unsigned long long vTimes[eLightingPass_LastEnum + 1];
		VkResult result = vkGetQueryPoolResults(mpDevice->GetDevice(), mvTimerPools[lFrame], 0, eLightingPass_LastEnum + 1,
												sizeof(vTimes), vTimes, sizeof(vTimes[0]), VK_QUERY_RESULT_64_BIT);
		if(result != VK_SUCCESS) return;

		const double fToMs = mpDevice->GetProperties().limits.timestampPeriod / 1000000.0;
		for(int i=0; i<eLightingPass_LastEnum; ++i) mvPassTimes[i] += (double)(vTimes[i+1] - vTimes[i]) * fToMs;
		++mlTimedFrames;
	}

	void cVulkanLighting::LogTimers()
	{
		mpGfx->LogFrameTimes();
		if(mlTimedFrames > 0)
		{
			Log(" Lighting GPU time, average of %d frames: geometry %.2f ms, probes %.2f ms, shadows %.2f ms, haze %.2f ms, indirect light %.2f ms, compose %.2f ms\n", mlTimedFrames,
				GetPassTime(eLightingPass_Geometry), GetPassTime(eLightingPass_Probes), GetPassTime(eLightingPass_Shadows),
				GetPassTime(eLightingPass_Fog), GetPassTime(eLightingPass_Gather), GetPassTime(eLightingPass_Compose));
		}
		mlTimedFrames = 0;
		for(int i=0; i<eLightingPass_LastEnum; ++i) mvPassTimes[i] = 0;
	}

	void cVulkanLighting::WriteTimer(VkCommandBuffer aCmd, int alIdx)
	{
		const int lFrame = mpDevice->GetCurrentFrameIndex();
		if(mvTimerPools[lFrame]==VK_NULL_HANDLE) return;

		if(alIdx==0) vkCmdResetQueryPool(aCmd, mvTimerPools[lFrame], 0, eLightingPass_LastEnum + 1);
		vkCmdWriteTimestamp2(aCmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, mvTimerPools[lFrame], alIdx);
		if(alIdx==eLightingPass_LastEnum) mvTimersWritten[lFrame] = true;
	}

	//-----------------------------------------------------------------------

}

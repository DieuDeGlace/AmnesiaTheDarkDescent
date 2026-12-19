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

#include "graphics/Texture.h"
#include "graphics/FrameBuffer.h"
#include "system/LowLevelSystem.h"

#include <string.h>
#include <vector>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// GPU FRAME LAYOUT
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
	};

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanLighting::cVulkanLighting()
		: mpDevice(NULL),
		  mlFrameIndex(0),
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

		mbInitialized = true;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::Destroy()
	{
		mAccelStructure.Destroy();
		if(mpDevice)
		{
			if(mVNodeBuffer) mpDevice->DestroyBuffer(mVNodeBuffer, mpVNodeAlloc);
			if(mVTriangleBuffer) mpDevice->DestroyBuffer(mVTriangleBuffer, mpVTriangleAlloc);
			mVNodeBuffer = VK_NULL_HANDLE;
			mpVNodeAlloc = NULL;
			mVTriangleBuffer = VK_NULL_HANDLE;
			mpVTriangleAlloc = NULL;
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
		mStaticBvh.Clear();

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

		bool bHardware = false;
		if(mpDevice->GetRayQuerySupported())
		{
			bHardware = mAccelStructure.Create(mpDevice, &vTriangles[0], alTriangleCount);
			if(bHardware==false) Warning("Could not build the lighting acceleration structures, using software traversal\n");
		}

		Log(" Lighting static geometry: %d triangles, %d BVH nodes, hardware ray query %s\n",
			lTriangleCount, lNodeCount, bHardware ? "yes" : "no");
	}

	//-----------------------------------------------------------------------

	bool cVulkanLighting::IsAvailable()
	{
		return mbInitialized;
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

		for(int i=0; i<4; ++i) mpGBufferTextures[i] = apGBufferTextures ? apGBufferTextures[i] : NULL;
		mpGBufferFrameBuffer = apGBufferFrameBuffer;
		mpAccumBuffer = apAccumBuffer;
		mbHasGBuffer = true;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::RenderFrame()
	{
		if(mbInitialized==false || mbHasGBuffer==false) return;

		//M3 attaches the cascade passes here, after direct light accumulation.
		mbFrameRendered = true;
	}

	//-----------------------------------------------------------------------

}

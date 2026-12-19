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
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace hpl {

	const float cVulkanLighting::kfProbeSpacing = 1.5f;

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
		int mvCounts[4];			//x: dynamic triangle count (0 = no dynamic geometry)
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
		  mlDynamicTriangleCount(0),
		  mlPrevDynamicTriCount(0),
		  mbHardwareDynamicOk(true),
		  mbDynamicWarned(false),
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

		///////////////
		// Probe update (software BVH): lights, frame, static nodes, static tris, dynamic nodes,
		// dynamic tris, probes
		cVulkanComputeBinding softwareBindings[7] = {
			cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
		};
		if(mProbeSoftware.Create(mpDevice, pCompiler, gpLightingProbeSoftware, "LightingProbeSoftware", softwareBindings, 7, sizeof(cLightingGiPush))==false)
		{
			Error("Could not create the lighting GI probe compute pipeline\n");
			return false;
		}

		///////////////
		// Screen gather
		cVulkanComputeBinding gatherBindings[6] = {
			cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
			cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
			cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
		};
		if(mGather.Create(mpDevice, pCompiler, gpLightingGather, "LightingGather", gatherBindings, 6, sizeof(cLightingGiPush))==false)
		{
			Error("Could not create the lighting GI gather compute pipeline\n");
			mProbeSoftware.Destroy();
			return false;
		}

		///////////////
		// Probe update (hardware ray query), optional. The acceleration structure comes with the static geometry.
		// Bindings: lights, frame, static tris, acceleration structure, dynamic tris, probes
		if(mpDevice->GetRayQuerySupported())
		{
			cVulkanComputeBinding hardwareBindings[6] = {
				cVulkanComputeBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(3, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
				cVulkanComputeBinding(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
				cVulkanComputeBinding(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
			};
			if(mProbeHardware.Create(mpDevice, pCompiler, gpLightingProbeHardware, "LightingProbeHardware", hardwareBindings, 6, sizeof(cLightingGiPush)))
				mbHardwareProbeReady = true;
			else
				Warning("Could not create the hardware ray query probe pipeline, using software traversal\n");
		}

		////////////////////////////////
		// Quality preset via HPL_LIGHTING_QUALITY=low|medium|high (default medium)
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
		}
		else if(lQuality==2)
		{
			mlProbeDimX = 16; mlProbeDimY = 10; mlProbeDimZ = 16;
			mlProbeRays = 16;
			mlProbeUpdateStride = 2;
		}
		else
		{
			mlProbeDimX = 12; mlProbeDimY = 8; mlProbeDimZ = 12;
			mlProbeRays = 8;
			mlProbeUpdateStride = 4;
		}
		mlProbeUpdateOffset = 0;
		mbHasPrevBaseCell = false;
		mbForceFullProbeUpdate = true;

		mbComputeReady = true;
		Log(" Lighting GI compute ready: software probe + gather%s (grid %dx%dx%d, %d rays, update 1/%d)\n",
			mbHardwareProbeReady ? ", hardware ray query probe" : "",
			mlProbeDimX, mlProbeDimY, mlProbeDimZ, mlProbeRays, mlProbeUpdateStride);
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanLighting::Destroy()
	{
		mProbeSoftware.Destroy();
		mProbeHardware.Destroy();
		mGather.Destroy();
		mbComputeReady = false;
		mbHardwareProbeReady = false;
		mpGfx = NULL;
		mAccelStructure.Destroy();
		if(mpDevice)
		{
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
		memcpy(pFrame->mvInvView, aFrame.mvInvView, sizeof(pFrame->mvInvView));
		memcpy(pFrame->mvCameraPos, aFrame.mvCameraPos, sizeof(pFrame->mvCameraPos));

		for(int i=0; i<4; ++i) mpGBufferTextures[i] = apGBufferTextures ? apGBufferTextures[i] : NULL;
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
		push.mvCounts[1] = 0;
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

			//Bindings: lights, frame, static tris, acceleration structure, dynamic tris, probes
			VkDescriptorBufferInfo hwInfos[6] = { lightInfo, frameInfo, triInfo, triInfo, triInfoDyn, probeInfo };
			VkWriteDescriptorSet writes[6] = {};
			for(int i=0; i<6; ++i)
			{
				writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[i].dstBinding = (unsigned int)i;
				writes[i].descriptorCount = 1;
			}
			writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[0].pBufferInfo = &hwInfos[0];
			writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[1].pBufferInfo = &hwInfos[1];
			writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[2].pBufferInfo = &hwInfos[2];
			writes[3].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
			writes[3].pNext = &asWrite;
			writes[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[4].pBufferInfo = &hwInfos[4];
			writes[5].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[5].pBufferInfo = &hwInfos[5];

			bHardwareProbe = mProbeHardware.Dispatch(cmd, writes, 6, &push, sizeof(push), lProbeGroups, 1, 1);
		}
		if(bHardwareProbe==false)
		{
			//Bindings: lights, frame, static nodes, static tris, dynamic nodes, dynamic tris, probes
			VkDescriptorBufferInfo swInfos[7] = { lightInfo, frameInfo, nodeInfo, triInfo, nodeInfoDyn, triInfoDyn, probeInfo };
			mProbeSoftware.DispatchBuffers(cmd, swInfos, 7, &push, sizeof(push), lProbeGroups, 1, 1);
		}

		//Probe writes must be visible to the gather
		cVulkanDevice::AddFullBarrier(cmd);

		////////////////////////////
		// Screen-space gather into the accumulated direct lighting
		VkDescriptorImageInfo imageInfos[4] = {};
		imageInfos[0].imageView = diffuseView;
		imageInfos[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		imageInfos[1].imageView = normalView;
		imageInfos[1].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		imageInfos[2].imageView = depthView;
		imageInfos[2].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		imageInfos[3].imageView = accumView;
		imageInfos[3].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

		VkDescriptorBufferInfo gatherBufs[2] = { frameInfo, probeInfo };
		VkWriteDescriptorSet gathers[6] = {};
		for(int i=0; i<6; ++i)
		{
			gathers[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			gathers[i].dstBinding = (unsigned int)i;
			gathers[i].descriptorCount = 1;
		}
		gathers[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		gathers[0].pBufferInfo = &gatherBufs[0];
		gathers[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		gathers[1].pBufferInfo = &gatherBufs[1];
		for(int i=0; i<4; ++i)
		{
			gathers[2 + i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			gathers[2 + i].pImageInfo = &imageInfos[i];
		}

		int lWidth = pFrame->mlScreenWidth;
		int lHeight = pFrame->mlScreenHeight;
		if(lWidth <= 0 || lHeight <= 0) return;
		unsigned int lGroupsX = (unsigned int)((lWidth + 7) / 8);
		unsigned int lGroupsY = (unsigned int)((lHeight + 7) / 8);
		mGather.Dispatch(cmd, gathers, 6, &push, sizeof(push), lGroupsX, lGroupsY, 1);

		//Gather writes must be visible to the later graphics passes reading the accumulation buffer
		mpGfx->FullBarrier();
	}

	//-----------------------------------------------------------------------

}

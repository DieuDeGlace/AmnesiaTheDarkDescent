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

#include "impl/vulkan/VulkanLightingScene.h"

#include "impl/vulkan/VulkanBvh.h"

#include "math/Math.h"
#include "system/LowLevelSystem.h"

#include <string.h>
#include <algorithm>

namespace hpl {

	static const VkDeviceSize klMinFrameMemorySize = 1024*1024;
	static const unsigned int klMinTopLevelCapacity = 256;
	static const unsigned int klUnusedMeshFrames = 600;	//Frames until a mesh that is not in range is removed
	static const int klMaxRefits = 60;					//A refitted structure gets slower to trace, so make a new one now and then

	//////////////////////////////////////////////////////////////////////////
	// HELPERS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	static VkDeviceSize AlignUp(VkDeviceSize alX, VkDeviceSize alAlign)
	{
		return (alX + alAlign - 1) & ~(alAlign - 1);
	}

	//-----------------------------------------------------------------------

	/**
	 * Octahedral encoding in 2x16 bits. UnpackNormal in the shaders does the opposite.
	 */
	static unsigned int PackNormal(const cVector3f& avNormal)
	{
		float fSum = cMath::Abs(avNormal.x) + cMath::Abs(avNormal.y) + cMath::Abs(avNormal.z);
		if(fSum <= 0) return 0;

		float fX = avNormal.x / fSum;
		float fY = avNormal.y / fSum;
		if(avNormal.z < 0)
		{
			float fFoldX = (1.0f - cMath::Abs(fY)) * (fX >= 0 ? 1.0f : -1.0f);
			float fFoldY = (1.0f - cMath::Abs(fX)) * (fY >= 0 ? 1.0f : -1.0f);
			fX = fFoldX;
			fY = fFoldY;
		}
		return ((unsigned int)(int)(fX * 32767.0f) & 0xFFFF) | (((unsigned int)(int)(fY * 32767.0f) & 0xFFFF) << 16);
	}

	static unsigned int PackColor(const float *apColor)
	{
		unsigned int lColor = 0;
		for(int i=0; i<3; ++i)
			lColor |= (unsigned int)(cMath::Clamp(apColor[i], 0.0f, 1.0f) * 255.0f + 0.5f) << (i*8);
		return lColor;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// FRAME MEMORY
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanFrameMemory::cVulkanFrameMemory()
	{
		mpDevice = NULL;
		mUsage = 0;
		mbMapped = false;
		mBuffer = VK_NULL_HANDLE;
		mpAllocation = NULL;
		mpData = NULL;
		mlAddress = 0;
		mlSize = 0;
		mlUsed = 0;
	}

	//-----------------------------------------------------------------------

	void cVulkanFrameMemory::Init(cVulkanDevice *apDevice, VkBufferUsageFlags aUsage, bool abMapped)
	{
		mpDevice = apDevice;
		mUsage = aUsage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		mbMapped = abMapped;
	}

	void cVulkanFrameMemory::Destroy()
	{
		if(mBuffer) mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)mBuffer, mpAllocation);
		mBuffer = VK_NULL_HANDLE;
		mpAllocation = NULL;
		mpData = NULL;
		mlAddress = 0;
		mlSize = 0;
		mlUsed = 0;
	}

	//-----------------------------------------------------------------------

	bool cVulkanFrameMemory::Alloc(VkDeviceSize alSize, VkDeviceSize alAlign, cVulkanFrameAlloc *apAlloc)
	{
		//The address is what has to be aligned
		VkDeviceSize lOffset = AlignUp(mlAddress + mlUsed, alAlign) - mlAddress;
		if(mBuffer==VK_NULL_HANDLE || lOffset + alSize > mlSize)
		{
			//What is already allocated stays valid until the GPU is done with the frame
			VkDeviceSize lNewSize = std::max(klMinFrameMemorySize, std::max(mlSize * 2, alSize + alAlign));
			Destroy();
			bool bOk = mbMapped ?	mpDevice->CreateMappedBuffer(lNewSize, mUsage, false, &mBuffer, &mpAllocation, (void**)&mpData) :
									mpDevice->CreateDeviceBuffer(lNewSize, mUsage, &mBuffer, &mpAllocation);
			if(bOk==false) return false;

			mlSize = lNewSize;
			mlAddress = mpDevice->GetBufferAddress(mBuffer);
			lOffset = AlignUp(mlAddress, alAlign) - mlAddress;
		}

		apAlloc->mBuffer = mBuffer;
		apAlloc->mlOffset = lOffset;
		apAlloc->mlAddress = mlAddress + lOffset;
		apAlloc->mpData = mpData ? mpData + lOffset : NULL;
		mlUsed = lOffset + alSize;
		return true;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanSceneMesh::cVulkanSceneMesh()
	{
		mlVersion = 0;
		mlLastUsedFrame = 0;
		mbValid = false;
		mbAnimated = false;
		mlRefitCount = 0;
		mSurfaceBuffer = VK_NULL_HANDLE;
		mpSurfaceAlloc = NULL;
		mStructure = VK_NULL_HANDLE;
		mStructureBuffer = VK_NULL_HANDLE;
		mpStructureAlloc = NULL;
		mlStructureAddress = 0;
		mNodeBuffer = VK_NULL_HANDLE;
		mpNodeAlloc = NULL;
		mTriangleBuffer = VK_NULL_HANDLE;
		mpTriangleAlloc = NULL;
	}

	//-----------------------------------------------------------------------

	cVulkanLightingScene::cVulkanLightingScene()
	{
		mpDevice = NULL;
		mbSoftware = false;
		mlFrameCount = 0;
		mlScratchAlign = 256;
		memset(&mInstanceData, 0, sizeof(mInstanceData));
		mTopLevel = VK_NULL_HANDLE;
		mTopLevelBuffer = VK_NULL_HANDLE;
		mpTopLevelAlloc = NULL;
		mlTopLevelCapacity = 0;
		mlTopLevelScratchSize = 0;
		mpCreateAccelerationStructure = NULL;
		mpGetBuildSizes = NULL;
		mpCmdBuild = NULL;
		mpGetStructureAddress = NULL;
	}

	cVulkanLightingScene::~cVulkanLightingScene()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::Init(cVulkanDevice *apDevice, bool abSoftware)
	{
		Destroy();
		if(apDevice->GetBufferDeviceAddressSupported()==false) return false;

		mpDevice = apDevice;
		mbSoftware = abSoftware || apDevice->GetRayQuerySupported()==false || LoadFunctions()==false;

		VkBufferUsageFlags uploadUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		if(mbSoftware==false) uploadUsage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
		for(int i=0; i<kVulkanMaxFramesInFlight; ++i) mvUploadMemory[i].Init(mpDevice, uploadUsage, true);
		mScratchMemory.Init(mpDevice, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);

		mlFrameCount = mpDevice->GetFrameCount() - 1;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanLightingScene::Destroy()
	{
		if(mpDevice==NULL) return;

		DestroyAllMeshes();

		mpDevice->DeferDelete(eVulkanDeferredType_AccelerationStructure, (unsigned long long)mTopLevel);
		mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)mTopLevelBuffer, mpTopLevelAlloc);
		mTopLevel = VK_NULL_HANDLE;
		mTopLevelBuffer = VK_NULL_HANDLE;
		mpTopLevelAlloc = NULL;
		mlTopLevelCapacity = 0;

		for(int i=0; i<kVulkanMaxFramesInFlight; ++i) mvUploadMemory[i].Destroy();
		mScratchMemory.Destroy();

		mpDevice = NULL;
	}

	//-----------------------------------------------------------------------

	void cVulkanLightingScene::SetStaticGeometry(const cLightingTriangle *apTriangles, int alTriangleNum)
	{
		DestroyAllMeshes();

		for(int lType=0; lType<2; ++lType)
		{
			std::vector<float> vPositions, vAlbedo;
			for(int i=0; i<alTriangleNum; ++i)
			{
				const cLightingTriangle& tri = apTriangles[i];
				if(tri.mbCastShadows != (lType==1)) continue;

				vPositions.insert(vPositions.end(), tri.mvP0, tri.mvP0 + 3);
				vPositions.insert(vPositions.end(), tri.mvP1, tri.mvP1 + 3);
				vPositions.insert(vPositions.end(), tri.mvP2, tri.mvP2 + 3);
				vAlbedo.insert(vAlbedo.end(), tri.mvAlbedo, tri.mvAlbedo + 3);
			}
			if(vPositions.empty()) continue;

			cMeshSource source;
			source.mpPositions = &vPositions[0];
			source.mlPositionStride = 3;
			source.mpNormals = NULL;
			source.mlVertexNum = (int)vPositions.size() / 3;
			source.mpIndices = NULL;
			source.mlTriangleNum = source.mlVertexNum / 3;
			source.mpAlbedo = &vAlbedo[0];
			source.mbAlbedoPerTriangle = true;
			if(CreateMesh(mvStaticMeshes[lType], source)==false) Error("Could not create the static lighting geometry\n");
		}
	}

	//-----------------------------------------------------------------------

	void cVulkanLightingScene::BeginFrame()
	{
		//The memory can only be used again in a new frame, more than one viewport may be rendered in the same.
		if(mlFrameCount != mpDevice->GetFrameCount())
		{
			mlFrameCount = mpDevice->GetFrameCount();

			//Copies and builds that are still waiting (new static geometry) need what is already in the memory
			if(mvCopies.empty() && mvBuilds.empty())
			{
				mvUploadMemory[mpDevice->GetCurrentFrameIndex()].Reset();
				mScratchMemory.Reset();
				if(mlFrameCount % klUnusedMeshFrames == 0) DestroyUnusedMeshes();
			}
		}

		mvInstances.clear();
		mvTopLevelInstances.clear();
		if(mvStaticMeshes[0].mbValid) AddInstance(mvStaticMeshes[0], cMatrixf::Identity, eLightingRayMask_Light);
		if(mvStaticMeshes[1].mbValid) AddInstance(mvStaticMeshes[1], cMatrixf::Identity, eLightingRayMask_Light | eLightingRayMask_Shadow);
	}

	//-----------------------------------------------------------------------

	void cVulkanLightingScene::AddObject(const cLightingMesh& aMesh, const cMatrixf& a_mtxWorld, bool abCastShadows)
	{
		if(aMesh.mlIndexNum < 3 || aMesh.mlVertexNum < 3) return;

		cMeshSource source;
		source.mpPositions = aMesh.mpPositions;
		source.mlPositionStride = aMesh.mlPositionStride;
		source.mpNormals = aMesh.mpNormals;
		source.mlVertexNum = aMesh.mlVertexNum;
		source.mpIndices = aMesh.mpIndices;
		source.mlTriangleNum = aMesh.mlIndexNum / 3;
		source.mpAlbedo = aMesh.mvAlbedo;
		source.mbAlbedoPerTriangle = false;

		tVulkanSceneMeshMapIt it = m_mapMeshes.find(aMesh.mlId);
		if(it == m_mapMeshes.end())
		{
			it = m_mapMeshes.insert(tVulkanSceneMeshMap::value_type(aMesh.mlId, cVulkanSceneMesh())).first;
			CreateMesh(it->second, source);
			it->second.mlVersion = aMesh.mlVersion;
		}
		cVulkanSceneMesh& mesh = it->second;
		mesh.mlLastUsedFrame = mlFrameCount;
		if(mesh.mbValid==false) return;

		////////////////////////////
		// The vertices have moved (skeleton animation, cloth)
		if(mesh.mlVersion != aMesh.mlVersion)
		{
			mesh.mlVersion = aMesh.mlVersion;

			bool bRefit = mesh.mbAnimated && mesh.mlRefitCount < klMaxRefits;
			mesh.mlRefitCount = bRefit ? mesh.mlRefitCount + 1 : 0;
			mesh.mbAnimated = true;
			if(mbSoftware==false && AddStructureBuild(mesh, source, bRefit)==false)
			{
				DestroyMesh(mesh);
				return;
			}
		}

		//A new BVH each frame is too slow, so animated meshes are skipped when tracing in software
		if(mbSoftware && mesh.mbAnimated) return;

		AddInstance(mesh, a_mtxWorld, eLightingRayMask_Light | (abCastShadows ? eLightingRayMask_Shadow : 0));
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::Build(VkCommandBuffer aCmd)
	{
		////////////////////////////
		// New and changed meshes
		for(size_t i=0; i<mvCopies.size(); ++i)
			vkCmdCopyBuffer(aCmd, mvCopies[i].mSrc, mvCopies[i].mDest, 1, &mvCopies[i].mRegion);

		if(mvBuilds.empty()==false)
		{
			std::vector<VkAccelerationStructureBuildGeometryInfoKHR> vInfos(mvBuilds.size());
			std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> vRanges(mvBuilds.size());
			for(size_t i=0; i<mvBuilds.size(); ++i)
			{
				vInfos[i] = mvBuilds[i].mInfo;
				vInfos[i].pGeometries = &mvBuilds[i].mGeometry;
				vRanges[i] = &mvBuilds[i].mRange;
			}
			mpCmdBuild(aCmd, (unsigned int)vInfos.size(), &vInfos[0], &vRanges[0]);
		}

		if(mvCopies.empty()==false || mvBuilds.empty()==false) cVulkanDevice::AddFullBarrier(aCmd);
		mvCopies.clear();
		mvBuilds.clear();

		////////////////////////////
		// Instances
		if(AllocUpload(GetInstanceDataSize(), 256, &mInstanceData)==false) return false;
		if(mvInstances.empty()==false) memcpy(mInstanceData.mpData, &mvInstances[0], (size_t)GetInstanceDataSize());

		return mbSoftware || BuildTopLevel(aCmd);
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::AllocUpload(VkDeviceSize alSize, VkDeviceSize alAlign, cVulkanFrameAlloc *apAlloc)
	{
		return mvUploadMemory[mpDevice->GetCurrentFrameIndex()].Alloc(alSize, alAlign, apAlloc);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVector3f cVulkanLightingScene::cMeshSource::GetPosition(int alIdx) const
	{
		const float *pPos = mpPositions + (size_t)GetIndex(alIdx) * mlPositionStride;
		return cVector3f(pPos[0], pPos[1], pPos[2]);
	}

	cVector3f cVulkanLightingScene::cMeshSource::GetNormal(int alIdx) const
	{
		const float *pNormal = mpNormals + (size_t)GetIndex(alIdx) * 3;
		return cVector3f(pNormal[0], pNormal[1], pNormal[2]);
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::LoadFunctions()
	{
		VkDevice device = mpDevice->GetDevice();
		mpCreateAccelerationStructure = (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR");
		mpGetBuildSizes = (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR");
		mpCmdBuild = (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR");
		mpGetStructureAddress = (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR");

		VkPhysicalDeviceAccelerationStructurePropertiesKHR structureProps = {};
		structureProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
		VkPhysicalDeviceProperties2 props = {};
		props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		props.pNext = &structureProps;
		vkGetPhysicalDeviceProperties2(mpDevice->GetPhysicalDevice(), &props);
		mlScratchAlign = std::max(structureProps.minAccelerationStructureScratchOffsetAlignment, 16u);

		return mpCreateAccelerationStructure && mpGetBuildSizes && mpCmdBuild && mpGetStructureAddress;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::CreateMesh(cVulkanSceneMesh& aMesh, const cMeshSource& aSource)
	{
		for(int i=0; i<aSource.mlTriangleNum*3; ++i)
		{
			if(aSource.GetIndex(i) >= (unsigned int)aSource.mlVertexNum) return false;

			cVector3f vPos = aSource.GetPosition(i);
			if(i==0) aMesh.mvMin = aMesh.mvMax = vPos;
			cMath::ExpandAABB(aMesh.mvMin, aMesh.mvMax, vPos, vPos);
		}

		aMesh.mbValid = CreateSurfaces(aMesh, aSource) &&
						(mbSoftware ? CreateBvh(aMesh, aSource) : AddStructureBuild(aMesh, aSource, false));
		return aMesh.mbValid;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::CreateSurfaces(cVulkanSceneMesh& aMesh, const cMeshSource& aSource)
	{
		std::vector<unsigned int> vSurfaces(aSource.mlTriangleNum * 2);
		for(int i=0; i<aSource.mlTriangleNum; ++i)
		{
			cVector3f vP0 = aSource.GetPosition(i*3);
			cVector3f vNormal = cMath::Vector3Cross(aSource.GetPosition(i*3 + 1) - vP0, aSource.GetPosition(i*3 + 2) - vP0);
			if(aSource.mpNormals)
			{
				//The vertices can be in any order, but the vertex normals always point to the front
				cVector3f vFront = aSource.GetNormal(i*3) + aSource.GetNormal(i*3 + 1) + aSource.GetNormal(i*3 + 2);
				if(cMath::Vector3Dot(vNormal, vFront) < 0) vNormal = vNormal * -1.0f;
			}

			vSurfaces[i*2] = PackNormal(vNormal);
			vSurfaces[i*2 + 1] = PackColor(aSource.mpAlbedo + (aSource.mbAlbedoPerTriangle ? i*3 : 0));
		}
		return CreateStaticBuffer(&vSurfaces[0], vSurfaces.size() * sizeof(unsigned int), &aMesh.mSurfaceBuffer, &aMesh.mpSurfaceAlloc);
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::CreateBvh(cVulkanSceneMesh& aMesh, const cMeshSource& aSource)
	{
		std::vector<cVulkanBvhTriangle> vTriangles(aSource.mlTriangleNum);
		for(int i=0; i<aSource.mlTriangleNum; ++i)
		{
			cVulkanBvhTriangle& tri = vTriangles[i];
			memset(&tri, 0, sizeof(tri));
			memcpy(tri.mvP0, aSource.GetPosition(i*3).v, sizeof(float)*3);
			memcpy(tri.mvP1, aSource.GetPosition(i*3 + 1).v, sizeof(float)*3);
			memcpy(tri.mvP2, aSource.GetPosition(i*3 + 2).v, sizeof(float)*3);
			memcpy(&tri.mvP0[3], &i, sizeof(int));	//The BVH changes the order, this is what surface to use
		}

		cVulkanBvh bvh;
		if(bvh.Build(&vTriangles[0], (int)vTriangles.size())==false) return false;

		return	CreateStaticBuffer(bvh.GetNodes(), bvh.GetNodeCount() * sizeof(cVulkanBvhNode), &aMesh.mNodeBuffer, &aMesh.mpNodeAlloc) &&
				CreateStaticBuffer(bvh.GetTriangles(), bvh.GetTriangleCount() * sizeof(cVulkanBvhTriangle), &aMesh.mTriangleBuffer, &aMesh.mpTriangleAlloc);
	}

	//-----------------------------------------------------------------------

	void cVulkanLightingScene::DestroyMesh(cVulkanSceneMesh& aMesh)
	{
		mpDevice->DeferDelete(eVulkanDeferredType_AccelerationStructure, (unsigned long long)aMesh.mStructure);
		mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)aMesh.mStructureBuffer, aMesh.mpStructureAlloc);
		mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)aMesh.mSurfaceBuffer, aMesh.mpSurfaceAlloc);
		mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)aMesh.mNodeBuffer, aMesh.mpNodeAlloc);
		mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)aMesh.mTriangleBuffer, aMesh.mpTriangleAlloc);
		aMesh = cVulkanSceneMesh();
	}

	void cVulkanLightingScene::DestroyAllMeshes()
	{
		mvCopies.clear();
		mvBuilds.clear();
		mvInstances.clear();
		mvTopLevelInstances.clear();

		for(tVulkanSceneMeshMapIt it = m_mapMeshes.begin(); it != m_mapMeshes.end(); ++it) DestroyMesh(it->second);
		m_mapMeshes.clear();
		for(int i=0; i<2; ++i) DestroyMesh(mvStaticMeshes[i]);
	}

	void cVulkanLightingScene::DestroyUnusedMeshes()
	{
		for(tVulkanSceneMeshMapIt it = m_mapMeshes.begin(); it != m_mapMeshes.end(); )
		{
			if(mlFrameCount - it->second.mlLastUsedFrame < klUnusedMeshFrames)
			{
				++it;
				continue;
			}
			DestroyMesh(it->second);
			m_mapMeshes.erase(it++);
		}
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::AddStructureBuild(cVulkanSceneMesh& aMesh, const cMeshSource& aSource, bool abRefit)
	{
		////////////////////////////
		// Geometry, only needed while building
		const VkDeviceSize lVertexStride = aSource.mlPositionStride * sizeof(float);
		const VkDeviceSize lVertexSize = lVertexStride * aSource.mlVertexNum;
		const VkDeviceSize lIndexSize = aSource.mpIndices ? aSource.mlTriangleNum * 3 * sizeof(unsigned int) : 0;

		cVulkanFrameAlloc vertices;
		if(AllocUpload(lVertexSize + lIndexSize, 16, &vertices)==false) return false;
		memcpy(vertices.mpData, aSource.mpPositions, (size_t)lVertexSize);
		if(aSource.mpIndices) memcpy((unsigned char*)vertices.mpData + lVertexSize, aSource.mpIndices, (size_t)lIndexSize);

		cStructureBuild build = {};
		build.mRange.primitiveCount = aSource.mlTriangleNum;

		build.mGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		build.mGeometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
		build.mGeometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
		VkAccelerationStructureGeometryTrianglesDataKHR& triangles = build.mGeometry.geometry.triangles;
		triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
		triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
		triangles.vertexData.deviceAddress = vertices.mlAddress;
		triangles.vertexStride = lVertexStride;
		triangles.maxVertex = aSource.mlVertexNum - 1;
		triangles.indexType = aSource.mpIndices ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_NONE_KHR;
		triangles.indexData.deviceAddress = aSource.mpIndices ? vertices.mlAddress + lVertexSize : 0;

		build.mInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
		build.mInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
		build.mInfo.mode = abRefit ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
		build.mInfo.flags = aMesh.mbAnimated ?
			VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR :
			VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
		build.mInfo.geometryCount = 1;
		build.mInfo.pGeometries = &build.mGeometry;

		VkAccelerationStructureBuildSizesInfoKHR sizes = {};
		sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
		mpGetBuildSizes(mpDevice->GetDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build.mInfo, &build.mRange.primitiveCount, &sizes);

		////////////////////////////
		// The last frame may still use the old structure. A refit is done in place, after the work before it is done.
		if(abRefit==false)
		{
			mpDevice->DeferDelete(eVulkanDeferredType_AccelerationStructure, (unsigned long long)aMesh.mStructure);
			mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)aMesh.mStructureBuffer, aMesh.mpStructureAlloc);
			aMesh.mStructure = VK_NULL_HANDLE;
			aMesh.mStructureBuffer = VK_NULL_HANDLE;
			if(CreateStructure(	VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sizes.accelerationStructureSize,
								&aMesh.mStructure, &aMesh.mStructureBuffer, &aMesh.mpStructureAlloc)==false) return false;

			VkAccelerationStructureDeviceAddressInfoKHR addressInfo = {};
			addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
			addressInfo.accelerationStructure = aMesh.mStructure;
			aMesh.mlStructureAddress = mpGetStructureAddress(mpDevice->GetDevice(), &addressInfo);
		}

		cVulkanFrameAlloc scratch;
		if(mScratchMemory.Alloc(abRefit ? sizes.updateScratchSize : sizes.buildScratchSize, mlScratchAlign, &scratch)==false) return false;

		build.mInfo.srcAccelerationStructure = abRefit ? aMesh.mStructure : VK_NULL_HANDLE;
		build.mInfo.dstAccelerationStructure = aMesh.mStructure;
		build.mInfo.scratchData.deviceAddress = scratch.mlAddress;
		mvBuilds.push_back(build);
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::CreateStaticBuffer(const void *apData, VkDeviceSize alSize, VkBuffer *apBuffer, void **apAlloc)
	{
		cVulkanFrameAlloc upload;
		if(AllocUpload(alSize, 16, &upload)==false) return false;
		memcpy(upload.mpData, apData, (size_t)alSize);

		VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		if(mpDevice->CreateDeviceBuffer(alSize, usage, apBuffer, apAlloc)==false) return false;

		cCopy copy = {};
		copy.mSrc = upload.mBuffer;
		copy.mDest = *apBuffer;
		copy.mRegion.srcOffset = upload.mlOffset;
		copy.mRegion.size = alSize;
		mvCopies.push_back(copy);
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::CreateStructure(	VkAccelerationStructureTypeKHR aType, VkDeviceSize alSize,
												VkAccelerationStructureKHR *apStructure, VkBuffer *apBuffer, void **apAlloc)
	{
		VkBufferUsageFlags usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		if(mpDevice->CreateDeviceBuffer(alSize, usage, apBuffer, apAlloc)==false) return false;

		VkAccelerationStructureCreateInfoKHR info = {};
		info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		info.buffer = *apBuffer;
		info.size = alSize;
		info.type = aType;
		VkResult result = mpCreateAccelerationStructure(mpDevice->GetDevice(), &info, NULL, apStructure);
		if(result != VK_SUCCESS) Error("Could not create an acceleration structure (error %d)\n", result);
		return result == VK_SUCCESS;
	}

	//-----------------------------------------------------------------------

	void cVulkanLightingScene::AddInstance(const cVulkanSceneMesh& aMesh, const cMatrixf& a_mtxWorld, unsigned int alRayMask)
	{
		cVulkanSceneInstance instance = {};
		cMatrixf mtxWorldToObject = cMath::MatrixInverse(a_mtxWorld);
		memcpy(instance.mvWorldToObject, mtxWorldToObject.v, sizeof(instance.mvWorldToObject));
		instance.mlSurfaces = mpDevice->GetBufferAddress(aMesh.mSurfaceBuffer);
		instance.mlRayMask = alRayMask;

		if(mbSoftware)
		{
			instance.mlNodes = mpDevice->GetBufferAddress(aMesh.mNodeBuffer);
			instance.mlTriangles = mpDevice->GetBufferAddress(aMesh.mTriangleBuffer);

			//World space box around the 8 corners
			cVector3f vMin, vMax;
			for(int i=0; i<8; ++i)
			{
				cVector3f vCorner = cMath::MatrixMul(a_mtxWorld, cVector3f(	(i & 1) ? aMesh.mvMax.x : aMesh.mvMin.x,
																			(i & 2) ? aMesh.mvMax.y : aMesh.mvMin.y,
																			(i & 4) ? aMesh.mvMax.z : aMesh.mvMin.z));
				if(i==0) vMin = vMax = vCorner;
				cMath::ExpandAABB(vMin, vMax, vCorner, vCorner);
			}
			memcpy(instance.mvMin, vMin.v, sizeof(float)*3);
			memcpy(instance.mvMax, vMax.v, sizeof(float)*3);
		}
		else
		{
			VkAccelerationStructureInstanceKHR topLevelInstance = {};
			memcpy(topLevelInstance.transform.matrix, a_mtxWorld.v, sizeof(topLevelInstance.transform.matrix));
			topLevelInstance.instanceCustomIndex = (unsigned int)mvInstances.size();
			topLevelInstance.mask = alRayMask;
			topLevelInstance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
			topLevelInstance.accelerationStructureReference = aMesh.mlStructureAddress;
			mvTopLevelInstances.push_back(topLevelInstance);
		}
		mvInstances.push_back(instance);
	}

	//-----------------------------------------------------------------------

	bool cVulkanLightingScene::BuildTopLevel(VkCommandBuffer aCmd)
	{
		const unsigned int lCount = (unsigned int)mvTopLevelInstances.size();
		const VkDeviceSize lInstanceSize = sizeof(VkAccelerationStructureInstanceKHR);

		cVulkanFrameAlloc instances;
		if(AllocUpload(std::max(lCount, 1u) * lInstanceSize, 16, &instances)==false) return false;
		if(lCount > 0) memcpy(instances.mpData, &mvTopLevelInstances[0], (size_t)(lCount * lInstanceSize));

		VkAccelerationStructureGeometryKHR geometry = {};
		geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
		geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
		geometry.geometry.instances.data.deviceAddress = instances.mlAddress;

		VkAccelerationStructureBuildGeometryInfoKHR info = {};
		info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
		info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
		info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
		info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
		info.geometryCount = 1;
		info.pGeometries = &geometry;

		////////////////////////////
		// Make room for more instances
		if(mTopLevel==VK_NULL_HANDLE || lCount > mlTopLevelCapacity)
		{
			mpDevice->DeferDelete(eVulkanDeferredType_AccelerationStructure, (unsigned long long)mTopLevel);
			mpDevice->DeferDelete(eVulkanDeferredType_Buffer, (unsigned long long)mTopLevelBuffer, mpTopLevelAlloc);
			mTopLevel = VK_NULL_HANDLE;
			mTopLevelBuffer = VK_NULL_HANDLE;

			mlTopLevelCapacity = std::max(klMinTopLevelCapacity, lCount * 2);
			VkAccelerationStructureBuildSizesInfoKHR sizes = {};
			sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
			mpGetBuildSizes(mpDevice->GetDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &mlTopLevelCapacity, &sizes);
			mlTopLevelScratchSize = sizes.buildScratchSize;
			if(CreateStructure(	VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, sizes.accelerationStructureSize,
								&mTopLevel, &mTopLevelBuffer, &mpTopLevelAlloc)==false) return false;
		}

		cVulkanFrameAlloc scratch;
		if(mScratchMemory.Alloc(mlTopLevelScratchSize, mlScratchAlign, &scratch)==false) return false;
		info.dstAccelerationStructure = mTopLevel;
		info.scratchData.deviceAddress = scratch.mlAddress;

		VkAccelerationStructureBuildRangeInfoKHR range = {};
		range.primitiveCount = lCount;
		const VkAccelerationStructureBuildRangeInfoKHR *pRange = &range;
		mpCmdBuild(aCmd, 1, &info, &pRange);
		cVulkanDevice::AddFullBarrier(aCmd);
		return true;
	}

	//-----------------------------------------------------------------------

}

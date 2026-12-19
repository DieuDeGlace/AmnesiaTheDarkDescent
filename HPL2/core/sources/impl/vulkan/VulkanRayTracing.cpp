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

#include "impl/vulkan/VulkanRayTracing.h"

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanBvh.h"

#include "system/LowLevelSystem.h"

#include <string.h>
#include <vector>

namespace hpl {

	//-----------------------------------------------------------------------

	static void FillInstance(VkAccelerationStructureInstanceKHR &aInstance, VkDeviceAddress alBlasAddress, unsigned int alCustomIndex)
	{
		memset(&aInstance, 0, sizeof(aInstance));
		aInstance.transform.matrix[0][0] = 1.0f;
		aInstance.transform.matrix[1][1] = 1.0f;
		aInstance.transform.matrix[2][2] = 1.0f;
		aInstance.instanceCustomIndex = alCustomIndex;
		aInstance.mask = 0xFF;
		aInstance.instanceShaderBindingTableRecordOffset = 0;
		aInstance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
		aInstance.accelerationStructureReference = alBlasAddress;
	}

	//-----------------------------------------------------------------------

	cVulkanAccelStructure::cVulkanAccelStructure()
	{
		mpDevice = NULL;
		mBlas = VK_NULL_HANDLE;
		mDynamicBlas = VK_NULL_HANDLE;
		mTlas = VK_NULL_HANDLE;
		mVertexBuffer = VK_NULL_HANDLE;
		mpVertexAlloc = NULL;
		mDynamicVertexBuffer = VK_NULL_HANDLE;
		mpDynamicVertexAlloc = NULL;
		mInstanceBuffer = VK_NULL_HANDLE;
		mpInstanceAlloc = NULL;
		mpInstanceData = NULL;
		mlInstanceAddress = 0;
		mBlasBuffer = VK_NULL_HANDLE;
		mpBlasAlloc = NULL;
		mDynamicBlasBuffer = VK_NULL_HANDLE;
		mpDynamicBlasAlloc = NULL;
		mTlasBuffer = VK_NULL_HANDLE;
		mpTlasAlloc = NULL;
		mlScratchAlign = 16;
		mpCreateAccelerationStructure = NULL;
		mpDestroyAccelerationStructure = NULL;
		mpGetBuildSizes = NULL;
		mpCmdBuild = NULL;
		mpGetAccelAddress = NULL;
	}

	cVulkanAccelStructure::~cVulkanAccelStructure()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	bool cVulkanAccelStructure::LoadFunctions()
	{
		if(mpDevice==NULL) return false;
		VkDevice device = mpDevice->GetDevice();

		mpCreateAccelerationStructure = (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR");
		mpDestroyAccelerationStructure = (PFN_vkDestroyAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR");
		mpGetBuildSizes = (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR");
		mpCmdBuild = (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR");
		mpGetAccelAddress = (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR");

		return mpCreateAccelerationStructure && mpDestroyAccelerationStructure && mpGetBuildSizes &&
				mpCmdBuild && mpGetAccelAddress;
	}

	//-----------------------------------------------------------------------

	bool cVulkanAccelStructure::CreateBlas(	VkDeviceAddress alVertexAddress, int alTriangleCount,
												VkBuffer *apBuffer, void **apAlloc, VkAccelerationStructureKHR *apAs)
	{
		VkDevice device = mpDevice->GetDevice();

		VkAccelerationStructureGeometryTrianglesDataKHR triData = {};
		triData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
		triData.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
		triData.vertexData.deviceAddress = alVertexAddress;
		triData.vertexStride = 3 * sizeof(float);
		triData.maxVertex = (uint32_t)(alTriangleCount * 3 - 1);
		triData.indexType = VK_INDEX_TYPE_NONE_KHR;

		VkAccelerationStructureGeometryKHR geometry = {};
		geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
		geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
		geometry.geometry.triangles = triData;

		uint32_t lPrimCount = (uint32_t)alTriangleCount;

		VkAccelerationStructureBuildGeometryInfoKHR buildInfo = {};
		buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
		buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
		buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
		buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
		buildInfo.geometryCount = 1;
		buildInfo.pGeometries = &geometry;

		VkAccelerationStructureBuildSizesInfoKHR sizes = {};
		sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
		mpGetBuildSizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildInfo, &lPrimCount, &sizes);

		if(mpDevice->CreateDeviceBuffer(	sizes.accelerationStructureSize,
											VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
											VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
											apBuffer, apAlloc)==false)
			return false;

		VkAccelerationStructureCreateInfoKHR asInfo = {};
		asInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		asInfo.buffer = *apBuffer;
		asInfo.offset = 0;
		asInfo.size = sizes.accelerationStructureSize;
		asInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
		if(mpCreateAccelerationStructure(device, &asInfo, NULL, apAs) != VK_SUCCESS)
		{
			Error("Could not create a bottom level acceleration structure\n");
			return false;
		}

		VkBuffer scratchBuffer = VK_NULL_HANDLE;
		void *pScratchAlloc = NULL;
		if(mpDevice->CreateDeviceBuffer(	sizes.buildScratchSize + mlScratchAlign,
											VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
											&scratchBuffer, &pScratchAlloc)==false)
			return false;
		VkDeviceAddress lScratchAddress = mpDevice->GetBufferAddress(scratchBuffer);
		lScratchAddress = (lScratchAddress + mlScratchAlign - 1) & ~(mlScratchAlign - 1);

		buildInfo.dstAccelerationStructure = *apAs;
		buildInfo.scratchData.deviceAddress = lScratchAddress;

		VkAccelerationStructureBuildRangeInfoKHR range = {};
		range.primitiveCount = lPrimCount;
		const VkAccelerationStructureBuildRangeInfoKHR *pRanges[1] = { &range };

		VkCommandBuffer cmd = mpDevice->BeginSingleTimeCommands();
		mpCmdBuild(cmd, 1, &buildInfo, pRanges);
		cVulkanDevice::AddFullBarrier(cmd);
		mpDevice->EndSingleTimeCommands(cmd);

		mpDevice->DestroyBuffer(scratchBuffer, pScratchAlloc);
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanAccelStructure::BuildTopLevel(void *apInstanceData, int alInstanceCount)
	{
		VkDevice device = mpDevice->GetDevice();

		if(mTlas)
		{
			mpDestroyAccelerationStructure(device, mTlas, NULL);
			mTlas = VK_NULL_HANDLE;
		}
		if(mTlasBuffer)
		{
			mpDevice->DestroyBuffer(mTlasBuffer, mpTlasAlloc);
			mTlasBuffer = VK_NULL_HANDLE;
			mpTlasAlloc = NULL;
		}

		VkAccelerationStructureGeometryInstancesDataKHR instData = {};
		instData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
		instData.arrayOfPointers = VK_FALSE;
		instData.data.deviceAddress = (apInstanceData==mpInstanceData) ? mlInstanceAddress : 0;

		VkAccelerationStructureGeometryKHR geometry = {};
		geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
		geometry.geometry.instances = instData;

		uint32_t lPrimCount = (uint32_t)alInstanceCount;
		VkAccelerationStructureBuildGeometryInfoKHR buildInfo = {};
		buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
		buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
		buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
		buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
		buildInfo.geometryCount = 1;
		buildInfo.pGeometries = &geometry;

		VkAccelerationStructureBuildSizesInfoKHR sizes = {};
		sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
		mpGetBuildSizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &buildInfo, &lPrimCount, &sizes);

		if(mpDevice->CreateDeviceBuffer(	sizes.accelerationStructureSize,
											VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
											VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
											&mTlasBuffer, &mpTlasAlloc)==false)
			return false;

		VkAccelerationStructureCreateInfoKHR asInfo = {};
		asInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		asInfo.buffer = mTlasBuffer;
		asInfo.offset = 0;
		asInfo.size = sizes.accelerationStructureSize;
		asInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
		if(mpCreateAccelerationStructure(device, &asInfo, NULL, &mTlas) != VK_SUCCESS)
		{
			Error("Could not create the top level acceleration structure\n");
			return false;
		}

		VkBuffer scratchBuffer = VK_NULL_HANDLE;
		void *pScratchAlloc = NULL;
		if(mpDevice->CreateDeviceBuffer(	sizes.buildScratchSize + mlScratchAlign,
											VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
											&scratchBuffer, &pScratchAlloc)==false)
			return false;
		VkDeviceAddress lScratchAddress = mpDevice->GetBufferAddress(scratchBuffer);
		lScratchAddress = (lScratchAddress + mlScratchAlign - 1) & ~(mlScratchAlign - 1);

		buildInfo.dstAccelerationStructure = mTlas;
		buildInfo.scratchData.deviceAddress = lScratchAddress;

		VkAccelerationStructureBuildRangeInfoKHR range = {};
		range.primitiveCount = lPrimCount;
		const VkAccelerationStructureBuildRangeInfoKHR *pRanges[1] = { &range };

		VkCommandBuffer cmd = mpDevice->BeginSingleTimeCommands();
		mpCmdBuild(cmd, 1, &buildInfo, pRanges);
		cVulkanDevice::AddFullBarrier(cmd);
		mpDevice->EndSingleTimeCommands(cmd);

		mpDevice->DestroyBuffer(scratchBuffer, pScratchAlloc);
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanAccelStructure::Create(cVulkanDevice *apDevice, const cVulkanBvhTriangle *apTriangles, int alTriangleCount)
	{
		Destroy();
		if(apDevice==NULL || apTriangles==NULL || alTriangleCount <= 0) return false;
		if(apDevice->GetRayQuerySupported()==false) return false;

		mpDevice = apDevice;
		VkDevice device = mpDevice->GetDevice();

		if(LoadFunctions()==false)
		{
			Error("Ray tracing functions could not be loaded\n");
			Destroy();
			return false;
		}

		////////////////////////////
		// Scratch alignment
		VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps = {};
		asProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
		VkPhysicalDeviceProperties2 props2 = {};
		props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		props2.pNext = &asProps;
		vkGetPhysicalDeviceProperties2(mpDevice->GetPhysicalDevice(), &props2);
		mlScratchAlign = asProps.minAccelerationStructureScratchOffsetAlignment;
		if(mlScratchAlign < 16) mlScratchAlign = 16;

		////////////////////////////
		// Static vertex buffer, packed 3 floats per vertex
		const VkDeviceSize lVertexBytes = (VkDeviceSize)alTriangleCount * 3 * 3 * sizeof(float);
		float *pVertices = NULL;
		if(mpDevice->CreateMappedBuffer(	lVertexBytes,
											VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
											VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
											false, &mVertexBuffer, &mpVertexAlloc, (void**)&pVertices)==false)
		{
			Destroy();
			return false;
		}
		for(int t=0; t<alTriangleCount; ++t)
		{
			const cVulkanBvhTriangle &tri = apTriangles[t];
			float *pDst = pVertices + t*9;
			pDst[0] = tri.mvP0[0]; pDst[1] = tri.mvP0[1]; pDst[2] = tri.mvP0[2];
			pDst[3] = tri.mvP1[0]; pDst[4] = tri.mvP1[1]; pDst[5] = tri.mvP1[2];
			pDst[6] = tri.mvP2[0]; pDst[7] = tri.mvP2[1]; pDst[8] = tri.mvP2[2];
		}
		VkDeviceAddress lVertexAddress = mpDevice->GetBufferAddress(mVertexBuffer);
		if(lVertexAddress==0)
		{
			Error("Ray tracing vertex buffer has no device address\n");
			Destroy();
			return false;
		}

		////////////////////////////
		// Static BLAS
		if(CreateBlas(lVertexAddress, alTriangleCount, &mBlasBuffer, &mpBlasAlloc, &mBlas)==false)
		{
			Destroy();
			return false;
		}

		VkAccelerationStructureDeviceAddressInfoKHR addressInfo = {};
		addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
		addressInfo.accelerationStructure = mBlas;
		VkDeviceAddress lBlasAddress = mpGetAccelAddress(device, &addressInfo);

		////////////////////////////
		// Instance buffer with room for the static and the dynamic instance (16 byte aligned in memory)
		void *pInstanceBase = NULL;
		if(mpDevice->CreateMappedBuffer(	2 * sizeof(VkAccelerationStructureInstanceKHR) + 16,
											VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
											VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
											false, &mInstanceBuffer, &mpInstanceAlloc, &pInstanceBase)==false)
		{
			Destroy();
			return false;
		}
		VkDeviceAddress lInstanceBaseAddress = mpDevice->GetBufferAddress(mInstanceBuffer);
		mlInstanceAddress = (lInstanceBaseAddress + 15) & ~(VkDeviceAddress)15;
		unsigned char *pInstanceBytes = (unsigned char*)pInstanceBase + (size_t)(mlInstanceAddress - lInstanceBaseAddress);
		mpInstanceData = pInstanceBytes;

		VkAccelerationStructureInstanceKHR *pInstances = (VkAccelerationStructureInstanceKHR*)mpInstanceData;
		FillInstance(pInstances[0], lBlasAddress, 0);

		////////////////////////////
		// TLAS with the static instance
		if(BuildTopLevel(mpInstanceData, 1)==false)
		{
			Destroy();
			return false;
		}

		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanAccelStructure::UpdateDynamic(cVulkanDevice *apDevice, const cVulkanBvhTriangle *apTriangles, int alTriangleCount)
	{
		if(mpDevice==NULL || mBlas==VK_NULL_HANDLE || mpInstanceData==NULL) return false;
		VkDevice device = mpDevice->GetDevice();

		//Drop the previous dynamic structure
		if(mDynamicBlas)
		{
			mpDestroyAccelerationStructure(device, mDynamicBlas, NULL);
			mDynamicBlas = VK_NULL_HANDLE;
		}
		if(mDynamicBlasBuffer)
		{
			mpDevice->DestroyBuffer(mDynamicBlasBuffer, mpDynamicBlasAlloc);
			mDynamicBlasBuffer = VK_NULL_HANDLE;
			mpDynamicBlasAlloc = NULL;
		}
		if(mDynamicVertexBuffer)
		{
			mpDevice->DestroyBuffer(mDynamicVertexBuffer, mpDynamicVertexAlloc);
			mDynamicVertexBuffer = VK_NULL_HANDLE;
			mpDynamicVertexAlloc = NULL;
		}

		VkAccelerationStructureInstanceKHR *pInstances = (VkAccelerationStructureInstanceKHR*)mpInstanceData;

		//Static instance must be present every time the TLAS is rebuilt
		VkAccelerationStructureDeviceAddressInfoKHR addressInfo = {};
		addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
		addressInfo.accelerationStructure = mBlas;
		VkDeviceAddress lStaticAddress = mpGetAccelAddress(device, &addressInfo);
		FillInstance(pInstances[0], lStaticAddress, 0);

		int lInstances = 1;
		if(apTriangles!=NULL && alTriangleCount > 0)
		{
			const VkDeviceSize lVertexBytes = (VkDeviceSize)alTriangleCount * 3 * 3 * sizeof(float);
			float *pVertices = NULL;
			if(mpDevice->CreateMappedBuffer(	lVertexBytes,
												VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
												VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
												false, &mDynamicVertexBuffer, &mpDynamicVertexAlloc, (void**)&pVertices)==false)
				return false;
			for(int t=0; t<alTriangleCount; ++t)
			{
				const cVulkanBvhTriangle &tri = apTriangles[t];
				float *pDst = pVertices + t*9;
				pDst[0] = tri.mvP0[0]; pDst[1] = tri.mvP0[1]; pDst[2] = tri.mvP0[2];
				pDst[3] = tri.mvP1[0]; pDst[4] = tri.mvP1[1]; pDst[5] = tri.mvP1[2];
				pDst[6] = tri.mvP2[0]; pDst[7] = tri.mvP2[1]; pDst[8] = tri.mvP2[2];
			}
			VkDeviceAddress lDynamicVertexAddress = mpDevice->GetBufferAddress(mDynamicVertexBuffer);
			if(lDynamicVertexAddress==0) return false;

			if(CreateBlas(lDynamicVertexAddress, alTriangleCount, &mDynamicBlasBuffer, &mpDynamicBlasAlloc, &mDynamicBlas)==false)
				return false;

			VkAccelerationStructureDeviceAddressInfoKHR dynInfo = {};
			dynInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
			dynInfo.accelerationStructure = mDynamicBlas;
			VkDeviceAddress lDynamicAddress = mpGetAccelAddress(device, &dynInfo);
			FillInstance(pInstances[1], lDynamicAddress, 1);
			lInstances = 2;
		}

		return BuildTopLevel(mpInstanceData, lInstances);
	}

	//-----------------------------------------------------------------------

	void cVulkanAccelStructure::Destroy()
	{
		if(mpDevice)
		{
			VkDevice device = mpDevice->GetDevice();
			if(device)
			{
				if(mpDestroyAccelerationStructure)
				{
					if(mTlas) mpDestroyAccelerationStructure(device, mTlas, NULL);
					if(mBlas) mpDestroyAccelerationStructure(device, mBlas, NULL);
					if(mDynamicBlas) mpDestroyAccelerationStructure(device, mDynamicBlas, NULL);
				}
				if(mVertexBuffer) mpDevice->DestroyBuffer(mVertexBuffer, mpVertexAlloc);
				if(mDynamicVertexBuffer) mpDevice->DestroyBuffer(mDynamicVertexBuffer, mpDynamicVertexAlloc);
				if(mInstanceBuffer) mpDevice->DestroyBuffer(mInstanceBuffer, mpInstanceAlloc);
				if(mBlasBuffer) mpDevice->DestroyBuffer(mBlasBuffer, mpBlasAlloc);
				if(mDynamicBlasBuffer) mpDevice->DestroyBuffer(mDynamicBlasBuffer, mpDynamicBlasAlloc);
				if(mTlasBuffer) mpDevice->DestroyBuffer(mTlasBuffer, mpTlasAlloc);
			}
		}

		mpDevice = NULL;
		mBlas = VK_NULL_HANDLE;
		mDynamicBlas = VK_NULL_HANDLE;
		mTlas = VK_NULL_HANDLE;
		mVertexBuffer = VK_NULL_HANDLE;
		mpVertexAlloc = NULL;
		mDynamicVertexBuffer = VK_NULL_HANDLE;
		mpDynamicVertexAlloc = NULL;
		mInstanceBuffer = VK_NULL_HANDLE;
		mpInstanceAlloc = NULL;
		mpInstanceData = NULL;
		mlInstanceAddress = 0;
		mBlasBuffer = VK_NULL_HANDLE;
		mpBlasAlloc = NULL;
		mDynamicBlasBuffer = VK_NULL_HANDLE;
		mpDynamicBlasAlloc = NULL;
		mTlasBuffer = VK_NULL_HANDLE;
		mpTlasAlloc = NULL;
		mpCreateAccelerationStructure = NULL;
		mpDestroyAccelerationStructure = NULL;
		mpGetBuildSizes = NULL;
		mpCmdBuild = NULL;
		mpGetAccelAddress = NULL;
	}

	//-----------------------------------------------------------------------

}

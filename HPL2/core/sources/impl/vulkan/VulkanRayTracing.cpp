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

	cVulkanAccelStructure::cVulkanAccelStructure()
	{
		mpDevice = NULL;
		mBlas = VK_NULL_HANDLE;
		mTlas = VK_NULL_HANDLE;
		mVertexBuffer = VK_NULL_HANDLE;
		mpVertexAlloc = NULL;
		mInstanceBuffer = VK_NULL_HANDLE;
		mpInstanceAlloc = NULL;
		mBlasBuffer = VK_NULL_HANDLE;
		mpBlasAlloc = NULL;
		mTlasBuffer = VK_NULL_HANDLE;
		mpTlasAlloc = NULL;
		mScratchBuffer = VK_NULL_HANDLE;
		mpScratchAlloc = NULL;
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
		// Vertex buffer, packed 3 floats per vertex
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
		// Scratch alignment
		VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps = {};
		asProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
		VkPhysicalDeviceProperties2 props2 = {};
		props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		props2.pNext = &asProps;
		vkGetPhysicalDeviceProperties2(mpDevice->GetPhysicalDevice(), &props2);
		VkDeviceSize lScratchAlign = asProps.minAccelerationStructureScratchOffsetAlignment;
		if(lScratchAlign < 16) lScratchAlign = 16;

		////////////////////////////
		// Bottom level acceleration structure
		{
			VkAccelerationStructureGeometryTrianglesDataKHR triData = {};
			triData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
			triData.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
			triData.vertexData.deviceAddress = lVertexAddress;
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
												&mBlasBuffer, &mpBlasAlloc)==false)
			{
				Destroy();
				return false;
			}

			VkAccelerationStructureCreateInfoKHR asInfo = {};
			asInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
			asInfo.buffer = mBlasBuffer;
			asInfo.offset = 0;
			asInfo.size = sizes.accelerationStructureSize;
			asInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
			if(mpCreateAccelerationStructure(device, &asInfo, NULL, &mBlas) != VK_SUCCESS)
			{
				Error("Could not create the bottom level acceleration structure\n");
				Destroy();
				return false;
			}

			if(mpDevice->CreateDeviceBuffer(	sizes.buildScratchSize + lScratchAlign,
												VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
												&mScratchBuffer, &mpScratchAlloc)==false)
			{
				Destroy();
				return false;
			}
			VkDeviceAddress lScratchAddress = mpDevice->GetBufferAddress(mScratchBuffer);
			lScratchAddress = (lScratchAddress + lScratchAlign - 1) & ~(lScratchAlign - 1);

			buildInfo.dstAccelerationStructure = mBlas;
			buildInfo.scratchData.deviceAddress = lScratchAddress;

			VkAccelerationStructureBuildRangeInfoKHR range = {};
			range.primitiveCount = lPrimCount;
			const VkAccelerationStructureBuildRangeInfoKHR *pRanges[1] = { &range };

			VkCommandBuffer cmd = mpDevice->BeginSingleTimeCommands();
			mpCmdBuild(cmd, 1, &buildInfo, pRanges);
			cVulkanDevice::AddFullBarrier(cmd);
			mpDevice->EndSingleTimeCommands(cmd);

			mpDevice->DestroyBuffer(mScratchBuffer, mpScratchAlloc);
			mScratchBuffer = VK_NULL_HANDLE;
			mpScratchAlloc = NULL;
		}

		////////////////////////////
		// Top level acceleration structure with one instance
		VkAccelerationStructureDeviceAddressInfoKHR addressInfo = {};
		addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
		addressInfo.accelerationStructure = mBlas;
		VkDeviceAddress lBlasAddress = mpGetAccelAddress(device, &addressInfo);

		//Instance data must be 16 byte aligned in device memory, so reserve a little extra and align inside the buffer.
		VkAccelerationStructureInstanceKHR *pInstanceBase = NULL;
		if(mpDevice->CreateMappedBuffer(	sizeof(VkAccelerationStructureInstanceKHR) + 16,
											VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
											VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
											false, &mInstanceBuffer, &mpInstanceAlloc, (void**)&pInstanceBase)==false)
		{
			Destroy();
			return false;
		}
		VkDeviceAddress lInstanceBaseAddress = mpDevice->GetBufferAddress(mInstanceBuffer);
		VkDeviceAddress lInstanceAddress = (lInstanceBaseAddress + 15) & ~(VkDeviceAddress)15;
		unsigned char *pInstanceBytes = (unsigned char*)pInstanceBase + (size_t)(lInstanceAddress - lInstanceBaseAddress);
		VkAccelerationStructureInstanceKHR *pInstance = (VkAccelerationStructureInstanceKHR*)pInstanceBytes;
		memset(pInstance, 0, sizeof(VkAccelerationStructureInstanceKHR));
		pInstance->transform.matrix[0][0] = 1.0f;
		pInstance->transform.matrix[1][1] = 1.0f;
		pInstance->transform.matrix[2][2] = 1.0f;
		pInstance->instanceCustomIndex = 0;
		pInstance->mask = 0xFF;
		pInstance->instanceShaderBindingTableRecordOffset = 0;
		pInstance->flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
		pInstance->accelerationStructureReference = lBlasAddress;

		{
			VkAccelerationStructureGeometryInstancesDataKHR instData = {};
			instData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
			instData.arrayOfPointers = VK_FALSE;
			instData.data.deviceAddress = lInstanceAddress;

			VkAccelerationStructureGeometryKHR geometry = {};
			geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
			geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
			geometry.geometry.instances = instData;

			uint32_t lPrimCount = 1;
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
			{
				Destroy();
				return false;
			}

			VkAccelerationStructureCreateInfoKHR asInfo = {};
			asInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
			asInfo.buffer = mTlasBuffer;
			asInfo.offset = 0;
			asInfo.size = sizes.accelerationStructureSize;
			asInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
			if(mpCreateAccelerationStructure(device, &asInfo, NULL, &mTlas) != VK_SUCCESS)
			{
				Error("Could not create the top level acceleration structure\n");
				Destroy();
				return false;
			}

			if(mpDevice->CreateDeviceBuffer(	sizes.buildScratchSize + lScratchAlign,
												VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
												&mScratchBuffer, &mpScratchAlloc)==false)
			{
				Destroy();
				return false;
			}
			VkDeviceAddress lScratchAddress = mpDevice->GetBufferAddress(mScratchBuffer);
			lScratchAddress = (lScratchAddress + lScratchAlign - 1) & ~(lScratchAlign - 1);

			buildInfo.dstAccelerationStructure = mTlas;
			buildInfo.scratchData.deviceAddress = lScratchAddress;

			VkAccelerationStructureBuildRangeInfoKHR range = {};
			range.primitiveCount = lPrimCount;
			const VkAccelerationStructureBuildRangeInfoKHR *pRanges[1] = { &range };

			VkCommandBuffer cmd = mpDevice->BeginSingleTimeCommands();
			mpCmdBuild(cmd, 1, &buildInfo, pRanges);
			cVulkanDevice::AddFullBarrier(cmd);
			mpDevice->EndSingleTimeCommands(cmd);

			mpDevice->DestroyBuffer(mScratchBuffer, mpScratchAlloc);
			mScratchBuffer = VK_NULL_HANDLE;
			mpScratchAlloc = NULL;
		}

		return true;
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
				}
				if(mVertexBuffer) mpDevice->DestroyBuffer(mVertexBuffer, mpVertexAlloc);
				if(mInstanceBuffer) mpDevice->DestroyBuffer(mInstanceBuffer, mpInstanceAlloc);
				if(mBlasBuffer) mpDevice->DestroyBuffer(mBlasBuffer, mpBlasAlloc);
				if(mTlasBuffer) mpDevice->DestroyBuffer(mTlasBuffer, mpTlasAlloc);
				if(mScratchBuffer) mpDevice->DestroyBuffer(mScratchBuffer, mpScratchAlloc);
			}
		}

		mpDevice = NULL;
		mBlas = VK_NULL_HANDLE;
		mTlas = VK_NULL_HANDLE;
		mVertexBuffer = VK_NULL_HANDLE;
		mpVertexAlloc = NULL;
		mInstanceBuffer = VK_NULL_HANDLE;
		mpInstanceAlloc = NULL;
		mBlasBuffer = VK_NULL_HANDLE;
		mpBlasAlloc = NULL;
		mTlasBuffer = VK_NULL_HANDLE;
		mpTlasAlloc = NULL;
		mScratchBuffer = VK_NULL_HANDLE;
		mpScratchAlloc = NULL;
		mpCreateAccelerationStructure = NULL;
		mpDestroyAccelerationStructure = NULL;
		mpGetBuildSizes = NULL;
		mpCmdBuild = NULL;
		mpGetAccelAddress = NULL;
	}

	//-----------------------------------------------------------------------

}

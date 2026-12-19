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

#ifndef HPL_VULKAN_RAYTRACING_H
#define HPL_VULKAN_RAYTRACING_H

#include <vulkan/vulkan.h>

namespace hpl {

	class cVulkanDevice;
	class cVulkanBvhTriangle;

	//-----------------------------------------

	/**
	 * Hardware acceleration structures for the ray-query path: a static bottom level structure
	 * (built once per world), an optional dynamic bottom level structure (rebuilt when dynamic
	 * geometry changes) and a top level structure with one or two instances. Instance custom
	 * index 0 is the static geometry, 1 the dynamic geometry.
	 */
	class cVulkanAccelStructure
	{
	public:
		cVulkanAccelStructure();
		~cVulkanAccelStructure();

		bool Create(cVulkanDevice *apDevice, const cVulkanBvhTriangle *apTriangles, int alTriangleCount);
		bool UpdateDynamic(cVulkanDevice *apDevice, const cVulkanBvhTriangle *apTriangles, int alTriangleCount);
		void Destroy();

		VkAccelerationStructureKHR GetHandle(){ return mTlas; }
		bool IsValid(){ return mTlas != VK_NULL_HANDLE; }

	private:
		bool LoadFunctions();
		bool CreateBlas(	VkDeviceAddress alVertexAddress, int alTriangleCount,
							VkBuffer *apBuffer, void **apAlloc, VkAccelerationStructureKHR *apAs);
		bool BuildTopLevel(void *apInstanceData, int alInstanceCount);

		cVulkanDevice *mpDevice;

		VkAccelerationStructureKHR mBlas;
		VkAccelerationStructureKHR mDynamicBlas;
		VkAccelerationStructureKHR mTlas;

		VkBuffer mVertexBuffer;
		void *mpVertexAlloc;
		VkBuffer mDynamicVertexBuffer;
		void *mpDynamicVertexAlloc;
		VkBuffer mInstanceBuffer;
		void *mpInstanceAlloc;
		void *mpInstanceData;			//mapped pointer to the aligned instance array
		VkDeviceAddress mlInstanceAddress;
		VkBuffer mBlasBuffer;
		void *mpBlasAlloc;
		VkBuffer mDynamicBlasBuffer;
		void *mpDynamicBlasAlloc;
		VkBuffer mTlasBuffer;
		void *mpTlasAlloc;
		VkDeviceSize mlScratchAlign;

		PFN_vkCreateAccelerationStructureKHR mpCreateAccelerationStructure;
		PFN_vkDestroyAccelerationStructureKHR mpDestroyAccelerationStructure;
		PFN_vkGetAccelerationStructureBuildSizesKHR mpGetBuildSizes;
		PFN_vkCmdBuildAccelerationStructuresKHR mpCmdBuild;
		PFN_vkGetAccelerationStructureDeviceAddressKHR mpGetAccelAddress;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_RAYTRACING_H

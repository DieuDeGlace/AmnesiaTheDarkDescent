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

#ifndef HPL_VULKAN_COMPUTE_H
#define HPL_VULKAN_COMPUTE_H

#include <vulkan/vulkan.h>

#include "system/SystemTypes.h"

#include <vector>

namespace hpl {

	//-----------------------------------------

	class cVulkanDevice;
	class cVulkanShaderCompiler;

	//-----------------------------------------

	/**
	 * One descriptor in a compute pipeline's set 0.
	 */
	class cVulkanComputeBinding
	{
	public:
		cVulkanComputeBinding(unsigned int alBinding=0, VkDescriptorType aType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);

		unsigned int mlBinding;
		VkDescriptorType mType;
	};

	//-----------------------------------------

	/**
	 * 2D or 3D image that only compute shaders use. Always in the general layout.
	 */
	class cVulkanComputeImage
	{
	public:
		cVulkanComputeImage() : mImage(VK_NULL_HANDLE), mView(VK_NULL_HANDLE), mpAlloc(NULL) {}

		bool Create(cVulkanDevice *apDevice, VkCommandBuffer aCmd, int alWidth, int alHeight, int alDepth, VkFormat aFormat);
		/**
		 * The GPU may still use it, it is deleted when that is done.
		 */
		void Destroy(cVulkanDevice *apDevice);

		VkImage mImage;
		VkImageView mView;
		void *mpAlloc;
	};

	//-----------------------------------------

	/**
	 * What the bindings of a pass are set to. A pass only uses those it has, so several can share the same object.
	 */
	class cVulkanComputeResources
	{
	friend class cVulkanCompute;
	public:
		static const int klMaxBindings = 24;

		cVulkanComputeResources();

		void SetBuffer(unsigned int alBinding, VkBuffer aBuffer, VkDeviceSize alOffset, VkDeviceSize alSize);
		void SetImage(unsigned int alBinding, VkImageView aView, VkSampler aSampler=VK_NULL_HANDLE);
		void SetAccelerationStructure(unsigned int alBinding, VkAccelerationStructureKHR aStructure);
		/**
		 * Push constants. The data is not copied and must be there until the last dispatch.
		 */
		void SetConstants(const void *apData, unsigned int alSize);

	private:
		VkDescriptorBufferInfo mvBuffers[klMaxBindings];
		VkDescriptorImageInfo mvImages[klMaxBindings];
		VkAccelerationStructureKHR mvStructures[klMaxBindings];
		const void *mpConstants;
		unsigned int mlConstantsSize;
	};

	//-----------------------------------------

	/**
	 * Engine-owned GLSL 450 compute pipeline on set 0. Descriptors are pushed with
	 * VK_KHR_push_descriptor, the same way the graphics path binds its textures and uniforms.
	 */
	class cVulkanCompute
	{
	public:
		cVulkanCompute();
		~cVulkanCompute();

		bool Create(	cVulkanDevice *apDevice, cVulkanShaderCompiler *apCompiler,
						const tString& asSource, const tString& asName,
						const cVulkanComputeBinding *apBindings, int alBindingCount,
						unsigned int alPushConstantSize=0);
		void Destroy();

		bool IsCreated(){ return mbCreated; }

		/**
		 * Binds the pipeline and descriptors, pushes the constants and dispatches.
		 * apBuffers must have one entry for each binding, in the same order.
		 */
		bool DispatchBuffers(	VkCommandBuffer aCmd, const VkDescriptorBufferInfo *apBuffers, int alBufferCount,
								const void *apPushConstants, unsigned int alPushSize,
								unsigned int alGroupX, unsigned int alGroupY=1, unsigned int alGroupZ=1);

		/**
		 * Same as DispatchBuffers, with caller-built descriptor writes (image, acceleration structure...).
		 * The writes are pushed with VK_KHR_push_descriptor, dstSet is not used.
		 */
		bool Dispatch(	VkCommandBuffer aCmd, const VkWriteDescriptorSet *apWrites, int alWriteCount,
						const void *apPushConstants, unsigned int alPushSize,
						unsigned int alGroupX, unsigned int alGroupY=1, unsigned int alGroupZ=1);

		/**
		 * Same as above with the bindings and push constants taken from the resources.
		 */
		bool Dispatch(	VkCommandBuffer aCmd, const cVulkanComputeResources& aResources,
						unsigned int alGroupX, unsigned int alGroupY=1, unsigned int alGroupZ=1);

		/**
		 * The number of groups is read from the buffer when the GPU gets there, as three unsigned ints.
		 */
		bool DispatchIndirect(	VkCommandBuffer aCmd, const cVulkanComputeResources& aResources,
								VkBuffer aBuffer, VkDeviceSize alOffset);

	private:
		bool Bind(	VkCommandBuffer aCmd, const VkWriteDescriptorSet *apWrites, int alWriteCount,
					const void *apPushConstants, unsigned int alPushSize);
		bool Bind(VkCommandBuffer aCmd, const cVulkanComputeResources& aResources);

		cVulkanDevice *mpDevice;
		VkDescriptorSetLayout mDescriptorSetLayout;
		VkPipelineLayout mPipelineLayout;
		VkPipeline mPipeline;
		unsigned int mlPushConstantSize;
		std::vector<cVulkanComputeBinding> mvBindings;
		bool mbCreated;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_COMPUTE_H

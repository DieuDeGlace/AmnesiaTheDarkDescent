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

#include "impl/vulkan/VulkanCompute.h"

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanShaderCompiler.h"

#include "system/LowLevelSystem.h"

#include <vma/vk_mem_alloc.h>

#include <string.h>

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanComputeBinding::cVulkanComputeBinding(unsigned int alBinding, VkDescriptorType aType)
	{
		mlBinding = alBinding;
		mType = aType;
	}

	//-----------------------------------------------------------------------

	cVulkanComputeResources::cVulkanComputeResources()
	{
		memset(mvBuffers, 0, sizeof(mvBuffers));
		memset(mvImages, 0, sizeof(mvImages));
		memset(mvStructures, 0, sizeof(mvStructures));
		mpConstants = NULL;
		mlConstantsSize = 0;
	}

	//-----------------------------------------------------------------------

	cVulkanCompute::cVulkanCompute()
	{
		mpDevice = NULL;
		mDescriptorSetLayout = VK_NULL_HANDLE;
		mPipelineLayout = VK_NULL_HANDLE;
		mPipeline = VK_NULL_HANDLE;
		mlPushConstantSize = 0;
		mbCreated = false;
	}

	cVulkanCompute::~cVulkanCompute()
	{
		Destroy();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanComputeImage::Create(cVulkanDevice *apDevice, VkCommandBuffer aCmd, int alWidth, int alHeight, int alDepth, VkFormat aFormat)
	{
		VkImageCreateInfo imageInfo = {};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = alDepth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
		imageInfo.format = aFormat;
		imageInfo.extent.width = (unsigned int)alWidth;
		imageInfo.extent.height = (unsigned int)alHeight;
		imageInfo.extent.depth = (unsigned int)alDepth;
		imageInfo.mipLevels = 1;
		imageInfo.arrayLayers = 1;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

		VmaAllocationCreateInfo allocInfo = {};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		VmaAllocation allocation = NULL;
		VkResult result = vmaCreateImage(apDevice->GetAllocator(), &imageInfo, &allocInfo, &mImage, &allocation, NULL);
		if(result != VK_SUCCESS)
		{
			Error("Could not create a compute image of size %dx%dx%d (error %d)\n", alWidth, alHeight, alDepth, result);
			*this = cVulkanComputeImage();
			return false;
		}
		mpAlloc = allocation;

		VkImageViewCreateInfo viewInfo = {};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = mImage;
		viewInfo.viewType = alDepth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = aFormat;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.layerCount = 1;
		if(vkCreateImageView(apDevice->GetDevice(), &viewInfo, NULL, &mView) != VK_SUCCESS)
		{
			mView = VK_NULL_HANDLE;
			Destroy(apDevice);
			return false;
		}

		cVulkanDevice::TransitionImage(	aCmd, mImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
										VK_PIPELINE_STAGE_2_NONE, 0,
										VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
		return true;
	}

	void cVulkanComputeImage::Destroy(cVulkanDevice *apDevice)
	{
		apDevice->DeferDelete(eVulkanDeferredType_ImageView, (unsigned long long)mView);
		apDevice->DeferDelete(eVulkanDeferredType_Image, (unsigned long long)mImage, mpAlloc);
		*this = cVulkanComputeImage();
	}

	//-----------------------------------------------------------------------

	void cVulkanComputeResources::SetBuffer(unsigned int alBinding, VkBuffer aBuffer, VkDeviceSize alOffset, VkDeviceSize alSize)
	{
		mvBuffers[alBinding].buffer = aBuffer;
		mvBuffers[alBinding].offset = alOffset;
		mvBuffers[alBinding].range = alSize;
	}

	void cVulkanComputeResources::SetImage(unsigned int alBinding, VkImageView aView, VkSampler aSampler)
	{
		mvImages[alBinding].imageView = aView;
		mvImages[alBinding].sampler = aSampler;
		mvImages[alBinding].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
	}

	void cVulkanComputeResources::SetAccelerationStructure(unsigned int alBinding, VkAccelerationStructureKHR aStructure)
	{
		mvStructures[alBinding] = aStructure;
	}

	void cVulkanComputeResources::SetConstants(const void *apData, unsigned int alSize)
	{
		mpConstants = apData;
		mlConstantsSize = alSize;
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::Create(	cVulkanDevice *apDevice, cVulkanShaderCompiler *apCompiler,
									const tString& asSource, const tString& asName,
									const cVulkanComputeBinding *apBindings, int alBindingCount,
									unsigned int alPushConstantSize)
	{
		Destroy();

		if(apDevice==NULL || apCompiler==NULL) return false;
		mpDevice = apDevice;
		VkDevice device = apDevice->GetDevice();

		////////////////////////////
		// Compile
		tSpirvVec vSpirv;
		tString sError;
		if(apCompiler->CompileCompute(asSource, asName, vSpirv, &sError)==false)
		{
			Error("Could not compile compute shader '%s':\n%s\n", asName.c_str(), sError.c_str());
			return false;
		}

		VkShaderModuleCreateInfo moduleInfo = {};
		moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		moduleInfo.codeSize = vSpirv.size() * sizeof(unsigned int);
		moduleInfo.pCode = &vSpirv[0];
		VkShaderModule shaderModule = VK_NULL_HANDLE;
		if(vkCreateShaderModule(device, &moduleInfo, NULL, &shaderModule) != VK_SUCCESS)
		{
			Error("Could not create compute shader module '%s'\n", asName.c_str());
			return false;
		}

		////////////////////////////
		// Descriptor set layout
		mvBindings.clear();
		for(int i=0; i<alBindingCount; ++i) mvBindings.push_back(apBindings[i]);

		std::vector<VkDescriptorSetLayoutBinding> vLayoutBindings;
		vLayoutBindings.reserve(mvBindings.size());
		for(size_t i=0; i<mvBindings.size(); ++i)
		{
			VkDescriptorSetLayoutBinding layoutBinding = {};
			layoutBinding.binding = mvBindings[i].mlBinding;
			layoutBinding.descriptorType = mvBindings[i].mType;
			layoutBinding.descriptorCount = 1;
			layoutBinding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
			vLayoutBindings.push_back(layoutBinding);
		}

		VkDescriptorSetLayoutCreateInfo setInfo = {};
		setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		setInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
		setInfo.bindingCount = (unsigned int)vLayoutBindings.size();
		setInfo.pBindings = vLayoutBindings.empty() ? NULL : vLayoutBindings.data();
		if(vkCreateDescriptorSetLayout(device, &setInfo, NULL, &mDescriptorSetLayout) != VK_SUCCESS)
		{
			Error("Could not create compute descriptor set layout '%s'\n", asName.c_str());
			vkDestroyShaderModule(device, shaderModule, NULL);
			mDescriptorSetLayout = VK_NULL_HANDLE;
			return false;
		}

		////////////////////////////
		// Pipeline layout
		VkPushConstantRange pushRange = {};
		pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		pushRange.offset = 0;
		pushRange.size = alPushConstantSize;

		VkPipelineLayoutCreateInfo layoutInfo = {};
		layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		layoutInfo.setLayoutCount = 1;
		layoutInfo.pSetLayouts = &mDescriptorSetLayout;
		if(alPushConstantSize > 0)
		{
			layoutInfo.pushConstantRangeCount = 1;
			layoutInfo.pPushConstantRanges = &pushRange;
		}
		if(vkCreatePipelineLayout(device, &layoutInfo, NULL, &mPipelineLayout) != VK_SUCCESS)
		{
			Error("Could not create compute pipeline layout '%s'\n", asName.c_str());
			vkDestroyDescriptorSetLayout(device, mDescriptorSetLayout, NULL);
			mDescriptorSetLayout = VK_NULL_HANDLE;
			vkDestroyShaderModule(device, shaderModule, NULL);
			return false;
		}
		mlPushConstantSize = alPushConstantSize;

		////////////////////////////
		// Pipeline
		VkComputePipelineCreateInfo pipelineInfo = {};
		pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		pipelineInfo.stage.module = shaderModule;
		pipelineInfo.stage.pName = "main";
		pipelineInfo.layout = mPipelineLayout;
		VkResult result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, NULL, &mPipeline);
		vkDestroyShaderModule(device, shaderModule, NULL);
		if(result != VK_SUCCESS)
		{
			Error("Could not create compute pipeline '%s' (error %d)\n", asName.c_str(), result);
			vkDestroyPipelineLayout(device, mPipelineLayout, NULL);
			mPipelineLayout = VK_NULL_HANDLE;
			vkDestroyDescriptorSetLayout(device, mDescriptorSetLayout, NULL);
			mDescriptorSetLayout = VK_NULL_HANDLE;
			return false;
		}

		mbCreated = true;
		return true;
	}

	//-----------------------------------------------------------------------

	void cVulkanCompute::Destroy()
	{
		if(mpDevice)
		{
			VkDevice device = mpDevice->GetDevice();
			if(device)
			{
				if(mPipeline) vkDestroyPipeline(device, mPipeline, NULL);
				if(mPipelineLayout) vkDestroyPipelineLayout(device, mPipelineLayout, NULL);
				if(mDescriptorSetLayout) vkDestroyDescriptorSetLayout(device, mDescriptorSetLayout, NULL);
			}
		}
		mPipeline = VK_NULL_HANDLE;
		mPipelineLayout = VK_NULL_HANDLE;
		mDescriptorSetLayout = VK_NULL_HANDLE;
		mpDevice = NULL;
		mbCreated = false;
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::DispatchBuffers(	VkCommandBuffer aCmd, const VkDescriptorBufferInfo *apBuffers, int alBufferCount,
											const void *apPushConstants, unsigned int alPushSize,
											unsigned int alGroupX, unsigned int alGroupY, unsigned int alGroupZ)
	{
		if(mbCreated==false || mpDevice==NULL) return false;
		if(alBufferCount != (int)mvBindings.size()) return false;

		std::vector<VkWriteDescriptorSet> vWrites(mvBindings.size());
		for(size_t i=0; i<mvBindings.size(); ++i)
		{
			VkWriteDescriptorSet &write = vWrites[i];
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstBinding = mvBindings[i].mlBinding;
			write.descriptorCount = 1;
			write.descriptorType = mvBindings[i].mType;
			write.pBufferInfo = &apBuffers[i];
		}

		return Dispatch(aCmd, vWrites.empty() ? NULL : vWrites.data(), (int)vWrites.size(),
						apPushConstants, alPushSize, alGroupX, alGroupY, alGroupZ);
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::Dispatch(	VkCommandBuffer aCmd, const VkWriteDescriptorSet *apWrites, int alWriteCount,
									const void *apPushConstants, unsigned int alPushSize,
									unsigned int alGroupX, unsigned int alGroupY, unsigned int alGroupZ)
	{
		if(Bind(aCmd, apWrites, alWriteCount, apPushConstants, alPushSize)==false) return false;
		vkCmdDispatch(aCmd, alGroupX, alGroupY, alGroupZ);
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::Dispatch(	VkCommandBuffer aCmd, const cVulkanComputeResources& aResources,
									unsigned int alGroupX, unsigned int alGroupY, unsigned int alGroupZ)
	{
		if(Bind(aCmd, aResources)==false) return false;
		vkCmdDispatch(aCmd, alGroupX, alGroupY, alGroupZ);
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::DispatchIndirect(	VkCommandBuffer aCmd, const cVulkanComputeResources& aResources,
											VkBuffer aBuffer, VkDeviceSize alOffset)
	{
		if(Bind(aCmd, aResources)==false) return false;
		vkCmdDispatchIndirect(aCmd, aBuffer, alOffset);
		return true;
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	bool cVulkanCompute::Bind(	VkCommandBuffer aCmd, const VkWriteDescriptorSet *apWrites, int alWriteCount,
								const void *apPushConstants, unsigned int alPushSize)
	{
		if(mbCreated==false || mpDevice==NULL) return false;
		if(mlPushConstantSize > 0 && alPushSize > mlPushConstantSize) return false;

		PFN_vkCmdPushDescriptorSetKHR pPushDescriptorSet = mpDevice->GetCmdPushDescriptorSet();
		if(pPushDescriptorSet==NULL) return false;

		vkCmdBindPipeline(aCmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline);
		if(alWriteCount > 0)
		{
			pPushDescriptorSet(aCmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipelineLayout, 0,
								(unsigned int)alWriteCount, apWrites);
		}
		if(mlPushConstantSize > 0 && alPushSize > 0)
		{
			vkCmdPushConstants(aCmd, mPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, alPushSize, apPushConstants);
		}
		return true;
	}

	//-----------------------------------------------------------------------

	bool cVulkanCompute::Bind(VkCommandBuffer aCmd, const cVulkanComputeResources& aResources)
	{
		VkWriteDescriptorSet vWrites[cVulkanComputeResources::klMaxBindings] = {};
		VkWriteDescriptorSetAccelerationStructureKHR structureWrite = {};
		for(size_t i=0; i<mvBindings.size(); ++i)
		{
			const unsigned int lBinding = mvBindings[i].mlBinding;
			VkWriteDescriptorSet& write = vWrites[i];
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstBinding = lBinding;
			write.descriptorCount = 1;
			write.descriptorType = mvBindings[i].mType;
			write.pBufferInfo = &aResources.mvBuffers[lBinding];
			write.pImageInfo = &aResources.mvImages[lBinding];
			if(write.descriptorType == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
			{
				structureWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
				structureWrite.accelerationStructureCount = 1;
				structureWrite.pAccelerationStructures = &aResources.mvStructures[lBinding];
				write.pNext = &structureWrite;
			}
		}
		return Bind(aCmd, vWrites, (int)mvBindings.size(), aResources.mpConstants, aResources.mlConstantsSize);
	}

	//-----------------------------------------------------------------------

}
